#!/usr/bin/env python3
"""Unit tests for import_oracle.py helpers and PostgreSQL audit validation.

Runs offline by default (no Oracle or psycopg driver required). When PGDATABASE
is set in the environment, also exercises the extracted audit_pg.sql DO block
against that scratch database via psql (never mutates committed rows).
"""
import datetime
from decimal import Decimal
import os
from pathlib import Path
import re
import subprocess
import sys
import unittest
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
import import_oracle

try:
    import psycopg
    from psycopg import sql as pg_sql
except ImportError:
    psycopg = None
    pg_sql = None


class FakeCursor:
    def __init__(self, row):
        self.row = row
        self.queries = []

    def execute(self, query):
        self.queries.append(query)

    def fetchone(self):
        return self.row


class ImportOracleHelpersTest(unittest.TestCase):
    def test_account_evidence_is_passed_in_export_format(self):
        oracle = mock.MagicMock()
        cursor = oracle.cursor.return_value.__enter__.return_value
        cursor.fetchone.return_value = ("gcc64", "evidence")
        cursor.__iter__.return_value = [(-100, "player")]
        with mock.patch.object(subprocess, "run") as run:
            run.return_value.returncode = 0
            import_oracle.verify_account_rule(oracle, "stationIdScheme")
            self.assertEqual(run.call_args[1]["input"], b"label\tgcc64\tevidence\n-100\tplayer\tplayers.station_id\n")
            run.return_value.returncode = 1
            with self.assertRaisesRegex(ValueError, "contradicts"):
                import_oracle.verify_account_rule(oracle, "stationIdScheme")

    def test_commit_requires_value_verification(self):
        run = subprocess.run([sys.executable, import_oracle.__file__, "--commit"],
                             stderr=subprocess.PIPE, universal_newlines=True)
        self.assertEqual(run.returncode, 2)
        self.assertIn("--verify --commit", run.stderr)

    def test_text_is_lossless_in_every_column(self):
        markers = "".join(chr(0xF0000 + i) for i in range(256))
        samples = ("Batterie étoile\0      5", "Ore\t\0 (iron)\0     10",
                   "\0", "\0" * 4000, "Existing\tseparator", "🛰️", markers,
                   markers + "\0\t" + markers, "NULL", "", None, 42,
                   bytes(range(256)).decode("utf-8", "surrogateescape"))
        for raw in samples:
            encoded = import_oracle.encode_text(raw)
            if isinstance(raw, str):
                self.assertNotIn("\0", encoded)
                self.assertLessEqual(len(encoded), len(raw.encode("utf8", "surrogateescape")))
            self.assertEqual(import_oracle.decode_text(encoded), raw)
        self.assertNotEqual(import_oracle.encode_text("a\tb"), import_oracle.encode_text("a\0b"))
        self.assertEqual(import_oracle.encode_text("a\0b"), "a\U000f0000b")

    def test_canonicalize_null_and_empty_string_match(self):
        self.assertEqual(
            import_oracle.canonicalize_value(None),
            import_oracle.canonicalize_value(""),
        )
        self.assertNotEqual(
            import_oracle.canonicalize_value(None),
            import_oracle.canonicalize_value(" "),
        )

    def test_canonicalize_numeric_forms_match(self):
        self.assertEqual(
            import_oracle.canonicalize_value(1),
            import_oracle.canonicalize_value(Decimal("1.00")),
        )
        self.assertEqual(
            import_oracle.canonicalize_value(1),
            import_oracle.canonicalize_value(1.0),
        )
        self.assertEqual(
            import_oracle.canonicalize_value(Decimal("-0.00")),
            import_oracle.canonicalize_value(0),
        )
        self.assertEqual(
            import_oracle.canonicalize_value(-0.0),
            import_oracle.canonicalize_value(0.0),
        )
        self.assertEqual(
            import_oracle.canonicalize_value(Decimal("4.039900")),
            import_oracle.canonicalize_value(4.0399),
        )

    def test_canonicalize_datetime_and_strings(self):
        dt = datetime.datetime(2026, 9, 28, 12, 34, 56)
        self.assertEqual(
            import_oracle.canonicalize_value(dt),
            b"T2026-09-28 12:34:56",
        )
        self.assertNotEqual(
            import_oracle.canonicalize_value("ab"),
            import_oracle.canonicalize_value("a:b"),
        )
        self.assertEqual(
            import_oracle.canonicalize_value("Étoile"),
            import_oracle.canonicalize_value("Étoile"),
        )

    def test_multiset_digest_order_independent_and_multiplicity_sensitive(self):
        rows_a = [
            (1, -1890265955, Decimal("4.50"), None, "alpha"),
            (2, 100, Decimal("0.0"), "", "beta"),
        ]
        rows_b = [
            (2, 100, 0, None, "beta"),
            (1, -1890265955, 4.5, "", "alpha"),
        ]
        self.assertEqual(
            import_oracle.multiset_digest(rows_a),
            import_oracle.multiset_digest(rows_b),
        )
        # Single cell mutation must change the digest.
        rows_mutated = [
            (1, -1890265955, Decimal("4.51"), None, "alpha"),
            (2, 100, Decimal("0.0"), "", "beta"),
        ]
        self.assertNotEqual(
            import_oracle.multiset_digest(rows_a),
            import_oracle.multiset_digest(rows_mutated),
        )
        # Duplicate row multiplicity must change both count and digest.
        self.assertNotEqual(
            import_oracle.multiset_digest(rows_a),
            import_oracle.multiset_digest(rows_a + [rows_a[0]]),
        )
        self.assertNotEqual(
            import_oracle.multiset_digest([(1, "x"), (2, "y")]),
            import_oracle.multiset_digest([(1, "x"), (1, "x")]),
        )

    def test_canonicalize_type_aware_float_bpchar_and_exact_decimal(self):
        # float8: Oracle high-precision Decimal vs PostgreSQL IEEE-754 double.
        self.assertEqual(
            import_oracle.canonicalize_value(Decimal("4.03990000000000026858"), pg_type="float8"),
            import_oracle.canonicalize_value(4.0399, pg_type="float8"),
        )
        self.assertEqual(
            import_oracle.canonicalize_value(-0.0, pg_type="float8"),
            import_oracle.canonicalize_value(0.0, pg_type="float8"),
        )
        self.assertEqual(
            import_oracle.canonicalize_value(float("nan"), pg_type="float8"),
            import_oracle.canonicalize_value(Decimal("NaN"), pg_type="float8"),
        )
        self.assertNotEqual(
            import_oracle.canonicalize_value(4.0399, pg_type="float8"),
            import_oracle.canonicalize_value(4.039900000001, pg_type="float8"),
        )

        # float4: rounds consistently to IEEE-754 single precision.
        self.assertEqual(
            import_oracle.canonicalize_value(-0.0, pg_type="float4"),
            import_oracle.canonicalize_value(0.0, pg_type="float4"),
        )
        self.assertEqual(
            import_oracle.canonicalize_value(Decimal("1.500000000000"), pg_type="float4"),
            import_oracle.canonicalize_value(1.5, pg_type="float4"),
        )

        # CHAR padding is insignificant, but a blank flag differs from NULL.
        self.assertEqual(
            import_oracle.canonicalize_value("Y   ", pg_type="bpchar"),
            import_oracle.canonicalize_value("Y", pg_type="bpchar"),
        )
        self.assertNotEqual(
            import_oracle.canonicalize_value(" ", pg_type="bpchar"),
            import_oracle.canonicalize_value(None, pg_type="bpchar"),
        )
        self.assertNotEqual(
            import_oracle.canonicalize_value("   ", pg_type="varchar"),
            import_oracle.canonicalize_value(None, pg_type="varchar"),
        )

        # Exact integer/numeric columns must NOT collapse tiny differences.
        for exact_type in ("int4", "int8", "numeric", None):
            self.assertNotEqual(
                import_oracle.canonicalize_value(Decimal("1.00000000000000005"), pg_type=exact_type),
                import_oracle.canonicalize_value(Decimal("1"), pg_type=exact_type),
            )

    def test_multiset_digest_passes_col_types(self):
        col_types = ["int8", "float8", "bpchar"]
        oracle_rows = [
            (1, Decimal("4.03990000000000026858"), "Y   "),
            (2, Decimal("-0.0"), "   "),
        ]
        pg_rows = [
            (2, 0.0, " "),
            (1, 4.0399, "Y"),
        ]
        self.assertEqual(
            import_oracle.multiset_digest(oracle_rows, col_types=col_types),
            import_oracle.multiset_digest(pg_rows, col_types=col_types),
        )

    def test_depleted_timestamp_guard(self):
        clean = FakeCursor((0,))
        import_oracle.check_depleted_timestamps(clean)
        self.assertIn("DEPLETED_TIMESTAMP", clean.queries[0])
        self.assertIn("2147483648", clean.queries[0])
        self.assertIn("4294967295", clean.queries[0])

        dirty = FakeCursor((3,))
        with self.assertRaises(ValueError) as ctx:
            import_oracle.check_depleted_timestamps(dirty)
        self.assertIn("3 row(s)", str(ctx.exception))
        self.assertIn("273", str(ctx.exception))

    def test_load_audit_pg_sql_strips_psql_metacommands(self):
        block = import_oracle.load_audit_pg_sql()
        self.assertTrue(block.startswith("DO $swg_int32_audit$"))
        self.assertTrue(block.endswith("$swg_int32_audit$;"))
        self.assertNotIn("\\set", block)
        self.assertNotIn("\\if", block)
        self.assertIn("RESULT: CLEAN", block)

    @unittest.skipUnless(os.environ.get("PGDATABASE"), "set PGDATABASE for live PostgreSQL audit check")
    def test_audit_pg_block_passes_clean_and_rejects_overflow(self):
        block = import_oracle.load_audit_pg_sql()
        clean = subprocess.run(
            ["psql", "-X", "-w", "-v", "ON_ERROR_STOP=1", "-c", block],
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            universal_newlines=True,
        )
        self.assertEqual(clean.returncode, 0, clean.stdout + clean.stderr)
        self.assertIn("RESULT: CLEAN (combined,", clean.stdout + clean.stderr)

        bad_sql = (
            "INSERT INTO objects (object_id) VALUES (770099902);\n"
            "INSERT INTO creature_objects (object_id, rank) VALUES (770099902, 256);\n"
            + block
        )
        bad = subprocess.run(
            ["psql", "-X", "-w", "-v", "ON_ERROR_STOP=1", "-1", "-c", bad_sql],
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            universal_newlines=True,
        )
        self.assertNotEqual(bad.returncode, 0)
        self.assertIn("Integer audit failed", bad.stdout + bad.stderr)


