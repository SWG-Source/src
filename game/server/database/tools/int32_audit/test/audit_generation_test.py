#!/usr/bin/env python3
"""Generator tests and optional Oracle/PostgreSQL fixtures; never connects to a database.

Run normally for local checks. --oracle-fixtures DIRECTORY or --pg-fixtures
DIRECTORY additionally writes scripts for a disposable EMPTY schema. Run each
case in a separate SQLPlus / psql session; the audits intentionally exit on
failure. These fixtures exercise the SQL audits, not the game's complete DDL or
the database drivers.
"""
import argparse
from pathlib import Path
import re
import shutil
import subprocess
import tempfile
import unittest

HERE = Path(__file__).resolve().parent.parent
ROOT = HERE.parents[4]
ENTRY = re.compile(r"^\s*'(game|login|sp-character)\.([A-Z0-9_]+)\.([A-Z0-9_]+)\.([^']+)'[,]?$", re.M)
PG_ENTRY = re.compile(r"^\s*'(game|login|sp-character)\.([a-z0-9_]+)\.([a-z0-9_]+)\.([^']+)'[,]?$", re.M)
PG_TEMP_TABLES = {'OBJECT_LIST', 'TEMP_FREE_OBJECT_IDS'}
PG_KIND_OVERRIDES = {('login', 'account_extract', 'user_id'): 'r:-2147483648:4294967295'}


def generate(root=ROOT, postgresql=False):
    cmd = ['perl', str(root / 'game/server/database/tools/int32_audit/make_audit.pl')]
    if postgresql:
        cmd.append('--postgresql')
    return subprocess.run(cmd, check=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE, universal_newlines=True).stdout


def parse_pg_schema_columns(schema_path):
    tables = {}
    current = None
    for line in schema_path.read_text().splitlines():
        match = re.match(r"^\s*create\s+table\s+(\w+)\s*\(", line, re.I)
        if match:
            current = match.group(1).lower()
            tables[current] = set()
            continue
        if current is None:
            continue
        if re.match(r"^\s*\);", line):
            current = None
            continue
        if re.match(r"^\s*(constraint|primary\s+key|foreign\s+key|unique|--|$)", line, re.I):
            continue
        col_match = re.match(r"^\s*(\w+)\s+", line)
        if col_match:
            tables[current].add(col_match.group(1).lower())
    return tables


def fixture_root(dest):
    # Minimal real inputs, plus each annotated handwritten loader. This keeps
    # mutation tests isolated from both the checkout and generated artifacts.
    for directory in ('schema', 'login_schema', 'sp_character_schema'):
        shutil.copytree(HERE.parent.parent / directory, dest / 'game/server/database' / directory)
    codegen = Path('engine/server/library/codegen')
    for name in ('package_data.txt', 'make_packages.pl'):
        target = dest / codegen / name
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(ROOT / codegen / name, target)
    target = dest / HERE.relative_to(ROOT) / 'make_audit.pl'
    target.parent.mkdir(parents=True, exist_ok=True)
    shutil.copy2(HERE / 'make_audit.pl', target)
    for tree in ('engine', 'game'):
        for source in (ROOT / tree).rglob('*.cpp'):
            if '/3rd/' in str(source) or '/generated/' in str(source):
                continue
            text = source.read_text(errors='replace')
            if re.search(r'checkedNarrow\s*\([^;]*?,[^;]*?,\s*"[a-z_0-9]+\.[a-z_0-9]+"', text):
                target = dest / source.relative_to(ROOT)
                target.parent.mkdir(parents=True, exist_ok=True)
                shutil.copy2(source, target)


