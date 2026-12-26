// Live libpq integration tests exercising the exact parameter encoding and
// query-call conventions used by src_postgresql against a real PostgreSQL DB.
// Uses PGDATABASE / standard libpq environment variables. Never commits mutations.
#include "PgValue.h"
#include "PostgresStatement.h"

#include <libpq-fe.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <sstream>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <string>
#include <vector>

namespace
{
	int g_failures = 0;

	void expect(bool ok, std::string const &message)
	{
		if (!ok)
		{
			std::cerr << "FAIL: " << message << "\n";
			++g_failures;
		}
	}

	// Matches DB::BindableVarray::append() in src_postgresql/DbBindableVarray.cpp.
	std::string encodePgArray(std::vector<std::string> const &items, std::vector<bool> const &isNull)
	{
		std::string out = "{";
		for (size_t i = 0; i < items.size(); ++i)
		{
			if (i > 0)
				out += ',';
			if (isNull[i] || items[i].empty())
				out += "NULL";
			else
			{
				out += '"';
				for (char ch : items[i])
				{
					if (ch == '"' || ch == '\\')
						out += '\\';
					out += ch;
				}
				out += '"';
			}
		}
		out += '}';
		return out;
	}

	bool execOk(PGconn *conn, char const *sql)
	{
		PGresult *res = PQexec(conn, sql);
		bool const ok = res && (PQresultStatus(res) == PGRES_COMMAND_OK || PQresultStatus(res) == PGRES_TUPLES_OK);
		if (!ok)
			std::cerr << "SQL error for [" << sql << "]: " << (conn ? PQerrorMessage(conn) : "null conn") << "\n";
		if (res)
			PQclear(res);
		return ok;
	}

	std::string normalized(std::string name)
	{
		if (name.compare(0, 2, "m_") == 0)
			name.erase(0, 2);
		name.erase(std::remove(name.begin(), name.end(), '_'), name.end());
		for (char &ch : name)
			ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
		return name;
	}

	void checkContracts(PGconn *conn)
	{
		// Prepare and describe, never execute, every fixed SWG statement.
		// This uses the production translator, libpq's parameter inference,
		// and the actual result columns of the installed functions and views.
		std::string line;
		size_t count = 0;
		while (std::getline(std::cin, line))
		{
			std::istringstream input(line);
			std::string label, slots, cursor, columns, source;
			if (!std::getline(input, label, '\t') || !std::getline(input, slots, '\t') ||
			    !std::getline(input, cursor, '\t') || !std::getline(input, columns, '\t') ||
			    !std::getline(input, source))
			{
				expect(false, "invalid query inventory line");
				continue;
			}
			DB::PostgresStatement st;
			if (!st.prepare(source, std::stoul(slots), cursor == "1"))
			{
				expect(false, label + " SQL doesn't match its parameter bindings: " + source.substr(0, 80));
				continue;
			}
			PGresult *plan = PQprepare(conn, "", st.sql.c_str(), 0, nullptr);
			bool const ok = plan && PQresultStatus(plan) == PGRES_COMMAND_OK;
			expect(ok, label + " " + PQerrorMessage(conn));
			PQclear(plan);
			if (!ok)
				continue;
			PGresult *meta = PQdescribePrepared(conn, "");
			if (!meta || PQresultStatus(meta) != PGRES_COMMAND_OK)
				expect(false, label + " failed to describe: " + PQerrorMessage(conn));
			else
			{
				expect(PQnparams(meta) == static_cast<int>(st.inputs.size()), label + " input arity");
				int const fields = PQnfields(meta);
				if (!st.outputs.empty())
					expect(fields == static_cast<int>(st.outputs.size()), label + " output arity");
				std::istringstream members(columns);
				int i = 0;
				for (std::string member; std::getline(members, member, ','); ++i)
				{
					if (i >= fields || fields == 1)
						continue;
					std::string const actual = PQfname(meta, i);
					size_t const split = member.find('|');
					expect(normalized(actual) == normalized(member.substr(0, split)) ||
					       normalized(actual) == normalized(member.substr(split + 1)),
					       label + " column " + std::to_string(i + 1) + " expected " + member + " got " + actual);
				}
				if (i || cursor == "1")
					expect(i == fields, label + " column count");
				++count;
			}
			PQclear(meta);
		}
		expect(count != 0, "no server queries checked");
		std::cout << "Described " << count << " fixed C++ query paths\n";
	}
}

