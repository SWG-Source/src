// ======================================================================
//
// db_binding_test.cpp
//
// Query-level tests of the 32-bit database bindings, against a scratch
// schema built with the normal database scripts. See README.md.
//
// Everything the test seeds is written in one transaction that is rolled
// back at the end. The only DDL is a scratch table and a scratch function
// (int32test_*), created before the transaction and dropped at the end.
//
// ======================================================================

#include "sharedDatabaseInterface/FirstSharedDatabaseInterface.h"
#include "sharedDatabaseInterface/Bindable.h"
#include "sharedDatabaseInterface/BindableNetworkId.h"
#include "sharedDatabaseInterface/DbBindableVarray.h"
#include "sharedDatabaseInterface/BufferString.h"
#include "sharedDatabaseInterface/DbCheckedConversion.h"
#include "sharedDatabaseInterface/DbQuery.h"
#include "sharedDatabaseInterface/DbServer.h"
#include "sharedDatabaseInterface/DbSession.h"

#include "TestConnection.h"

#include <cstdio>
#include <limits>
#include <type_traits>
#include <utility>
#include <cstdint>
#include <string>
#include <vector>

static int s_failures = 0;
static void check(bool ok, char const *what)
{
	printf("%s: %s\n", ok ? "PASS" : "FAIL", what);
	if (!ok)
		++s_failures;
}

// ----------------------------------------------------------------------

class SqlQuery : public DB::Query
{
public:
	explicit SqlQuery(std::string const &sql, QueryMode mode = MODE_DML) : m_sql(sql), m_mode(mode) {}
	virtual void getSQL(std::string &sql) { sql = m_sql; }
	virtual bool bindParameters() { return true; }
	virtual bool bindColumns() { return true; }
	virtual QueryMode getExecutionMode() const { return m_mode; }
private:
	std::string m_sql;
	QueryMode m_mode;
};

static bool run(DB::Session *session, std::string const &sql)
{
	SqlQuery q(sql);
	bool const ok = session->exec(&q);
	q.done();
	return ok;
}

// ----------------------------------------------------------------------
// The shape of ObjectsTableQuerySelect: loader.load_object's ref cursor,
// fetched in array mode.

struct LoadRow
{
	DB::BindableNetworkId object_id;
	DB::BindableDouble x, y, z, qw, qx, qy, qz;
	DB::BindableInt32 node_x, node_y, node_z;
	DB::BindableUint32 object_template_id;
};

class LoadObjectQuery : public DB::Query
{
public:
	explicit LoadObjectQuery(size_t batch, bool overflow = false) : m_data(batch), m_batch(batch), m_overflow(overflow) {}
	virtual void getSQL(std::string &sql)
	{
		if (getProtocol() == DB::PROTOCOL_POSTGRESQL)
		{
			// PostgreSQL checks the exact projection and rejects oversized ints on write.
			sql = "select object_id,x,y,z,quaternion_w,quaternion_x,quaternion_y,quaternion_z,";
			sql += m_overflow ? "case when object_id=770000007 then 3000000000 else node_x end" : "node_x";
			sql += ",node_y,node_z,object_template_id from loader_load_object() order by object_id";
		}
		else
			sql = "begin :result := loader.load_object; end;";
	}
	virtual bool bindParameters() { return true; }
	virtual bool bindColumns()
	{
		size_t skipSize = reinterpret_cast<char*>(&(m_data[1])) - reinterpret_cast<char*>(&(m_data[0]));
		setColArrayMode(skipSize, m_batch);
		LoadRow &r = m_data[0];
		return bindCol(r.object_id) && bindCol(r.x) && bindCol(r.y) && bindCol(r.z) && bindCol(r.qw) && bindCol(r.qx)
			&& bindCol(r.qy) && bindCol(r.qz) && bindCol(r.node_x) && bindCol(r.node_y) && bindCol(r.node_z) && bindCol(r.object_template_id);
	}
	virtual QueryMode getExecutionMode() const { return MODE_PLSQL_REFCURSOR; }
	std::vector<LoadRow> m_data;
private:
	size_t m_batch;
	bool m_overflow;
};

// ----------------------------------------------------------------------
// resource_types.depleted_timestamp in array mode (batch of 2): a NULL
// fetched into a row that held a value in the previous batch.

