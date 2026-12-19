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
import subprocess
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
import import_oracle


class FakeCursor:
    def __init__(self, row):
        self.row = row
        self.queries = []

    def execute(self, query):
        self.queries.append(query)

    def fetchone(self):
        return self.row


class ImportOracleHelpersTest(unittest.TestCase):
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
            capture_output=True,
            text=True,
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
            capture_output=True,
            text=True,
        )
        self.assertNotEqual(bad.returncode, 0)
        self.assertIn("Integer audit failed", bad.stdout + bad.stderr)


if __name__ == "__main__":
    unittest.main()