int main(int argc, char **argv)
{
	char const *dbname = std::getenv("PGDATABASE");
	if (!dbname || !*dbname)
	{
		std::cout << "test_pg_libpq: SKIPPED (PGDATABASE not set)\n";
		return 0;
	}

	char const *keys[] = {"dbname", "client_encoding", nullptr};
	char const *vals[] = {dbname, "UTF8", nullptr};
	PGconn *conn = PQconnectdbParams(keys, vals, 0);
	if (!conn || PQstatus(conn) != CONNECTION_OK)
	{
		std::cerr << "FAIL: PQconnectdbParams failed: " << (conn ? PQerrorMessage(conn) : "null") << "\n";
		if (conn)
			PQfinish(conn);
		return 1;
	}

	// 1. Float8 shortest-precise round-trip via PQexecParams + DB::postgresDouble()
	double const doubles[] = {0.0, -0.0, 1e-9, 1e-300, 4.0399, 1.2345678901234567, -123456.789012345};
	for (double v : doubles)
	{
		std::string const encoded = DB::postgresDouble(v);
		char const *params[] = {encoded.c_str()};
		PGresult *res = PQexecParams(conn, "select $1::double precision", 1, nullptr, params, nullptr, nullptr, 0);
		expect(res && PQresultStatus(res) == PGRES_TUPLES_OK, "PQexecParams float8 succeeds");
		if (res && PQntuples(res) == 1)
		{
			char const *gotText = PQgetvalue(res, 0, 0);
			double const got = std::strtod(gotText, nullptr);
			expect(got == v, "float8 round-trip matches for " + encoded + " (got " + gotText + ")");
		}
		if (res)
			PQclear(res);
	}

	// 2. int4 bounds round-trip (-2147483648, 2147483647)
	for (char const *bound : {"-2147483648", "2147483647"})
	{
		char const *params[] = {bound};
		PGresult *res = PQexecParams(conn, "select $1::integer", 1, nullptr, params, nullptr, nullptr, 0);
		expect(res && PQresultStatus(res) == PGRES_TUPLES_OK && PQntuples(res) == 1,
		       std::string("int4 round-trip succeeds for ") + bound);
		if (res && PQntuples(res) == 1)
			expect(std::strcmp(PQgetvalue(res, 0, 0), bound) == 0,
			       std::string("int4 value matches for ") + bound);
		if (res)
			PQclear(res);
	}

	// 3. Array escaping matching DbBindableVarray::append() ("NULL" text vs SQL NULL, quotes, backslash, comma, UTF-8)
	{
		std::string const arr = encodePgArray(
			{"NULL", "", "a,b", "q\"u\\ote", "Étoile"},
			{false, true, false, false, false});
		char const *params[] = {arr.c_str()};
		PGresult *res = PQexecParams(
			conn,
			"select a[1], a[2] is null, a[3], a[4], a[5] from (select $1::text[] as a) s",
			1, nullptr, params, nullptr, nullptr, 0);
		expect(res && PQresultStatus(res) == PGRES_TUPLES_OK && PQntuples(res) == 1,
		       "array round-trip succeeds");
		if (res && PQntuples(res) == 1)
		{
			expect(std::strcmp(PQgetvalue(res, 0, 0), "NULL") == 0, "quoted NULL stays literal text");
			expect(std::strcmp(PQgetvalue(res, 0, 1), "t") == 0, "unquoted NULL stays SQL NULL");
			expect(std::strcmp(PQgetvalue(res, 0, 2), "a,b") == 0, "comma preserved");
			expect(std::strcmp(PQgetvalue(res, 0, 3), "q\"u\\ote") == 0, "quote and backslash preserved");
			expect(std::strcmp(PQgetvalue(res, 0, 4), "Étoile") == 0, "UTF-8 preserved");
		}
		if (res)
			PQclear(res);
	}

	// 4. Failed transaction rollback + connection recovery
	expect(execOk(conn, "begin"), "begin txn");
	expect(execOk(conn, "create temp table _swg_libpq_test (id integer primary key)"), "create temp table");
	PGresult *bad = PQexec(conn, "select 1 / 0");
	expect(bad && PQresultStatus(bad) == PGRES_FATAL_ERROR, "division by zero fails");
	if (bad)
		PQclear(bad);
	expect(execOk(conn, "rollback"), "rollback after error succeeds");
	PGresult *okAfter = PQexec(conn, "select 42");
	expect(okAfter && PQresultStatus(okAfter) == PGRES_TUPLES_OK && std::strcmp(PQgetvalue(okAfter, 0, 0), "42") == 0,
	       "session recovers cleanly after rollback");
	if (okAfter)
		PQclear(okAfter);

	// 5. Translate and execute loader_get_version_number() and objectidmanager_get_ids() inside rollback
	{
		DB::PostgresStatement st;
		expect(st.prepare("begin loader.get_version_number(:v, :m); end;", 2, false),
		       "prepare loader.get_version_number");
		PGresult *res = PQexec(conn, st.sql.c_str());
		expect(res && PQresultStatus(res) == PGRES_TUPLES_OK && PQntuples(res) == 1 && PQnfields(res) == 2,
		       "loader_get_version_number returns 1 row x 2 cols");
		if (res && PQntuples(res) == 1)
			expect(std::strcmp(PQgetvalue(res, 0, 0), "272") == 0, "version_number is 272");
		if (res)
			PQclear(res);

		expect(execOk(conn, "begin"), "begin allocator txn");
		expect(st.prepare("begin objectidmanager.get_ids(:count, :s, :e); end;", 3, false),
		       "prepare objectidmanager.get_ids");
		char const *params[] = {"5"};
		PGresult *idRes = PQexecParams(conn, st.sql.c_str(), 1, nullptr, params, nullptr, nullptr, 0);
		expect(idRes && PQresultStatus(idRes) == PGRES_TUPLES_OK && PQntuples(idRes) == 1 && PQnfields(idRes) == 3,
		       "objectidmanager_get_ids returns 1 row x 3 cols");
		if (idRes && PQntuples(idRes) == 1)
		{
			long long const actual = std::stoll(PQgetvalue(idRes, 0, 0));
			long long const startId = std::stoll(PQgetvalue(idRes, 0, 1));
			long long const endId = std::stoll(PQgetvalue(idRes, 0, 2));
			expect(actual >= 1 && (endId - startId + 1) == actual,
			       "objectidmanager_get_ids returns consistent range");
		}
		if (idRes)
			PQclear(idRes);
		expect(execOk(conn, "rollback"), "rollback allocator txn");
	}

	if (argc > 1 && std::string(argv[1]) == "--contracts")
		checkContracts(conn);
	PQfinish(conn);
	if (g_failures != 0)
	{
		std::cerr << g_failures << " test(s) failed\n";
		return 1;
	}
	std::cout << "test_pg_libpq: OK\n";
	return 0;
}