struct DepletedRow { DB::BindableNetworkId id; DB::BindableUint32 ts; DB::BindableDouble d; DB::BindableBool b; };
class DepletedQuery : public DB::Query
{
public:
	DepletedQuery() : m_data(2) {}
	virtual void getSQL(std::string &sql)
	{
		sql = getProtocol() == DB::PROTOCOL_POSTGRESQL
			? "select resource_id, depleted_timestamp, case when depleted_timestamp is not null then 1.5 end, case when depleted_timestamp is not null then 'Y' end from resource_types where resource_id between 770000101 and 770000103 order by resource_id"
			: "begin :result := int32test_null_cursor; end;";
	}
	virtual bool bindParameters() { return true; }
	virtual bool bindColumns()
	{
		size_t skip = reinterpret_cast<char*>(&m_data[1]) - reinterpret_cast<char*>(&m_data[0]);
		setColArrayMode(skip, 2);
		return bindCol(m_data[0].id) && bindCol(m_data[0].ts) && bindCol(m_data[0].d) && bindCol(m_data[0].b);
	}
	virtual QueryMode getExecutionMode() const { return MODE_PLSQL_REFCURSOR; }
	std::vector<DepletedRow> m_data;
};

// ----------------------------------------------------------------------

class VarrayInsertQuery : public DB::Query
{
public:
	virtual void getSQL(std::string &sql)
	{
		sql = getProtocol() == DB::PROTOCOL_POSTGRESQL
			? "insert into int32test_values (seq, v) select ord, value from unnest($1::bigint[]) with ordinality t(value, ord)"
			: "begin insert into int32test_values (seq, v) select rownum, column_value from table(:arr); end;";
	}
	virtual bool bindParameters() { return bindParameter(m_values); }
	virtual bool bindColumns() { return true; }
	virtual QueryMode getExecutionMode() const { return MODE_PROCEXEC; }
	DB::BindableVarrayNumber m_values;
};

class ReadCrcQuery : public DB::Query
{
public:
	virtual void getSQL(std::string &sql)
	{
		sql = getProtocol() == DB::PROTOCOL_POSTGRESQL
			? "select seq, case when seq <> 4 then v end, case when seq <> 4 then v end, coalesce(v::text, 'NULL') from int32test_values order by seq"
			: "select seq, case when seq <> 4 then v end, case when seq <> 4 then v end, nvl(to_char(v), 'NULL') from int32test_values order by seq";
	} // row 4 holds 2^40, which no 32-bit column can read
	virtual bool bindParameters() { return true; }
	virtual bool bindColumns() { return bindCol(seq) && bindCol(asInt32) && bindCol(asUint32) && bindCol(text); }
	virtual QueryMode getExecutionMode() const { return MODE_SQL; }
	DB::BindableInt32 seq;
	DB::BindableInt32 asInt32;
	DB::BindableUint32 asUint32;
	DB::BindableString<40> text;
};

class ParamInsertQuery : public DB::Query
{
public:
	virtual void getSQL(std::string &sql)
	{
		sql = getProtocol() == DB::PROTOCOL_POSTGRESQL
			? "insert into int32test_values (seq, v) values ($1, $2)"
			: "insert into int32test_values (seq, v) values (:seq, :v)";
	}
	virtual bool bindParameters() { return bindParameter(seq) && bindParameter(crc); }
	virtual bool bindColumns() { return true; }
	virtual QueryMode getExecutionMode() const { return MODE_DML; }
	DB::BindableInt32 seq;
	DB::BindableUint32 crc;
};

#ifdef DBLIBRARY_POSTGRESQL
class TextArrayQuery : public DB::Query
{
public:
	virtual void getSQL(std::string &sql)
	{
		sql = "select item, $2::text, $3::float8 from unnest($1::text[]) with ordinality as t(item, i) order by i";
	}
	virtual bool bindParameters() { return bindParameter(items) && bindParameter(label) && bindParameter(coordinate); }
	virtual bool bindColumns() { return bindCol(item) && bindCol(outputLabel) && bindCol(outputCoordinate); }
	virtual QueryMode getExecutionMode() const { return MODE_SQL; }
	DB::BindableVarrayString items;
	DB::BindableString<64> item;
	DB::BindableUnicode<64> label, outputLabel;
	DB::BindableDouble coordinate, outputCoordinate;
};

class IdQuery : public DB::Query
{
public:
	explicit IdQuery(std::string const &expression) : m_expression(expression) {}
	void getSQL(std::string &sql) override { sql = "select " + m_expression; }
	bool bindParameters() override { return true; }
	bool bindColumns() override { return bindCol(id); }
	QueryMode getExecutionMode() const override { return MODE_SQL; }
	DB::BindableNetworkId id;
private:
	std::string m_expression;
};

