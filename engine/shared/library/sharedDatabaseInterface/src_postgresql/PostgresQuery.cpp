#include "sharedDatabaseInterface/FirstSharedDatabaseInterface.h"
#include "sharedDatabaseInterface/DbQuery.h"
#include "sharedDatabaseInterface/DbBindableVarray.h"
#include "PostgresSession.h"
#include "PostgresStatement.h"
#include "PgValue.h"
#include "PgText.h"

#include <algorithm>
#include <cerrno>
#include <climits>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <vector>

namespace DB
{
namespace
{
	// A binding points to the first member in an array of row structs.
	// Save the type, not a pointer to its current string/array storage:
	// queries can be executed repeatedly with new values in the same buffers.
	struct Field
	{
		enum Kind { Signed, Unsigned, Signed64, Real, Boolean, String, UnicodeString, Array };
		Bindable *value;
		Kind kind;

		bool encode(std::string &out) const
		{
			switch (kind)
			{
				case Signed64: out = std::to_string(static_cast<BindableInt64 *>(value)->getValue()); break;
				case Signed: out = std::to_string(static_cast<BindableInt32 *>(value)->getValue()); break;
				case Unsigned: out = std::to_string(static_cast<BindableUint32 *>(value)->getDatabaseValue()); break;
				case Real:
				{
					double const n = static_cast<BindableDouble *>(value)->getValue();
					if (!std::isfinite(n))
						return false;
					out = postgresDouble(n);
					break;
				}
				case Boolean: out = static_cast<BindableBool *>(value)->getValueASCII(); break;
				case Array: out = static_cast<BindableVarray *>(value)->postgresArray(); break;
				case String:
				case UnicodeString:
				{
					void *buffer = kind == String ? static_cast<BindableStringBase *>(value)->getBuffer()
					                              : static_cast<BindableUnicodeBase *>(value)->getBuffer();
					out = PgText::encode({static_cast<char const *>(buffer), static_cast<size_t>(*value->getIndicator())});
					break;
				}
			}
			return true;
		}

		bool read(PGresult *result, int row, int col, size_t offset = 0) const
		{
			Bindable *target = reinterpret_cast<Bindable *>(reinterpret_cast<char *>(value) + offset);
			if (PQgetisnull(result, row, col))
			{
				target->setNull();
				return true;
			}
			char const *text = PQgetvalue(result, row, col);
			int const length = PQgetlength(result, row, col);
			char *end = nullptr;
			errno = 0;
			switch (kind)
			{
				case Signed:
				case Unsigned:
				case Signed64:
				{
					long long const n = std::strtoll(text, &end, 10);
					if (errno || end == text || *end)
						return false;
					// NetworkId and BindableInt64 use string buffers for OCI.
					// Reject an invalid decimal before the caller parses it.
					if (kind == Signed64)
					{
						static_cast<BindableInt64 *>(target)->setValue(n);
						break;
					}
					// Both 32-bit types use signed int32 on disk (schema 272).
					if (n < INT32_MIN || n > INT32_MAX)
						return false;
					if (kind == Signed)
						static_cast<BindableInt32 *>(target)->setValue(static_cast<int32_t>(n));
					else
						static_cast<BindableUint32 *>(target)->setValue(static_cast<uint32_t>(n));
					break;
				}
				case Real:
				{
					double const n = std::strtod(text, &end);
					if (end == text || *end || !std::isfinite(n))
						return false;
					static_cast<BindableDouble *>(target)->setValue(n);
					break;
				}
				case Boolean:
				{
					// OCI binds CHAR(1) as one byte. Only 'Y' means true,
					// including for legacy blank and numeric flag values.
					constexpr Oid bpchar = 1042;
					bool const legacy = PQftype(result, col) == bpchar;
					bool const escapedByte = legacy && length == 4 &&
						PgText::reserved(reinterpret_cast<unsigned char const *>(text));
					if ((!escapedByte && length != 1) || (!legacy && !std::strchr("YNtf01", *text)))
						return false;
					static_cast<BindableBool *>(target)->setValue(*text == 'Y' || (!legacy && (*text == 't' || *text == '1')));
					break;
				}
				case String:
				case UnicodeString:
				{
					void *buffer;
					int capacity;
					if (kind == String)
					{
						auto *s = static_cast<BindableStringBase *>(target);
						buffer = s->getBuffer();
						capacity = s->getS();
					}
					else
					{
						auto *s = static_cast<BindableUnicodeBase *>(target);
						buffer = s->getBuffer();
						capacity = s->getS();
					}
					// Even a fully escaped result needs at most four bytes per
					// stored byte. The buffer limit applies after unescaping.
					if (length > 4 * capacity)
						return false;
					std::string_view bytes(text, static_cast<size_t>(length));
					std::string decoded;
					if (bytes.find("\xf3\xb0") != std::string_view::npos)
					{
						decoded = PgText::decode(bytes);
						bytes = decoded;
					}
					if (bytes.size() > static_cast<size_t>(capacity))
						return false;
					std::memcpy(buffer, bytes.data(), bytes.size());
					static_cast<char *>(buffer)[bytes.size()] = '\0';
					*target->getIndicator() = static_cast<int>(bytes.size());
					break;
				}
				case Array: return false;
			}
			return true;
		}
	};

	class PostgresQuery final : public QueryImpl
	{
	public:
		explicit PostgresQuery(Query *query) : QueryImpl(query) {}
		Protocol getProtocol() const override { return PROTOCOL_POSTGRESQL; }
		bool setup(Session *session) override
		{
			m_session = dynamic_cast<PostgresSession *>(session);
			return m_session != nullptr;
		}
		bool prepare() override;
		bool exec() override;
		int fetch() override;
		void done() override
		{
			m_result.reset();
			m_session = nullptr;
		}
		int rowCount() override
		{
			if (!m_result)
				return 0;
			long long const count = std::strtoll(PQcmdTuples(m_result.get()), nullptr, 10);
			return count < 0 || count > INT_MAX ? -1 : static_cast<int>(count);
		}
		void setColArrayMode(size_t stride, size_t count) override
		{
			m_stride = stride;
			m_batch = count;
		}