class AuditGeneration(unittest.TestCase):
    def test_checked_in_output(self):
        self.assertEqual(generate(), (HERE / 'audit.sql').read_text())

    def test_checked_in_postgresql_output_and_schema_coverage(self):
        pg_sql = generate(postgresql=True)
        self.assertEqual(pg_sql, (HERE / 'audit_pg.sql').read_text())
        self.assertEqual(pg_sql, (ROOT / 'game/server/database/postgresql/audit_pg.sql').read_text())
        oracle_entries = {
            (
                schema,
                table.lower(),
                column.lower(),
                PG_KIND_OVERRIDES.get((schema, table.lower(), column.lower()), kind),
            )
            for schema, table, column, kind in ENTRY.findall(generate())
            if table not in PG_TEMP_TABLES
        }
        pg_entries = set(PG_ENTRY.findall(pg_sql))
        self.assertEqual(pg_entries, oracle_entries)
        pg_tables = parse_pg_schema_columns(ROOT / 'game/server/database/postgresql/schema.sql')
        missing = sorted(
            (schema, table, column)
            for schema, table, column, _ in pg_entries
            if column not in pg_tables.get(table, set())
        )
        self.assertEqual(missing, [])

    def test_schema_partition_and_known_contracts(self):
        entries = set(ENTRY.findall(generate()))
        self.assertIn(('game', 'CREATURE_OBJECTS', 'RANK', 'uint8'), entries)
        self.assertIn(('game', 'WAYPOINTS', 'COLOR', 'r:0:255'), entries)
        self.assertIn(('login', 'CLUSTER_LIST', 'PORT', 'r:0:65535'), entries)
        self.assertIn(('sp-character', 'CHARACTER_PROFILE', 'STATION_ID', 'uint32'), entries)
        self.assertFalse(any(schema == 'login' and table == 'CREATURE_OBJECTS' for schema, table, _, _ in entries))
        self.assertFalse(any(table == 'CHARACTER_PROFILE' and column == 'CASH_BALANCE' for _, table, column, _ in entries))
        self.assertEqual({e[0] for e in entries}, {'game', 'login', 'sp-character'})

    def test_schema_change_updates_contract_and_annotation_drift_fails(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            fixture_root(root)
            added = root / 'game/server/database/login_schema/audit_fixture.tab'
            added.write_text('create table audit_fixture -- NO_IMPORT\n(\n counter number,\n name varchar2(40),\n object_id number -- BIND_AS(DB::BindableNetworkId)\n);\n')
            entries = set(ENTRY.findall(generate(root)))
            self.assertIn(('login', 'AUDIT_FIXTURE', 'COUNTER', 'int32'), entries)
            self.assertFalse(any(e[1] == 'AUDIT_FIXTURE' and e[2] != 'COUNTER' for e in entries))
            added.write_text(added.read_text().replace('counter number,', 'counter number, -- LOAD_RANGE(0,7)'))
            with self.assertRaises(subprocess.CalledProcessError) as result:
                generate(root)
            self.assertIn('has a LOAD_RANGE but no DB::checkedNarrow', result.exception.stderr)


def oracle_fixtures(destination):
    destination.mkdir(parents=True, exist_ok=False)
    shutil.copy2(HERE / 'audit.sql', destination / 'audit.sql')
    entries = ENTRY.findall(generate())
    for schema in ('game', 'login', 'sp-character'):
        columns = {}
        for kind, table, column, _ in entries:
            if kind == schema:
                columns.setdefault(table, set()).add(column)
        setup = 'whenever sqlerror exit failure rollback\n'
        setup += '-- DESTRUCTIVE TEST FIXTURE: use a dedicated EMPTY disposable schema.\n'
        for table, names in sorted(columns.items()):
            setup += 'create table "{}" ({});\n'.format(table, ', '.join('"{}" number'.format(c) for c in sorted(names)))
        (destination / ('setup-' + schema + '.sql')).write_text(setup + 'exit success\n')
    cases = {
        'empty-game': '@audit.sql game\n',
        'empty-login': '@audit.sql login\n',
        'invalid-kind': '@audit.sql wrong\n',
        'clean-game': '@audit.sql game\n',
        'clean-login': '@audit.sql login\n',
        'clean-sp-character': '@audit.sql sp-character\n',
        'wrong-schema': '@audit.sql login\n',
        'missing-column': 'alter table creature_objects drop column rank;\n@audit.sql game\n',
        'out-of-range': 'insert into creature_objects (rank) values (256);\n@audit.sql game\n',
        'fraction': 'insert into creature_objects (rank) values (0.5);\n@audit.sql game\n',
        'null-info': 'insert into creature_objects (rank, posture) values (null, null);\n@audit.sql game\n',
    }
    for name, sql in cases.items():
        (destination / (name + '.sql')).write_text('whenever sqlerror exit failure rollback\n' + sql + 'rollback;\nexit success\n')
    (destination / 'CASES.txt').write_text('''Run from this directory, using SQLPlus sessions connected to disposable schema owners.
Fresh empty schema: empty-game, empty-login, invalid-kind => nonzero, no CLEAN.
After setup-game: clean-game, null-info => zero and CLEAN (null-info also INFO).
After setup-login: clean-login => zero and CLEAN; no game columns required.
After setup-sp-character: clean-sp-character => zero and CLEAN.
After setup-game: wrong-schema => nonzero, missing login columns, no CLEAN.
After setup-game: out-of-range, fraction => nonzero and PROBLEM; audit rolls back.
After setup-game LAST: missing-column => nonzero and missing required column.
missing-column commits DDL; destroy/recreate the disposable schema afterwards.
SQLPlus invocation: sqlplus -L -S /nolog; connect securely, then @CASE.sql.
These tests prove audit control flow, not fidelity of production schema/data.
''')


def pg_fixtures(destination):
    destination.mkdir(parents=True, exist_ok=False)
    shutil.copy2(HERE / 'audit_pg.sql', destination / 'audit_pg.sql')
    entries = PG_ENTRY.findall(generate(postgresql=True))
    for schema in ('game', 'login', 'sp-character'):
        columns = {}
        for kind, table, column, _ in entries:
            if kind == schema:
                columns.setdefault(table, set()).add(column)
        setup = '\\set ON_ERROR_STOP on\n'
        setup += '-- DESTRUCTIVE TEST FIXTURE: use a dedicated EMPTY disposable schema.\n'
        for table, names in sorted(columns.items()):
            setup += 'create table "{}" ({});\n'.format(table, ', '.join('"{}" numeric'.format(c) for c in sorted(names)))
        (destination / ('setup-' + schema + '.sql')).write_text(setup)
    cases = {
        'empty-combined': '\\i audit_pg.sql\n',
        'empty-game': '\\set schema_kind game\n\\i audit_pg.sql\n',
        'invalid-kind': '\\set schema_kind wrong\n\\i audit_pg.sql\n',
        'clean-combined': '\\i audit_pg.sql\n',
        'clean-game': '\\set schema_kind game\n\\i audit_pg.sql\n',
        'clean-login': '\\set schema_kind login\n\\i audit_pg.sql\n',
        'clean-sp-character': '\\set schema_kind sp-character\n\\i audit_pg.sql\n',
        'wrong-schema': '\\set schema_kind login\n\\i audit_pg.sql\n',
        'out-of-range': 'begin;\ninsert into creature_objects (rank) values (256);\n\\set schema_kind game\n\\i audit_pg.sql\nrollback;\n',
        'fraction': 'begin;\ninsert into creature_objects (rank) values (0.5);\n\\set schema_kind game\n\\i audit_pg.sql\nrollback;\n',
        'null-info': 'begin;\ninsert into creature_objects (rank, posture) values (null, null);\n\\set schema_kind game\n\\i audit_pg.sql\nrollback;\n',
        'missing-column': 'alter table creature_objects drop column rank;\n\\set schema_kind game\n\\i audit_pg.sql\n',
    }
    for name, sql in cases.items():
        (destination / (name + '.sql')).write_text('\\set ON_ERROR_STOP on\n' + sql)
    (destination / 'CASES.txt').write_text('''Run from this directory, using psql sessions connected to disposable databases.
Fresh empty database: empty-combined, empty-game, invalid-kind => nonzero, no CLEAN.
After setup-game: clean-game, null-info => zero and CLEAN (null-info also INFO).
After setup-login: clean-login => zero and CLEAN; no game columns required.
After setup-sp-character: clean-sp-character => zero and CLEAN.
After setup-game+login+sp-character: clean-combined => zero and CLEAN.
After setup-game: wrong-schema => nonzero, missing login columns, no CLEAN.
After setup-game: out-of-range, fraction => nonzero and PROBLEM.
After setup-game LAST: missing-column => nonzero and missing required column.
missing-column commits DDL; drop/recreate the disposable database afterwards.
psql invocation: psql -X -v ON_ERROR_STOP=1 -f CASE.sql.
These tests prove audit control flow, not fidelity of production schema/data.
''')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--oracle-fixtures', type=Path)
    parser.add_argument('--pg-fixtures', type=Path)
    args = parser.parse_args()
    result = unittest.TextTestRunner(verbosity=2).run(unittest.defaultTestLoader.loadTestsFromTestCase(AuditGeneration))
    if not result.wasSuccessful():
        raise SystemExit(1)
    if args.oracle_fixtures:
        oracle_fixtures(args.oracle_fixtures)
        print('Oracle fixtures written to', args.oracle_fixtures)
    if args.pg_fixtures:
        pg_fixtures(args.pg_fixtures)
        print('PostgreSQL fixtures written to', args.pg_fixtures)