class AllocateQuery : public DB::Query
{
public:
	virtual void getSQL(std::string &sql) { sql = "begin objectidmanager.get_ids(:count,:first,:last); end;"; }
	virtual bool bindParameters() { return bindParameter(count) && bindParameter(first) && bindParameter(last); }
	virtual bool bindColumns() { return true; }
	virtual QueryMode getExecutionMode() const { return MODE_PROCEXEC; }
	DB::BindableInt32 count;
	DB::BindableInt64 first, last;
};
#else
class ReturnParamQuery : public DB::Query
{
public:
	virtual void getSQL(std::string &sql) { sql = "begin :n := :a + 1; :s := :t || 'x'; end;"; }
	virtual bool bindParameters() { return bindParameter(n) && bindParameter(a) && bindParameter(s) && bindParameter(t); }
	virtual bool bindColumns() { return true; }
	virtual QueryMode getExecutionMode() const { return MODE_PROCEXEC; }
	DB::BindableInt32 n, a;
	DB::BindableString<20> s, t;
};

#endif

class ReuseTextQuery : public DB::Query
{
public:
	void getSQL(std::string &sql) override
	{
		sql = getProtocol() == DB::PROTOCOL_POSTGRESQL
			? "select $1::text, $2::text, $3::char(1), $4::bigint"
			: "select :s, :u, :b, :n from dual";
	}
	bool bindParameters() override { return bindParameter(s) && bindParameter(u) && bindParameter(b) && bindParameter(n); }
	bool bindColumns() override { return bindCol(outS) && bindCol(outU) && bindCol(outB) && bindCol(outN); }
	QueryMode getExecutionMode() const override { return MODE_SQL; }

	DB::BindableString<4> s, outS;
	DB::BindableUnicode<4> u, outU;
	DB::BindableBool b, outB;
	DB::BindableInt64 n, outN;
};

class FlagQuery : public DB::Query
{
public:
	void getSQL(std::string &sql) override
	{
		sql = "select cast('Y' as char(1)), cast('1' as char(1)), cast(' ' as char(1)), cast('0' as char(1))";
		if (getProtocol() != DB::PROTOCOL_POSTGRESQL)
			sql += " from dual";
	}
	bool bindParameters() override { return true; }
	bool bindColumns() override { return bindCol(yes) && bindCol(one) && bindCol(blank) && bindCol(zero); }
	QueryMode getExecutionMode() const override { return MODE_SQL; }
	DB::BindableBool yes, one, blank, zero;
};

class NullQuery : public DB::Query
{
public:
	virtual void getSQL(std::string &sql)
	{
		sql = getProtocol() == DB::PROTOCOL_POSTGRESQL
			? "select null::integer"
			: "select cast(null as number) from dual";
	}
	virtual bool bindParameters() { return true; }
	virtual bool bindColumns() { return bindCol(value); }
	virtual QueryMode getExecutionMode() const { return MODE_SQL; }
	DB::BindableInt32 value;
};

// ----------------------------------------------------------------------
// The varray has fixed-width integer overloads only: a platform-width or
// unsigned argument has no single best overload and does not compile.

template <typename T, typename = void> struct CanPush : std::false_type {};
template <typename T> struct CanPush<T, decltype(void(std::declval<DB::BindableVarrayNumber &>().push_back(std::declval<T>())))> : std::true_type {};
static_assert(CanPush<int32_t>::value && CanPush<int64_t>::value, "fixed-width pushes compile");
static_assert(!CanPush<unsigned int>::value && !CanPush<uint32_t>::value && !CanPush<unsigned long>::value, "unsigned pushes do not compile");
static_assert(sizeof(long) == 8 ? !CanPush<long long>::value : !CanPush<long>::value, "the type that is not int64_t on this ABI does not compile");

// ----------------------------------------------------------------------

