// Standalone unit tests for DB::PostgresStatement and DB::postgresDouble.
// Compiles directly against src_postgresql/PostgresStatement.cpp and PgValue.h
// with no JNI, Oracle, Boost, or libpq dependency (works on -m64 and -m32).
#include "PgValue.h"
#include "PgText.h"
#include "PostgresStatement.h"

#include <cfloat>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <string>
#include <vector>

namespace
{
	int g_failures = 0;

	void expect(bool ok, char const *message)
	{
		if (!ok)
		{
			std::cerr << "FAIL: " << message << "\n";
			++g_failures;
		}
	}

	void expectVec(std::vector<size_t> const &got, std::vector<size_t> const &want, char const *message)
	{
		if (got != want)
		{
			std::cerr << "FAIL: " << message << " (got [";
			for (size_t i = 0; i < got.size(); ++i)
				std::cerr << (i ? "," : "") << got[i];
			std::cerr << "], want [";
			for (size_t i = 0; i < want.size(); ++i)
				std::cerr << (i ? "," : "") << want[i];
			std::cerr << "])\n";
			++g_failures;
		}
	}

	void testText()
	{
		std::string all;
		for (int i = 0; i != 256; ++i)
			all += static_cast<char>(i);
		std::string const markers = DB::PgText::encode(std::string(1, '\0')) + "\xf3\xb0\x83\xbf";
		std::string const valid = "a\té星🎲";
		expect(DB::PgText::encode(valid) == valid, "ordinary UTF-8 unchanged");
		expect(DB::PgText::encode(std::string(1, '\0')) == "\xf3\xb0\x80\x80", "NUL mapping matches importer");
		for (std::string const &input : {std::string(), all, markers, markers + all + markers,
		                                  valid, std::string(4000, '\0'), std::string("\xc0\x80\xed\xa0\x80\xf4\x90\x80\x80")})
		{
			std::string const encoded = DB::PgText::encode(input);
			expect(encoded.find('\0') == std::string::npos, "never send NUL in a text parameter");
			expect(DB::PgText::decode(encoded) == input, "byte-exact text round trip");
		}
	}

	void testSignatures()
	{
		DB::PostgresStatement st;

		// loader_get_version_number (2 trailing outputs, false)
		expect(st.prepare("begin loader.get_version_number(:v, :m); end;", 2, false),
		       "loader_get_version_number prepares");
		expect(st.sql == "select * from loader_get_version_number()", "loader_get_version_number sql");
		expectVec(st.inputs, {}, "loader_get_version_number inputs");
		expectVec(st.outputs, {0, 1}, "loader_get_version_number outputs");

		// loader_locate_structure (4 trailing outputs, false)
		expect(st.prepare("begin loader.locate_structure(:id, :found, :x, :y, :z); end;", 5, false),
		       "loader_locate_structure prepares");
		expect(st.sql == "select * from loader_locate_structure($1)", "loader_locate_structure sql");
		expectVec(st.inputs, {0}, "loader_locate_structure inputs");
		expectVec(st.outputs, {1, 2, 3, 4}, "loader_locate_structure outputs");

		// loader_verify_character (8 trailing outputs, false)
		expect(st.prepare("begin loader.verify_character(:sid, :cid, :gold, :a, :b, :c, :d, :e, :f, :g, :h); end;", 11, false),
		       "loader_verify_character prepares");
		expect(st.sql == "select * from loader_verify_character($1, $2, $3)", "loader_verify_character sql");
		expectVec(st.inputs, {0, 1, 2}, "loader_verify_character inputs");
		expectVec(st.outputs, {3, 4, 5, 6, 7, 8, 9, 10}, "loader_verify_character outputs");

		// login_register_new_cluster (1 trailing output, false)
		expect(st.prepare("begin login.register_new_cluster(:name, :addr, :id); end;", 3, false),
		       "login_register_new_cluster prepares");
		expect(st.sql == "select * from login_register_new_cluster($1, $2)", "login_register_new_cluster sql");
		expectVec(st.inputs, {0, 1}, "login_register_new_cluster inputs");
		expectVec(st.outputs, {2}, "login_register_new_cluster outputs");

		// admin_restore_character (3 trailing outputs, false)
		expect(st.prepare("begin admin.restore_character(:id, :r1, :r2, :r3); end;", 4, false),
		       "admin_restore_character prepares");
		expect(st.sql == "select * from admin_restore_character($1)", "admin_restore_character sql");
		expectVec(st.inputs, {0}, "admin_restore_character inputs");
		expectVec(st.outputs, {1, 2, 3}, "admin_restore_character outputs");

		// objectidmanager_get_ids (2 trailing outputs, true = returns first input)
		expect(st.prepare("begin objectidmanager.get_ids(:count, :start_id, :end_id); end;", 3, false),
		       "objectidmanager_get_ids prepares");
		expect(st.sql == "select * from objectidmanager_get_ids($1)", "objectidmanager_get_ids sql");
		expectVec(st.inputs, {0}, "objectidmanager_get_ids inputs");
		expectVec(st.outputs, {0, 1, 2}, "objectidmanager_get_ids outputs");

		// Insufficient bind count rejected for known signature
		expect(!st.prepare("begin loader.get_version_number(:v); end;", 1, false),
		       "loader_get_version_number rejects too few binds");
	}

