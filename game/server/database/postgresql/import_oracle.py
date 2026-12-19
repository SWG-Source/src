#!/usr/bin/env python3
"""Copy one offline, combined SWG 272 Oracle schema into a new PostgreSQL database.

Requires the optional import-requirements.txt. Run without --commit to rehearse.
The source transaction is read-only. Neither mode replaces any existing tables.
"""
import argparse
from collections import defaultdict
import os
from pathlib import Path
import sys

import oracledb
import psycopg
from psycopg import sql

ROOT = Path(__file__).resolve().parent
SEQUENCES = {
    "gcw_leaderboard_period_seq": ("gcw_leaderboard", "period"),
    "gcw_leaderboard_entry_seq": ("gcw_leaderboard_entries", "entry"),
    "next_object_variable_name": ("object_variable_names", "id"),
    "seq_errorlog": ("errorlog", "error_id"),
    "seq_queries": ("automated_queries", "id"),
}


def required(name):
    value = os.environ.get(name)
    if not value:
        raise ValueError(f"Set {name} before importing")
    return value


def tables(source, target):
    """Derive the copy list from the new baseline and check it against Oracle."""
    expected = defaultdict(list)
    target.execute("""
        select c.relname, a.attname
        from pg_class c join pg_attribute a on c.oid = a.attrelid
        where c.relnamespace = 'public'::regnamespace and c.relkind = 'r'
          and a.attnum > 0 and not a.attisdropped
        order by c.relname, a.attnum
    """)
    for table, column in target:
        expected[table].append(column)
    actual = defaultdict(set)
    source.execute("""
        select c.table_name, c.column_name
        from user_tab_columns c join user_tables t on c.table_name = t.table_name
    """)
    for table, column in source:
        actual[table].add(column)
    for table, columns in expected.items():
        if table.upper() not in actual:
            raise ValueError(f"Oracle table {table} is missing. Expected a combined v272 schema")
        difference = {c.upper() for c in columns} ^ actual[table.upper()]
        if difference:
            raise ValueError(f"Column mismatch in {table}: {sorted(difference)}")

    extra = set(actual) - {t.upper() for t in expected} - {"OBJECT_LIST", "TEMP_FREE_OBJECT_IDS"}
    if extra:
        print("Additional Oracle tables outside the SWG baseline will be skipped:", sorted(extra))

    # The auction tables and error log have foreign keys. Load parents first.
    parents = defaultdict(set)
    target.execute("""
        select child.relname, parent.relname from pg_constraint fk
        join pg_class child on child.oid = fk.conrelid
        join pg_class parent on parent.oid = fk.confrelid
        where fk.contype = 'f' and child.relnamespace = 'public'::regnamespace
    """)
    for child, parent in target:
        parents[child].add(parent)
    while expected:
        ready = [t for t in expected if not parents[t].intersection(expected)]
        if not ready:
            raise ValueError(f"Unexpected foreign key cycle in {sorted(expected)}")
        for table in ready:
            yield table, expected.pop(table)


def copy_table(source, target, table, columns):
    # All names come from schema.sql in the empty destination, never from
    # Oracle or the environment. Preserve decimal precision and NULL values.
    projection = ", ".join(f'"{c.upper()}"' for c in columns)
    source.execute(f'SELECT {projection} FROM "{table.upper()}"')
    name = sql.Identifier("public", table)
    fields = sql.SQL(", ").join(map(sql.Identifier, columns))
    count = 0
    with target.copy(sql.SQL("COPY {} ({}) FROM STDIN").format(name, fields)) as stream:
        for row in source:
            stream.write_row(row)
            count += 1
    target.execute(sql.SQL("SELECT count(*) FROM {}").format(name))
    if target.fetchone()[0] != count:
        raise ValueError(f"Row count mismatch in {table}")
    print(f"{table}: {count}", flush=True)
    return count


def restore_sequences(source, target):
    # LAST_NUMBER can be ahead of committed rows due to Oracle's sequence
    # caches. Preserve that high water mark, including gaps from deletions.
    source.execute("select sequence_name, last_number from user_sequences")
    numbers = dict(source)
    for name, (table, column) in SEQUENCES.items():
        if name.upper() not in numbers:
            raise ValueError(f"Missing Oracle sequence {name}")
        target.execute(sql.SQL("SELECT coalesce(max({}), 0) FROM {}").format(
            sql.Identifier(column), sql.Identifier("public", table)))
        value = max(1, target.fetchone()[0] + 1, int(numbers[name.upper()]))
        target.execute("select setval(%s::regclass, %s, false)", (name, value))


def validate(target):
    target.execute((ROOT / "check.sql").read_text())
    # A gap in a reserved range is legitimate. An allocated object or message
    # inside a free range would allow the server to issue the same ID twice.
    for table, column in [("objects", "object_id"), ("messages", "message_id")]:
        target.execute(sql.SQL("""
            select 1 from free_object_ids f join {} t
              on t.{} between f.start_id and coalesce(f.end_id, 9223372036854775807)
            limit 1
        """).format(sql.Identifier(table), sql.Identifier(column)))
        if target.fetchone():
            raise ValueError(f"Free ID range overlaps {table}.{column}")


def migrate(oracle, postgres):
    with oracle.cursor() as source, postgres.cursor() as target:
        source.execute("set transaction read only")
        source.execute("select version_number from version_number")
        if source.fetchall() != [(272,)]:
            raise ValueError("Upgrade the source to v272 before importing")
        source.execute("select scheme from station_id_scheme where id = 1")
        if source.fetchone() not in (("gcc32",), ("gcc64",)):
            raise ValueError("Resolve the station ID scheme on Oracle before importing")

        target.execute((ROOT / "guard.sql").read_text())
        target.execute("select to_regclass('public.version_number')")
        if target.fetchone()[0] is not None:
            raise ValueError("Target already contains a schema. Import into an empty database")
        target.execute((ROOT / "schema.sql").read_text())
        count = rows = 0
        for table, columns in tables(source, target):
            rows += copy_table(source, target, table, columns)
            count += 1
        restore_sequences(source, target)
        validate(target)
        return count, rows


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--commit", action="store_true", help="commit the validated copy")
    args = parser.parse_args()
    database = required("PGDATABASE")
    oracledb.defaults.fetch_decimals = True
    with oracledb.connect(user=required("SWG_ORACLE_USER"), password=required("SWG_ORACLE_PASSWORD"),
                          dsn=required("SWG_ORACLE_DSN")) as oracle, psycopg.connect() as postgres:
        if postgres.info.dbname != database:
            raise ValueError("PGDATABASE must be the name of the dedicated target database")
        tables_copied, rows = migrate(oracle, postgres)
        if args.commit:
            postgres.commit()
            print(f"Committed {rows} rows in {tables_copied} tables. Run manage.sh install or boot the server.")
        else:
            postgres.rollback()
            print(f"Dry run validated {rows} rows in {tables_copied} tables. No changes committed.")


if __name__ == "__main__":
    try:
        main()
    except (ValueError, oracledb.Error, psycopg.Error) as error:
        # Avoid printing COPY's error context, which may include player data.
        print("Import failed:", str(error).splitlines()[0], file=sys.stderr)
        sys.exit(1)