def _make_fake_oracle_connection(table_columns, table_rows, sequences, bad_depleted_count=0):
    class _FakeOracleCursor:
        def __init__(self):
            self._rows = []

        def __enter__(self):
            return self

        def __exit__(self, exc_type, exc, tb):
            return False

        def execute(self, query):
            q = " ".join(query.strip().split())
            ql = q.lower()
            if ql == "set transaction read only":
                self._rows = []
            elif ql == "select version_number from version_number":
                self._rows = [(272,)]
            elif ql == "select scheme from station_id_scheme where id = 1":
                self._rows = [("gcc64",)]
            elif ql.startswith("select count(*) from ") and "depleted_timestamp" in ql:
                self._rows = [(bad_depleted_count,)]
            elif "from user_tab_columns" in ql:
                self._rows = [
                    (t.upper(), c.upper())
                    for t, cols in table_columns.items()
                    for c in cols
                ]
            elif ql == "select sequence_name, last_number from user_sequences":
                self._rows = [(name.upper(), val) for name, val in sequences.items()]
            else:
                m = re.match(r'^SELECT (.+) FROM "([^"]+)"$', q)
                if not m:
                    raise AssertionError(f"Unexpected Oracle query: {q}")
                proj_cols = [c.strip().strip('"').lower() for c in m.group(1).split(",")]
                table = m.group(2).lower()
                all_cols = table_columns[table]
                col_idx = {c.lower(): i for i, c in enumerate(all_cols)}
                self._rows = [
                    tuple(row[col_idx[c]] for c in proj_cols)
                    for row in table_rows.get(table, [])
                ]

        def fetchone(self):
            return self._rows.pop(0) if self._rows else None

        def fetchall(self):
            out = list(self._rows)
            self._rows = []
            return out

        def __iter__(self):
            return iter(self._rows)

    class _FakeOracleConnection:
        def cursor(self):
            return _FakeOracleCursor()

    return _FakeOracleConnection()