	void testNativeAndCallForms()
	{
		DB::PostgresStatement st;

		// Native $1/$2 passthrough
		expect(st.prepare("select id, name from object_templates where id = $1 and name = $2", 2, false),
		       "native $1/$2 passthrough");
		expect(st.sql == "select id, name from object_templates where id = $1 and name = $2",
		       "native sql unchanged");
		expectVec(st.inputs, {0, 1}, "native inputs");
		expectVec(st.outputs, {}, "native outputs");
		expect(!st.prepare("", 0, false), "empty native sql rejected");

		// Scalar return call
		expect(st.prepare("begin :rc := persister.subtract_money_from_object(:oid, :amt); end;", 3, false),
		       "scalar return prepares");
		expect(st.sql == "select * from persister_subtract_money_from_object($1, $2)", "scalar return sql");
		expectVec(st.inputs, {1, 2}, "scalar return inputs");
		expectVec(st.outputs, {0}, "scalar return outputs");

		// Cursor return call: result slot is not added to outputs
		expect(st.prepare("begin :rc := loader.load_scripts(); end;", 0, true),
		       "cursor return prepares");
		expect(st.sql == "select * from loader_load_scripts()", "cursor return sql");
		expectVec(st.inputs, {}, "cursor return inputs");
		expectVec(st.outputs, {}, "cursor return outputs");

		// Schema-qualified + numeric literal + whitespace/newlines (after "begin " prefix)
		expect(st.prepare("begin \n  public.login.get_cluster_list( :flag , 1 );\nend;", 1, false),
		       "schema-qualified literal whitespace prepares");
		expect(st.sql == "select * from public.login_get_cluster_list($1, 1)",
		       "schema-qualified literal whitespace sql");
		expectVec(st.inputs, {0}, "schema-qualified inputs");
		expectVec(st.outputs, {}, "schema-qualified outputs");
	}

	void testNegativeAndInjectionControls()
	{
		DB::PostgresStatement st;
		expect(!st.prepare("begin loader.load_scripts(); drop table objects; end;", 0, false),
		       "semicolon injection rejected");
		expect(!st.prepare("begin loader.load_scripts('abc'); end;", 0, false),
		       "string literal arg rejected");
		expect(!st.prepare("begin loader.load_scripts(-1); end;", 0, false),
		       "negative numeric literal arg rejected");
		expect(!st.prepare("begin bad-owner.loader.load_scripts(); end;", 0, false),
		       "invalid owner identifier rejected");
		expect(!st.prepare("begin loader_load_scripts(); end;", 0, false),
		       "missing package dot rejected");
		expect(!st.prepare("begin :a-b := loader.load_scripts(); end;", 0, false),
		       "invalid return bind name rejected");
		expect(!st.prepare("begin loader.load_scripts(:x); end;", 0, false),
		       "bindCount too small rejected");
		expect(!st.prepare("begin loader.load_scripts(:x); end;", 2, false),
		       "bindCount too large rejected");
		expect(!st.prepare("begin loader.load_scripts(:x; end;", 1, false),
		       "missing closing paren rejected");
	}

	void testPostgresDoubleRoundTrip()
	{
		double const values[] = {
			0.0,
			-0.0,
			1e-9,
			1e-300,
			4.0399,
			1.2345678901234567,
			DBL_MAX,
			-DBL_MAX,
		};
		for (double v : values)
		{
			std::string const text = DB::postgresDouble(v);
			char *end = nullptr;
			double const parsed = std::strtod(text.c_str(), &end);
			expect(end != text.c_str() && *end == '\0', "postgresDouble emits valid decimal text");
			expect(parsed == v, "postgresDouble exact IEEE-754 round-trip");
			if (v == 0.0 && std::signbit(v))
				expect(std::signbit(parsed), "postgresDouble preserves -0.0 sign bit");
		}
		expect(DB::postgresDouble(1e-9) != "0.000000", "postgresDouble does not truncate 1e-9 to zero");
	}
}

int main()
{
	testText();
	testSignatures();
	testNativeAndCallForms();
	testNegativeAndInjectionControls();
	testPostgresDoubleRoundTrip();
	if (g_failures != 0)
	{
		std::cerr << g_failures << " test(s) failed\n";
		return 1;
	}
	std::cout << "test_pg_statement: OK\n";
	return 0;
}