static void checkedConversionTests()
{
	uint8_t u8 = 7;
	check(!DB::checkedNarrow(int32_t(300), u8, "unit uint8 300", "harness") && u8 == 7, "checkedNarrow: 300 -> uint8 fails, destination unchanged");
	check(!DB::checkedNarrow(int32_t(-1), u8, "unit uint8 -1", "harness") && u8 == 7, "checkedNarrow: -1 -> uint8 fails");
	check(DB::checkedNarrow(int32_t(255), u8, "unit", "harness") && u8 == 255, "checkedNarrow: 255 -> uint8");
	int8_t i8 = 0;
	check(!DB::checkedNarrow(int32_t(-999), i8, "unit int8 -999 (a NULL column's sentinel)", "harness"), "checkedNarrow: -999 -> int8 fails");
	unsigned int ub4v = 0;
	check(!DB::checkedNarrow(static_cast<unsigned long long>(1) << 32, ub4v, "unit ub4 2^32", "harness"), "checkedNarrow: 2^32 -> ub4 fails");
	check(DB::checkedNarrow(size_t(4294967295u), ub4v, "unit", "harness") && ub4v == 4294967295u, "checkedNarrow: 2^32-1 -> ub4");
	unsigned short ub2v = 0;
	check(!DB::checkedNarrow(int(65536), ub2v, "unit ub2 65536", "harness"), "checkedNarrow: 65536 -> ub2 fails");
	check(DB::checkedNarrow(int(65535), ub2v, "unit", "harness") && ub2v == 65535, "checkedNarrow: 65535 -> ub2");
	int iv = 0;
	check(!DB::checkedNarrow(int64_t(2147483647) + 7 * 60 * 60, iv, "unit time + 7h", "harness"), "checkedNarrow: INT_MAX + 7h -> int fails");
	check(!DB::checkedNarrow(unsigned(2147483648u), iv, "unit", [](){ return std::string("lazy context"); }), "checkedNarrow: 2^31 -> int fails (lazy context)");
	check(DB::checkedNarrow(int64_t(-2147483647 - 1), iv, "unit", "harness") && iv == -2147483647 - 1, "checkedNarrow: INT_MIN -> int");
	size_t idx = 0;
	check(!DB::checkedNarrow(int32_t(-2), idx, "unit size_t -2", "harness"), "checkedNarrow: -2 -> size_t fails");
	DB::BindableInt32 fresh;
	check(fresh.isNull() && fresh.getValue() == -999, "BindableInt32 default is NULL (sentinel -999, not 0)");
	fresh = 5;
	check(!fresh.isNull() && fresh.getValue() == 5, "BindableInt32 set");
	fresh.setNull();
	check(fresh.isNull(), "BindableInt32 setNull");
	check(sizeof(int32_t) == 4, "int32_t is 4 bytes");
}

// ----------------------------------------------------------------------

