#include "sharedDatabaseInterface/FirstSharedDatabaseInterface.h"
#include "sharedDatabaseInterface/DbBindableVarray.h"
#include "sharedDatabaseInterface/DbBindableUnicode.h"
#include "sharedFoundation/NetworkId.h"
#include "PgValue.h"
#include "PgText.h"

#include <cmath>

namespace DB
{
BindableVarray::BindableVarray() : m_values("{"), m_size(0) {}
BindableVarray::~BindableVarray() = default;

bool BindableVarray::create(Session *session, std::string const &, std::string const &)
{
	clear();
	return session != nullptr;
}

void BindableVarray::clear()
{
	m_values = "{";
	m_size = 0;
}

void BindableVarray::free()
{
	clear();
}

// libpq receives one array parameter per column. This is the PostgreSQL
// array input format, never an SQL literal. Quoting even "NULL" preserves
// it as text. Empty strings represent SQL NULL in the existing SWG protocol.
bool BindableVarray::append(bool isNull, std::string const &value)
{
	if (m_size++)
		m_values += ',';
	if (isNull || value.empty())
		m_values += "NULL";
	else
	{
		m_values += '"';
		for (char ch : value)
		{
			if (ch == '"' || ch == '\\')
				m_values += '\\';
			m_values += ch;
		}
		m_values += '"';
	}
	return true;
}

bool BindableVarrayNumber::push_back(int32_t value) { return push_back(false, value); }
bool BindableVarrayNumber::push_back(int64_t value) { return push_back(false, value); }
bool BindableVarrayNumber::push_back(double value) { return push_back(false, value); }
bool BindableVarrayNumber::push_back(bool null, int32_t value) { return append(null, std::to_string(value)); }
bool BindableVarrayNumber::push_back(bool null, int64_t value) { return append(null, std::to_string(value)); }
bool BindableVarrayNumber::push_back(bool null, double value)
{
	return (null || std::isfinite(value)) && append(null, postgresDouble(value));
}
std::string BindableVarrayNumber::outputValue() const { return postgresArray(); }

BindableVarrayString::BindableVarrayString() : m_maxLength(0) {}
bool BindableVarrayString::create(Session *session, std::string const &name, std::string const &schema, size_t maxLength)
{
	m_maxLength = maxLength;
	return BindableVarray::create(session, name, schema);
}

bool BindableVarrayString::push_back(bool null, std::string const &value)
{
	return null ? append(true, {}) : value.size() <= m_maxLength && append(false, PgText::encode(value));
}
bool BindableVarrayString::push_back(bool null, Unicode::String const &value)
{
	return null ? append(true, {}) : push_back(false, BindableUnicodeBase::toDatabase(value));
}
bool BindableVarrayString::push_back(bool null, bool value) { return append(null, value ? "Y" : "N"); }
bool BindableVarrayString::push_back(bool null, NetworkId const &value) { return append(null, value.getValueString()); }
bool BindableVarrayString::push_back(bool null, BindableNetworkId const &value)
{
	return append(null, null ? std::string() : value.getValue().getValueString());
}
bool BindableVarrayString::push_back(bool null, BindableBool const &value) { return push_back(null, !null && value.getValue()); }
bool BindableVarrayString::push_back(std::string const &value) { return push_back(false, value); }
bool BindableVarrayString::push_back(Unicode::String const &value) { return push_back(false, value); }
bool BindableVarrayString::push_back(NetworkId const &value) { return push_back(false, value); }
bool BindableVarrayString::push_back(bool value) { return push_back(false, value); }
std::string BindableVarrayString::outputValue() const { return postgresArray(); }
}