		bool bindCol(BindableInt32 &v) override { return column(v, Field::Signed); }
		bool bindCol(BindableUint32 &v) override { return column(v, Field::Unsigned); }
		bool bindCol(BindableDouble &v) override { return column(v, Field::Real); }
		bool bindCol(BindableBool &v) override { return column(v, Field::Boolean); }
		bool bindCol(BindableStringBase &v) override { return column(v, dynamic_cast<BindableInt64 *>(&v) ? Field::Signed64 : Field::String); }
		bool bindCol(BindableUnicodeBase &v) override { return column(v, Field::UnicodeString); }
		bool bindParameter(BindableInt32 &v) override { return parameter(v, Field::Signed); }
		bool bindParameter(BindableUint32 &v) override { return parameter(v, Field::Unsigned); }
		bool bindParameter(BindableDouble &v) override { return parameter(v, Field::Real); }
		bool bindParameter(BindableBool &v) override { return parameter(v, Field::Boolean); }
		bool bindParameter(BindableStringBase &v) override { return parameter(v, dynamic_cast<BindableInt64 *>(&v) ? Field::Signed64 : Field::String); }
		bool bindParameter(BindableUnicodeBase &v) override { return parameter(v, Field::UnicodeString); }
		bool bindParameter(BindableVarray &v) override { return parameter(v, Field::Array); }
		std::string outputDataValues() const override { return "PostgreSQL parameters omitted"; }

	private:
		bool column(Bindable &v, Field::Kind k) { m_columns.push_back({&v, k}); return true; }
		bool parameter(Bindable &v, Field::Kind k) { m_params.push_back({&v, k}); return true; }
		PostgresSession *m_session = nullptr;
		PgResult m_result{nullptr, PQclear};
		std::vector<Field> m_params;
		std::vector<Field> m_columns;
		PostgresStatement m_statement;
		size_t m_stride = 0;
		size_t m_batch = 1;
		int m_next = 0;
	};

	bool PostgresQuery::prepare()
	{
		m_result.reset();
		m_columns.clear();
		m_params.clear();
		m_stride = 0;
		m_batch = 1;
		m_next = 0;
		std::string source;
		m_query->getSQL(source);
		bool const cursor = m_query->getMode() == Query::MODE_PLSQL_REFCURSOR;
		if (!m_query->bindParameters() || ((cursor || m_query->getMode() == Query::MODE_SQL) && !m_query->bindColumns()))
			return m_session->error("invalid SWG parameter or column bindings");
		if (m_batch == 0 || m_batch > INT_MAX || (m_batch > 1 && !m_stride))
			return m_session->error("invalid row batch size");
		if (!m_statement.prepare(source, m_params.size(), cursor))
			return m_session->error(("invalid SWG database call: " + source).c_str());
		return true;
	}

	bool PostgresQuery::exec()
	{
		if (!prepare())
			return false;
		std::vector<std::string> storage(m_statement.inputs.size());
		std::vector<char const *> values(storage.size(), nullptr);
		size_t arrayLength = 0;
		bool seenArray = false;
		for (size_t i = 0; i < values.size(); ++i)
		{
			Field const &param = m_params[m_statement.inputs[i]];
			if (param.kind == Field::Array)
			{
				size_t size = static_cast<BindableVarray *>(param.value)->size();
				// unnest() pads shorter arrays with NULLs, which would silently
				// pair the wrong data with an object if a column was omitted.
				if (seenArray && size != arrayLength)
					return m_session->error("batch parameters have different lengths");
				arrayLength = size;
				seenArray = true;
			}
			else if (param.value->isNull() || !*param.value->getIndicator())
				continue;
			if (!param.encode(storage[i]))
				return m_session->error("invalid PostgreSQL parameter");
			values[i] = storage[i].c_str();
		}
		m_result = m_session->execute(m_statement.sql, static_cast<int>(values.size()), values.data());
		if (!m_result)
			return false;

		size_t const fields = static_cast<size_t>(PQnfields(m_result.get()));
		if (!m_statement.outputs.empty())
		{
			if (PQntuples(m_result.get()) != 1 || fields != m_statement.outputs.size())
				return m_session->error(("unexpected output parameters: " + m_statement.sql).c_str());
			for (size_t i = 0; i < fields; ++i)
				if (!m_params[m_statement.outputs[i]].read(m_result.get(), 0, static_cast<int>(i)))
					return m_session->error(("invalid output parameter: " + m_statement.sql).c_str());
		}
		if (!m_columns.empty() && fields != m_columns.size())
			return m_session->error(("unexpected result column count: " + m_statement.sql).c_str());
		return true;
	}

	int PostgresQuery::fetch()
	{
		if (!m_result || m_columns.empty())
			return 0;
		int const count = std::min(static_cast<int>(m_batch), PQntuples(m_result.get()) - m_next);
		for (int row = 0; row < count; ++row)
			for (size_t i = 0; i < m_columns.size(); ++i)
				if (!m_columns[i].read(m_result.get(), m_next + row, static_cast<int>(i), row * m_stride))
				{
					m_session->error(("invalid result column " + std::to_string(i+1) + ": " + m_statement.sql).c_str());
					return -1;
				}
		m_next += count;
		return count;
	}
}

QueryImpl *PostgresSession::createQueryImpl(Query *owner) const
{
	return new PostgresQuery(owner);
}
}