int main()
{
	printf("ABI: %d-bit (sizeof(long)=%d)\n", static_cast<int>(sizeof(void*) * 8), static_cast<int>(sizeof(long)));
	checkedConversionTests();

	Int32TestConnection::Parameters const parameters = Int32TestConnection::fromEnvironment();
	DB::Server::setFatalOnError(false);
	DB::Server *server = DB::Server::create(parameters.dsn.c_str(), parameters.user.c_str(), parameters.password.c_str(), DB::PROTOCOL_DEFAULT, false);
	DB::Session *session = server->getSession();
	check(session != nullptr, "connected to the scratch schema");
	if (!session)
		return 1;
	session->setFatalOnError(false);
	{
		// OCI used to add a terminator to the input indicator on every
		// execution and discard all following bytes at the first NUL.
		ReuseTextQuery q;
		std::string const raw("a\0\tb", 4);
		// Keep this shared test valid with legacy US7ASCII OCI clients.
		Unicode::String const wide = Unicode::String(2, uint16('x')) + uint16(0) + uint16('z');
		q.s = raw;
		q.u = wide;
		q.b = true;
		q.n = INT64_MIN;
		bool ok = true;
		for (int i = 0; i < 4 && ok; ++i)
		{
			ok = session->exec(&q) && q.fetch() == 1 &&
				*q.s.getIndicator() == 4 && *q.u.getIndicator() == 4 && *q.b.getIndicator() == 1 &&
				*q.n.getIndicator() == 20 && q.s.getValueASCII() == raw && q.outS.getValueASCII() == raw &&
				q.u.getValue() == wide && q.outU.getValue() == wide && q.outB.getValue() &&
				q.outN.getValue() == INT64_MIN && q.fetch() == 0;
			q.done();
		}
		check(ok, "reuse exact-length, embedded NUL, flag and int64 parameters without growing them");
		check(DB::BufferString(q.outS).getValueASCII() == q.s.getValueASCII() &&
			DB::BufferString(q.outU).getValue() == wide, "snapshot copies retain bytes beyond NUL");
		check(DB::BufferString(DB::BindableString<4>()).isNull() &&
			DB::BufferString(DB::BindableUnicode<4>()).isNull(), "snapshot copies retain NULL");
		q.s = std::string();
		q.u.setNull();
		q.b.setNull();
		q.n.setNull();
		check(session->exec(&q) && q.fetch() == 1 && q.outS.isNull() && q.outU.isNull() &&
			q.outB.isNull() && !q.outB.getValue() && q.outN.isNull() && q.outN.getValue() == 0,
			"empty and NULL clear previous text, flag and int64 values");
		q.done();
	}
	{
		FlagQuery flags;
		check(session->exec(&flags) && flags.fetch() == 1 && flags.yes.getValue() &&
			!flags.one.getValue() && !flags.blank.getValue() && !flags.blank.isNull() &&
			!flags.zero.getValue(), "only Y sets a legacy CHAR(1) flag, including blank and numeric flags");
		flags.done();
	}

	// --- scratch table (DDL commits, so before the transaction) ---
#ifdef DBLIBRARY_POSTGRESQL
	check(run(session, "create temporary table int32test_values (seq integer, v bigint)"), "create temporary int32test_values");
	{
		// Include isolated surrogates, NUL, both ends of the reserved
		// private-use interval and the largest Unicode scalar value.
		Unicode::String units;
		for (unsigned i = 0; i <= 0xffff; ++i)
			units += uint16(i);
		units += uint16(0xdb80);
		units += uint16(0xdc00);
		units += uint16(0xdb80);
		units += uint16(0xdcff);
		units += uint16(0xdbff);
		units += uint16(0xdfff);
		check(DB::BindableUnicodeBase::fromDatabase(DB::BindableUnicodeBase::toDatabase(units)) == units,
			"round-trip every UTF-16 code unit and supplementary boundaries");
		TextArrayQuery q;
		std::string const special = "a,b{c}\"\\' \n\t";
		check(q.items.create(session, "VAOFSTRING", parameters.schemaOwner(), 64), "create string array");
		check(q.items.push_back(special) && q.items.push_back(std::string("NULL")) &&
			q.items.push_back(std::string()) && q.items.push_back(true, special), "bind quoted, literal NULL, empty and null items");
		check(!q.items.push_back(std::string(65, 'x')), "reject oversized array items");
		q.coordinate.setValue(0.0000000000000007321);
		q.label.setValue(Unicode::utf8ToWide("M\xc3\xb6we \xe6\x98\x9f"));
		check(session->exec(&q), "execute string array with scalar parameters");
		check(q.fetch() == 1 && q.item.getValueASCII() == special, "array quoting round trip");
		check(q.outputLabel.getValue() == q.label.getValue(), "multi-byte Unicode parameters round trip");
		check(q.outputCoordinate.getValue() == q.coordinate.getValue(), "small double round trip");
		check(q.fetch() == 1 && !q.item.isNull() && q.item.getValueASCII() == "NULL", "literal NULL text");
		check(q.fetch() == 1 && q.item.isNull(), "empty array string stored as NULL");
		check(q.fetch() == 1 && q.item.isNull() && q.fetch() == 0, "NULL item and end of cursor");
		q.items.clear();
		check(q.items.push_back(std::string("second")) && session->exec(&q) && q.fetch() == 1 &&
			q.item.getValueASCII() == "second" && q.fetch() == 0, "reuse query with a different array");
		q.items.clear();
		Unicode::String const plain = Unicode::utf8ToWide("Batterie étoile");
		Unicode::String const auction = plain + uint16('\t') + uint16(0) + Unicode::utf8ToWide(" (iron)      5") + uint16(0);
		q.label.setValue(auction);
		DB::BindableUnicode<64> const copied(q.label);
		check(copied.getValue() == auction, "copy a Unicode string containing delimiters");
		check(q.items.push_back(false, copied.getValue()) && session->exec(&q) && q.fetch() == 1 &&
			q.item.getValueASCII() == Unicode::wideToUTF8(auction) &&
			q.outputLabel.getValue() == auction && q.fetch() == 0,
			"preserve literal tabs and multiple NULs in scalar and array auction names");
		q.items.clear();
		Unicode::String const pairs = Unicode::String(56, uint16('x')) +
			uint16(0xd83c) + uint16(0xdfb2) + uint16(0xdb80) + uint16(0xdc00);
		q.label.setValue(pairs);
		check(q.items.push_back(pairs) && session->exec(&q) && q.fetch() == 1 &&
			q.item.getValueASCII() == std::string(56, 'x') + "\xf0\x9f\x8e\xb2\xf3\xb0\x80\x80" &&
			q.outputLabel.getValue() == pairs && q.fetch() == 0,
			"supplementary Unicode and literal escape at the 64-byte boundary");
		DB::BufferString const saved(q.outputLabel);
		check(saved.getValue() == pairs && saved.getValueASCII() == q.item.getValueASCII(),
			"copy a full-width Unicode column without growing surrogate pairs");
		q.items.clear();
		std::string const raw = std::string("\0\t\xff\xf3\xb0\x80\x80", 7) + std::string(57, '\0');
		DB::BindableString<64> assigned;
		assigned = raw;
		DB::BindableString<64> const rawCopy(assigned);
		char rawBuffer[65];
		check(std::string(rawCopy.getValue(rawBuffer, sizeof(rawBuffer)), 64) == raw && !rawBuffer[64],
			"copy the bytes following the first NUL into a caller buffer");
		q.label.setValue(Unicode::String(64, uint16(0)));
		check(q.items.push_back(rawCopy.getValueASCII()) && session->exec(&q) && q.fetch() == 1 &&
			q.item.getValueASCII() == raw && q.outputLabel.getValue() == q.label.getValue() &&
			!q.outputLabel.isNull() && q.fetch() == 0, "raw bytes and NULs at the exact decoded byte limit");
		q.done();
	}
#else
	run(session, "begin execute immediate 'drop table int32test_values'; exception when others then null; end;");
	check(run(session, "create table int32test_values (seq number, v number)"), "create scratch table int32test_values");
	check(run(session, "create or replace function int32test_null_cursor return sys_refcursor as c sys_refcursor; begin open c for "
		"select resource_id, depleted_timestamp, case when depleted_timestamp is null then null else 1.5 end, case when depleted_timestamp is null then null else 'Y' end "
		"from resource_types where resource_id between 770000101 and 770000103 order by resource_id; return c; end;"), "create the scratch cursor function");
#endif


	// --- varray adapters: each column pushed at its own width, NULL as NULL ---
	{
		VarrayInsertQuery q;
		check(q.m_values.create(session, "VAOFNUMBER", parameters.schemaOwner()), "create VAOFNUMBER varray");
		DB::BindableUint32 crc(2404701341u);
		DB::BindableInt32 nullInt;
		DB::BindableInt32 negative(-5);
		DB::BindableInt64 wide(int64(1) << 40);
		DB::BindableUint32 nullCrc;
		check(q.m_values.push_back(crc), "push BindableUint32 2404701341");
		check(q.m_values.push_back(nullInt), "push NULL BindableInt32");
		check(q.m_values.push_back(negative), "push BindableInt32 -5");
		check(q.m_values.push_back(wide), "push BindableInt64 2^40");
		check(q.m_values.push_back(nullCrc.isNull(), nullCrc), "push NULL BindableUint32 (IsNULL form)");
		DB::BindableDouble nullDouble;
		DB::BindableUint32 callTime(0x80000000u);
		check(q.m_values.push_back(nullDouble), "push NULL BindableDouble (no value read, no conversion)");
		check(q.m_values.push_back(callTime), "push BindableUint32 call time 0x80000000");
		check(session->exec(&q), "insert varray through table(:arr)");
		q.done();
		q.m_values.free();
	}
	// --- scalar parameter bind of a CRC ---
	{
		ParamInsertQuery q;
		q.seq = 8;
		q.crc = 4294967295u;
		check(session->exec(&q), "insert BindableUint32 4294967295 as a parameter");
		check(q.rowCount() == 1, "rowCount() of that insert is 1");
		q.done();
	}
	{
		ReadCrcQuery q;
		check(session->exec(&q), "select int32test_values");
		std::vector<std::string> text;
		std::vector<bool> nulls;
		std::vector<uint32_t> asUnsigned;
		std::vector<int32_t> asSigned;
		while (q.fetch() > 0)
		{
			text.push_back(q.text.getValueASCII());
			nulls.push_back(q.asInt32.isNull());
			asUnsigned.push_back(q.asUint32.getValue());
			asSigned.push_back(q.asInt32.getValue());
		}
		q.done();
		check(text.size() == 8, "eight rows stored");
		if (text.size() == 8)
		{
			printf("  stored: %s | %s | %s | %s | %s | %s | %s | %s\n", text[0].c_str(), text[1].c_str(), text[2].c_str(), text[3].c_str(), text[4].c_str(), text[5].c_str(), text[6].c_str(), text[7].c_str());
			check(text[5] == "NULL", "NULL BindableDouble element stored as NULL");
			check(text[6] == "-2147483648" && asUnsigned[6] == 0x80000000u, "call time 0x80000000 stored as -2147483648, read back bit-exactly as 2147483648");
			check(text[0] == "-1890265955" && asUnsigned[0] == 2404701341u, "CRC 2404701341 stored as -1890265955 and read back as 2404701341");
			check(text[1] == "NULL" && nulls[1], "NULL BindableInt32 element stored as NULL (not 0, not -999)");
			check(text[2] == "-5" && asSigned[2] == -5, "BindableInt32 -5 round-trips");
			check(text[3] == "1099511627776", "BindableInt64 2^40 stored at 64 bits");
			check(text[4] == "NULL", "NULL BindableUint32 element stored as NULL");
			check(text[7] == "-1" && asUnsigned[7] == 4294967295u, "CRC 4294967295 parameter stored as -1, read back as 4294967295");
		}
	}
#ifndef DBLIBRARY_POSTGRESQL
	{
		ReturnParamQuery q;
		q.a = 41;
		q.t = std::string("abc");
		q.n.setNull();
		q.s.setNull();
		check(session->exec(&q), "PL/SQL in/out int and string parameters (bind lengths through preprocessBinds)");
		check(q.n.getValue() == 42 && q.s.getValueASCII() == "abcx" && q.t.getValueASCII() == "abc",
			"PL/SQL input length unchanged and output parameters correct");
		q.done();
		std::string const raw = std::string(17, 'a') + std::string("\0b", 2);
		q.t = raw;
		check(session->exec(&q) && q.t.getValueASCII() == raw && q.s.getValueASCII() == raw + 'x' &&
			!static_cast<char *>(q.s.getBuffer())[20], "PL/SQL input and full output preserve embedded NUL");
		q.done();
	}
#endif
	{
		NullQuery q;
		check(session->exec(&q) && q.fetch() == 1, "select NULL into BindableInt32");
		check(q.value.isNull(), "NULL column fetched as NULL");
		q.done();
	}
	run(session, "drop table int32test_values");

	// --- the object load path, in one transaction that is rolled back ---
	check(session->setAutoCommitMode(false), "manual commit mode");
#ifdef DBLIBRARY_POSTGRESQL
	{
		AllocateQuery q;
		q.count = 10;
		check(session->exec(&q) && q.count.getValue() > 0 &&
			q.last.getValue() - q.first.getValue() + 1 == q.count.getValue(), "object ID INOUT and both 64-bit OUT parameters");
		q.done();
	}
	check(run(session, "select loader_ensure_list()"), "initialize the session's locator table");
	check(run(session, "insert into objects (object_id, node_x, node_y, node_z) select 770000000 + i, i, 1, 2 from generate_series(1,10) i"), "seed objects 770000001..770000010");
#else
	check(run(session, "insert into objects (object_id, node_x, node_y, node_z) select 770000000 + level, level, 1, 2 from dual connect by level <= 10"), "seed objects 770000001..770000010");
#endif
	check(run(session, "update objects set object_template_id = -1890265955, node_x = 7, node_y = 8, node_z = 9 where object_id = 770000002"), "give object 770000002 a negative template CRC");
	check(run(session, "insert into object_list (object_id) select object_id from objects where object_id between 770000001 and 770000010"), "fill object_list with the 10 objects");

	{
		LoadObjectQuery q(4); // 10 objects: batches of 4, 4 and a short final 2
		check(session->exec(&q), "exec loader.load_object");
		std::vector<int> batches;
		bool crcOk = false;
		bool staleUntouched = false;
		int rows;
		while ((rows = q.fetch()) > 0)
		{
			batches.push_back(rows);
			for (int i = 0; i < rows; ++i)
			{
				if (q.m_data[i].object_id.getValue() == NetworkId(static_cast<NetworkId::NetworkIdType>(770000002)))
					crcOk = (q.m_data[i].object_template_id.getValue() == 2404701341u && q.m_data[i].node_x.getValue() == 7);
			}
			if (batches.size() == 3)
			{
				// rows 2 and 3 of the batch were nulled after batch 2, and the
				// short final batch must not revive them from stale indicators
				staleUntouched = q.m_data[2].node_x.isNull() && q.m_data[3].node_x.isNull()
					&& q.m_data[2].object_template_id.isNull() && q.m_data[3].object_template_id.isNull()
					&& !q.m_data[0].node_x.isNull() && !q.m_data[1].node_x.isNull();
			}
			for (size_t i = 0; i < q.m_data.size(); ++i)
			{
				q.m_data[i].node_x.setNull();
				q.m_data[i].object_template_id.setNull();
			}
		}
		check(rows == 0, "load finished without error");
		printf("  batches:");
		for (size_t i = 0; i < batches.size(); ++i)
			printf(" %d", batches[i]);
		printf("\n");
		check(batches.size() == 3 && batches[0] == 4 && batches[1] == 4 && batches[2] == 2, "fetch returned 4, 4, 2");
		check(crcOk, "stored template CRC -1890265955 loads as uint32 2404701341");
		check(staleUntouched, "short final batch post-processed only its 2 rows");
		q.done();
	}

	// --- a NULL fetched into a reused row must not inherit the previous batch's value ---
	check(run(session, "insert into resource_types (resource_id, resource_name, depleted_timestamp) values (770000101, 'int32test_a', 5)")
		&& run(session, "insert into resource_types (resource_id, resource_name, depleted_timestamp) values (770000102, 'int32test_b', 7)")
		&& run(session, "insert into resource_types (resource_id, resource_name, depleted_timestamp) values (770000103, 'int32test_c', null)"),
		"seed resource types 770000101 (5), 770000102 (7), 770000103 (NULL)");
	{
		DepletedQuery q;
		check(session->exec(&q), "exec depleted-timestamp cursor");
		int rows;
		int batch = 0;
		bool inherited = true;
		while ((rows = q.fetch()) > 0)
		{
			++batch;
			if (batch == 1)
				check(rows == 2 && q.m_data[0].ts.getValue() == 5 && q.m_data[1].ts.getValue() == 7, "batch 1: 5 and 7");
			if (batch == 2)
			{
				DepletedRow const &r = q.m_data[0];
				printf("  batch 2 row 0: isNull=%d uint32=%u double=%g bool=%d\n", r.ts.isNull() ? 1 : 0, r.ts.getValue(), r.d.getValue(), r.b.getValue() ? 1 : 0);
				inherited = !(rows == 1 && r.ts.isNull() && r.ts.getValue() == 0 && r.d.getValue() == -999.0 && !r.b.getValue());
			}
		}
		check(batch == 2 && !inherited, "NULL depleted_timestamp in a reused row reads NULL with the type's null value, not the previous batch's 5 (double and bool too)");
		q.done();
	}
	// --- an int column outside int32 fails the load; nothing is clamped ---
#ifndef DBLIBRARY_POSTGRESQL
	check(run(session, "update objects set node_x = 3000000000 where object_id = 770000007"), "seed node_x = 3000000000 on object 770000007");
#endif
	check(run(session, "delete from object_list") && run(session, "insert into object_list (object_id) select object_id from objects where object_id between 770000001 and 770000010"), "refill object_list");
	{
		LoadObjectQuery q(4, true);
		bool execOk = session->exec(&q);
		int rows = execOk ? 0 : -1;
		bool clamped = false;
		int total = 0;
		if (execOk)
		{
			while ((rows = q.fetch()) > 0)
			{
				total += rows;
				for (int i = 0; i < rows; ++i)
				{
					int32_t const v = q.m_data[i].node_x.getValue();
					if (v == 2147483647 || v == -1294967296 || v == -2147483647 - 1)
						clamped = true;
				}
			}
		}
		printf("  exec=%d, last fetch=%d, rows delivered before the failure=%d\n", execOk ? 1 : 0, rows, total);
		check(rows < 0, "load of the out-of-range row fails (fetch returns -1)");
		check(!clamped, "no clamped or wrapped value was delivered");
		q.done();
	}

#ifdef DBLIBRARY_POSTGRESQL
	check(!session->commitTransaction(), "client-side fetch failure makes the entire snapshot rollback-only");
	check(run(session, "do $$ begin if exists (select from objects where object_id=770000001) then "
		"raise exception 'partial snapshot'; end if; end $$"), "rejected snapshot left no saved rows");
	check(run(session, "insert into biographies(object_id,biography) values (770000192,'before error')"),
		"stage data before a local bind error");
	{
		TextArrayQuery q;
		// Simulate a corrupt bound buffer. setValue() would sanitize it first.
		q.coordinate.setValue(1.0);
		*static_cast<double *>(q.coordinate.getBuffer()) = std::numeric_limits<double>::infinity();
		check(q.items.create(session, "VAOFSTRING", parameters.schemaOwner(), 64)
			&& q.items.push_back(std::string("test")) && !session->exec(&q), "reject a non-finite scalar before execution");
		q.done();
	}
	check(!session->setAutoCommitMode(true), "switching commit mode cannot commit after a bind error");
	check(run(session, "do $$ begin if exists (select from biographies where object_id=770000192) then "
		"raise exception 'partial save'; end if; end $$"), "failed mode change rolled back prior writes");
	{
		IdQuery q("v from (values ('-9223372036854775808'),('9223372036854775807'),(null)) t(v)");
		check(session->exec(&q) && q.fetch() == 1 && q.id.getValue().getValue() == INT64_MIN &&
			q.fetch() == 1 && q.id.getValue().getValue() == INT64_MAX &&
			q.fetch() == 1 && q.id.isNull() && q.fetch() == 0, "signed 64-bit ID limits and NULL");
		q.done();
	}
	for (char const *bad : {"'9223372036854775808'", "'-9223372036854775809'", "'1.5'", "'42x'", "''"})
	{
		IdQuery q(bad);
		check(session->exec(&q) && q.fetch() < 0, "reject malformed or out-of-range IDs");
		q.done();
		check(session->rollbackTransaction(), "rollback after invalid ID");
	}
	check(!run(session, "select 1 / 0"), "server rejects an invalid statement");
	check(!session->commitTransaction(), "failed transaction cannot report a successful commit");
	check(session->reset() && run(session, "select 1"), "session usable after rollback and reset");
#else
	check(session->rollbackTransaction(), "rollback: the scratch schema is unchanged");
	run(session, "drop function int32test_null_cursor");
#endif
	session->setAutoCommitMode(true);
	server->releaseSession(session);
	server->disconnect();
	delete server;

	printf("%s: %d failure(s)\n", s_failures == 0 ? "ALL PASSED" : "FAILED", s_failures);
	return s_failures == 0 ? 0 : 1;
}