@unittest.skipUnless(
    psycopg is not None and os.environ.get("PGDATABASE"),
    "requires psycopg and PGDATABASE for live migrate() integration test",
)
class ImportOracleLiveMigrateTest(unittest.TestCase):
    def _introspect_schema_tables(self):
        schema_sql = (import_oracle.ROOT / "schema.sql").read_text()
        with psycopg.connect(autocommit=False) as conn:
            try:
                with conn.cursor() as cur:
                    cur.execute("DROP SCHEMA public CASCADE; CREATE SCHEMA public;")
                    cur.execute(schema_sql)
                    cur.execute("""
                        select c.relname, a.attname
                        from pg_class c join pg_attribute a on c.oid = a.attrelid
                        where c.relnamespace = 'public'::regnamespace and c.relkind = 'r'
                          and a.attnum > 0 and not a.attisdropped
                        order by c.relname, a.attnum
                    """)
                    table_columns = {}
                    for table, col in cur:
                        table_columns.setdefault(table, []).append(col)
                    return table_columns
            finally:
                conn.rollback()

    def _build_fixture_rows(self, table_columns):
        def row_for(table, overrides):
            cols = table_columns[table]
            unknown = set(overrides) - set(cols)
            if unknown:
                raise AssertionError(f"Unknown columns for {table}: {sorted(unknown)}")
            return tuple(overrides.get(c) for c in cols)

        now = datetime.datetime(2026, 9, 28, 14, 35, 20)
        return {
            "version_number": [
                row_for("version_number", {"version_number": 272, "min_version_number": 272})
            ],
            "station_id_scheme": [
                row_for("station_id_scheme", {"id": 1, "scheme": "gcc64", "basis": "evidence", "recorded_at": now})
            ],
            "clock": [
                row_for("clock", {"last_save_time": 1000, "last_save_timestamp": now})
            ],
            "free_object_ids": [
                row_for("free_object_ids", {"start_id": 1000000, "end_id": None})
            ],
            "cluster_list": [
                row_for("cluster_list", {"id": 1, "name": "TestCluster", "address": "127.0.0.1", "group_id": 1, "secret": " "})
            ],
            "market_auctions": [
                row_for("market_auctions", {
                    "item_id": 500003, "item_name": "Droid\tBattery\0      5",
                    "user_description": "A\0B\U000f0000C\udcff",
                    "item_size": 1, "object_template_id": 100,
                })
            ],
            "objects": [
                row_for("objects", {
                    "object_id": 500001,
                    "x": Decimal("4.03990000000000026858"),
                    "y": Decimal("-0.0"),
                    "z": Decimal("123.4567890123456789"),
                    "object_template_id": 100,
                    "deleted": 0,
                    "player_controlled": "Y",
                    "object_name": "Étoile",
                    "node_x": 0,
                    "node_y": 0,
                    "node_z": 0,
                    "load_with": 500001,
                    "script_list": "",
                })
            ],
            "creature_objects": [
                row_for("creature_objects", {"object_id": 500001, "rank": 1})
            ],
            "players": [
                row_for("players", {
                    "character_object": 500001,
                    "station_id": -1890265955,
                    "uc_character_name": "ALICE",
                    "character_full_name": "Alice",
                    "create_time": now,
                    "last_login_time": now,
                })
            ],
            "waypoints": [
                row_for("waypoints", {
                    "object_id": 500001,
                    "waypoint_id": 500002,
                    "name": "Base",
                    "location_x": Decimal("10.25"),
                    "location_y": Decimal("0.0"),
                    "location_z": Decimal("-50.5"),
                    "appearance_name_crc": -1,
                })
            ],
            "resource_types": [
                row_for("resource_types", {
                    "resource_id": 10,
                    "resource_name": "iron_test",
                    "depleted_timestamp": -1,
                })
            ],
            "account_info": [
                row_for("account_info", {"station_id": -1890265955, "completed_tutorial": "Y"})
            ],
            "object_variable_names": [
                row_for("object_variable_names", {"id": 42, "name": "test.flag"})
            ],
            "object_variables": [
                row_for("object_variables", {
                    "object_id": 500001,
                    "name_id": 42,
                    "type": 2,
                    "value": "ok\0\0\t\U000f00ff",
                    "detached": 0,
                })
            ],
        }

    def _run_migrate_in_temp_db(self, table_columns, table_rows, sequences, bad_depleted_count=0, tamper_fn=None):
        temp_db = "swg_import_oracle_test"
        with psycopg.connect(autocommit=True) as admin:
            admin.execute(pg_sql.SQL("DROP DATABASE IF EXISTS {}").format(pg_sql.Identifier(temp_db)))
            admin.execute(pg_sql.SQL("CREATE DATABASE {}").format(pg_sql.Identifier(temp_db)))
        try:
            with psycopg.connect(dbname=temp_db, autocommit=False) as target_conn:
                oracle_conn = _make_fake_oracle_connection(
                    table_columns, table_rows, sequences, bad_depleted_count=bad_depleted_count
                )
                result = import_oracle.migrate(oracle_conn, target_conn, verify=True)
                if tamper_fn is not None:
                    tamper_fn(oracle_conn, target_conn)
                target_conn.rollback()
                return result
        finally:
            with psycopg.connect(autocommit=True) as admin:
                admin.execute(pg_sql.SQL("DROP DATABASE IF EXISTS {} WITH (FORCE)").format(pg_sql.Identifier(temp_db)))

    def test_migrate_verify_all_baseline_tables_and_negative_controls(self):
        table_columns = self._introspect_schema_tables()
        self.assertEqual(len(table_columns), 79)
        table_rows = self._build_fixture_rows(table_columns)
        sequences = {
            "gcw_leaderboard_period_seq": 5,
            "gcw_leaderboard_entry_seq": 7,
            "next_object_variable_name": 100,
            "seq_errorlog": 12,
            "seq_queries": 3,
        }

        # Happy path: full 79-table copy, sequence restore, audit_pg.sql, and multiset verify.
        with mock.patch("builtins.print") as log:
            count, rows = self._run_migrate_in_temp_db(table_columns, table_rows, sequences)
        log.assert_any_call("  market_auctions.item_name  packed rows=1  NUL bytes=1  "
                            "non-UTF-8 bytes=0  literal markers=0", flush=True)
        log.assert_any_call("  market_auctions.user_description  packed rows=1  NUL bytes=1  "
                            "non-UTF-8 bytes=1  literal markers=1", flush=True)
        self.assertNotIn("Droid", str(log.call_args_list))
        self.assertEqual(count, 79)
        self.assertEqual(rows, sum(len(v) for v in table_rows.values()))

        # Negative control 1: pre-273 resource_types.depleted_timestamp rejected before copy.
        with self.assertRaises(ValueError) as ctx:
            self._run_migrate_in_temp_db(table_columns, table_rows, sequences, bad_depleted_count=1)
        self.assertIn("273", str(ctx.exception))

        # Negative control 2: creature_objects.rank = 256 rejected by audit_pg.sql in validate().
        bad_rows = {k: list(v) for k, v in table_rows.items()}
        rank_idx = table_columns["creature_objects"].index("rank")
        bad_creature = list(bad_rows["creature_objects"][0])
        bad_creature[rank_idx] = 256
        bad_rows["creature_objects"] = [tuple(bad_creature)]
        with self.assertRaises(psycopg.Error) as ctx:
            self._run_migrate_in_temp_db(table_columns, bad_rows, sequences)
        self.assertIn("Integer audit failed", str(ctx.exception))

        # Character counts alone allow an unreadable 4002-byte description.
        for table, column, value, problem in (
            ("market_auctions", "user_description", "星" * 1334, "requires 4002 UTF-8 bytes"),
            ("objects", "x", float("inf"), "is not finite"),
        ):
            bad_rows = {k: list(v) for k, v in table_rows.items()}
            bad = list(bad_rows[table][0])
            bad[table_columns[table].index(column)] = value
            bad_rows[table] = [tuple(bad)]
            with self.assertRaisesRegex(ValueError, f"{table}.{column} row 1 {problem}"):
                self._run_migrate_in_temp_db(table_columns, bad_rows, sequences)

        # The two character timestamps are narrowed before and after a
        # seven-hour adjustment. Other table timestamps are not on this path.
        for column, seconds in (("create_time", -2147483649), ("last_login_time", 2147483648 - 7 * 3600)):
            bad_rows = {k: list(v) for k, v in table_rows.items()}
            bad = list(bad_rows["players"][0])
            bad[table_columns["players"].index(column)] = datetime.datetime(1970, 1, 1) + datetime.timedelta(seconds=seconds)
            bad_rows["players"] = [tuple(bad)]
            with self.assertRaisesRegex(ValueError, f"players.{column} is outside"):
                self._run_migrate_in_temp_db(table_columns, bad_rows, sequences)

        # Tampered PG row caught by verify_table_values().
        def tamper_and_verify(oracle_conn, target_conn):
            with oracle_conn.cursor() as src, target_conn.cursor() as dst:
                col_types, _ = import_oracle.column_metadata(dst)
                dst.execute("SELECT item_name FROM market_auctions WHERE item_id = 500003")
                self.assertEqual(dst.fetchone(), ("Droid\tBattery\U000f0000      5",))
                dst.execute("SELECT user_description FROM market_auctions WHERE item_id = 500003")
                self.assertEqual(import_oracle.decode_text(dst.fetchone()[0]), "A\0B\U000f0000C\udcff")
                # The old lossy NUL-to-tab transform must now fail verification.
                dst.execute("UPDATE market_auctions SET item_name = %s WHERE item_id = 500003",
                            ("Droid\tBattery\t      5",))
                with self.assertRaisesRegex(ValueError, "Value verification mismatch in market_auctions"):
                    import_oracle.verify_table_values(
                        src, dst, "market_auctions", table_columns["market_auctions"],
                        col_types=col_types["market_auctions"]
                    )

                dst.execute("UPDATE objects SET x = 999.0 WHERE object_id = 500001")
                with self.assertRaises(ValueError) as verify_ctx:
                    import_oracle.verify_table_values(
                        src, dst, "objects", table_columns["objects"], col_types=col_types["objects"]
                    )
                self.assertIn("Value verification mismatch in objects", str(verify_ctx.exception))

        self._run_migrate_in_temp_db(
            table_columns, table_rows, sequences, tamper_fn=tamper_and_verify
        )


if __name__ == "__main__":
    unittest.main()
