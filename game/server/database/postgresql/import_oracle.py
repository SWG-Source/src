#!/usr/bin/env python3
"""Copy one offline, combined SWG 272 Oracle schema into a new PostgreSQL database.

Requires the optional import-requirements.txt. Run without --commit to rehearse.
The source transaction is read-only. Neither mode replaces any existing tables.
"""
import argparse
from collections import Counter, defaultdict
import datetime
from decimal import Decimal
import hashlib
import math
import os
import subprocess
from pathlib import Path
import re
import struct
import sys

try:
    import oracledb
except ImportError:
    oracledb = None

try:
    import psycopg
    from psycopg import sql
except ImportError:
    psycopg = None
    sql = None

ROOT = Path(__file__).resolve().parent
LOCAL_AUDIT_PG_SQL = ROOT / "audit_pg.sql"
FALLBACK_AUDIT_PG_SQL = ROOT.parent / "tools" / "int32_audit" / "audit_pg.sql"
AUDIT_PG_SQL = LOCAL_AUDIT_PG_SQL if LOCAL_AUDIT_PG_SQL.is_file() else FALLBACK_AUDIT_PG_SQL
MULTISET_MODULUS = 1 << 256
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


def _normalize_decimal_text(value):
    if value.is_nan():
        return "NaN"
    if not value.is_finite():
        return str(value)
    text = format(value, "f")
    if "." in text:
        text = text.rstrip("0").rstrip(".")
    if text in ("", "-0"):
        return "0"
    return text


def canonicalize_value(value, pg_type=None):
    """Canonical byte representation for Oracle-vs-PostgreSQL multiset checks."""
    if value is None:
        return b"N"
    if pg_type == "float8":
        f = float(value)
        if math.isnan(f):
            return b"FNaN"
        if f == 0.0:
            f = 0.0
        return b"F" + struct.pack("!d", f)
    if pg_type == "float4":
        f = float(value)
        if math.isnan(f):
            return b"fNaN"
        if f == 0.0:
            f = 0.0
        return b"f" + struct.pack("!f", f)
    if pg_type == "bpchar" and isinstance(value, str) and value:
        # Both drivers return " " for a blank CHAR(1) flag, distinct from
        # SQL NULL. Ignore padding only, never erase the last blank.
        value = value.rstrip(" ") or " "
    if isinstance(value, str):
        if value == "":
            # Oracle stores empty strings as NULL.
            return b"N"
        encoded = value.encode("utf-8", "surrogateescape")
        return b"S" + str(len(encoded)).encode("ascii") + b":" + encoded
    if isinstance(value, bool):
        return b"B1" if value else b"B0"
    if isinstance(value, int):
        return b"D" + str(value).encode("ascii")
    if isinstance(value, Decimal):
        return b"D" + _normalize_decimal_text(value).encode("ascii")
    if isinstance(value, float):
        if math.isnan(value):
            return b"DNaN"
        if not math.isfinite(value):
            return b"D" + str(value).encode("ascii")
        return b"D" + _normalize_decimal_text(Decimal(str(value))).encode("ascii")
    if isinstance(value, datetime.datetime):
        stamp = value.strftime("%Y-%m-%d %H:%M:%S")
        if value.microsecond:
            stamp += "." + f"{value.microsecond:06d}".rstrip("0")
        return b"T" + stamp.encode("ascii")
    if isinstance(value, datetime.date):
        return b"T" + value.strftime("%Y-%m-%d").encode("ascii")
    if isinstance(value, (bytes, bytearray, memoryview)):
        raw = bytes(value)
        return b"X" + str(len(raw)).encode("ascii") + b":" + raw
    encoded = str(value).encode("utf-8")
    return b"U" + str(len(encoded)).encode("ascii") + b":" + encoded


def row_digest_int(row, col_types=None):
    hasher = hashlib.sha256()
    hasher.update(str(len(row)).encode("ascii") + b"|")
    for idx, value in enumerate(row):
        pg_type = col_types[idx] if col_types is not None else None
        token = canonicalize_value(value, pg_type=pg_type)
        hasher.update(str(len(token)).encode("ascii") + b":" + token + b";")
    return int.from_bytes(hasher.digest(), "big")


def multiset_digest(rows, col_types=None):
    """Order-independent, multiplicity-sensitive (count, sha256-sum-mod-2^256)."""
    count = 0
    total = 0
    for row in rows:
        total = (total + row_digest_int(row, col_types=col_types)) % MULTISET_MODULUS
        count += 1
    return count, f"{total:064x}"


def load_audit_pg_sql():
    """Load the PL/pgSQL DO block from audit_pg.sql without psql metacommands."""
    audit_path = LOCAL_AUDIT_PG_SQL if LOCAL_AUDIT_PG_SQL.is_file() else FALLBACK_AUDIT_PG_SQL
    text = audit_path.read_text()
    match = re.search(r"(DO\s+\$swg_int32_audit\$.*?\$swg_int32_audit\$;)", text, re.S)
    if not match:
        raise ValueError(f"Could not locate audit DO block in {audit_path}")
    return match.group(1)


def check_depleted_timestamps(source):
    """Reject pre-update-273 resource_types.depleted_timestamp values."""
    source.execute(
        'SELECT count(*) FROM "RESOURCE_TYPES" '
        'WHERE "DEPLETED_TIMESTAMP" BETWEEN 2147483648 AND 4294967295'
    )
    row = source.fetchone()
    bad_count = int(row[0]) if row else 0
    if bad_count > 0:
        raise ValueError(
            f"resource_types.depleted_timestamp has {bad_count} row(s) in "
            "2147483648..4294967295 (pre-Sep-2023 64-bit Oracle encoding of "
            "0xFFFFFFFF instead of -1; see update 273 / SWG-Source/src#53). "
            "Normalize those rows on Oracle before importing."
        )


def column_metadata(target):
    """Fetch each table's types and SWG byte limits in the COPY column order."""
    types_by_table = defaultdict(list)
    limits = defaultdict(dict)
    target.execute("""
        select c.relname, t.typname, a.atttypmod
        from pg_class c
        join pg_attribute a on c.oid = a.attrelid
        join pg_type t on t.oid = a.atttypid
        where c.relnamespace = 'public'::regnamespace and c.relkind = 'r'
          and a.attnum > 0 and not a.attisdropped
        order by c.relname, a.attnum
    """)
    for table, typname, typmod in target:
        if typname in ("varchar", "bpchar") and typmod >= 4:
            # bpchar/varchar typmods include the four-byte varlena header.
            limits[table][len(types_by_table[table])] = typmod - 4
        types_by_table[table].append(typname)
    return types_by_table, limits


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


# Shared wire format with src_postgresql/PgText.h. Each marker represents
# a byte. Escape literal markers as four bytes so the mapping is reversible
# even for data from a custom server. Tabs and normal Unicode stay literal.
_MARKER = 0xF0000
_ESCAPE_TEXT = {0: chr(_MARKER)}
for _cp in range(_MARKER, _MARKER + 256):
    _ESCAPE_TEXT[_cp] = "".join(chr(_MARKER + b) for b in chr(_cp).encode("utf-8"))
# A narrow OCI string can contain a byte sequence that is not UTF-8.
# surrogateescape represents each such octet as U+DC80..U+DCFF in Python.
_ESCAPE_TEXT.update({0xDC00 + b: chr(_MARKER + b) for b in range(128, 256)})
_SPECIAL = re.compile(r"[\x00\udc80-\udcff\U000f0000-\U000f00ff]")
_MARKER_BYTES = re.compile(rb"\xf3\xb0[\x80-\x83][\x80-\xbf]")


def encode_text(value):
    if isinstance(value, str) and _SPECIAL.search(value):
        return value.translate(_ESCAPE_TEXT)
    return value


def decode_text(value):
    if isinstance(value, str) and _SPECIAL.search(value):
        def octet(match):
            b = match.group()
            return bytes([((b[2] & 3) << 6) | (b[3] & 63)])
        return _MARKER_BYTES.sub(octet, value.encode("utf-8")).decode("utf-8", "surrogateescape")
    return value


def oracle_text_handler(cursor, metadata):
    """Keep bytes from legacy narrow bindings, including incomplete UTF-8."""
    if metadata.type_code in (oracledb.DB_TYPE_VARCHAR, oracledb.DB_TYPE_CHAR):
        return cursor.var(metadata.type_code, metadata.internal_size, arraysize=cursor.arraysize,
                          encoding_errors="surrogateescape")
    return None


def oracle_rows(source, table, columns):
    """Read original, unescaped values for independent logical verification."""
    projection = ", ".join(f'"{c.upper()}"' for c in columns)
    source.execute(f'SELECT {projection} FROM "{table.upper()}"')
    yield from source


def copy_table(source, target, table, columns, types, limits):
    # Oracle may transcode a single-byte database to UTF-8. PostgreSQL
    # varchar(n) counts characters, but SWG binds at most n bytes. Measure
    # before escaping and avoid logging player text in the error message.
    floats = [i for i, t in enumerate(types) if t in ("float4", "float8")]
    name = sql.Identifier("public", table)
    fields = sql.SQL(", ").join(map(sql.Identifier, columns))
    count = 0
    packed = defaultdict(Counter)
    with target.copy(sql.SQL("COPY {} ({}) FROM STDIN").format(name, fields)) as stream:
        for row in oracle_rows(source, table, columns):
            count += 1
            values = list(row)
            for i, limit in limits.items():
                value = values[i]
                if value is None:
                    continue
                length = len(value.encode("utf-8", "surrogateescape"))
                if length > limit:
                    raise ValueError(f"{table}.{columns[i]} row {count} requires {length} UTF-8 bytes "
                                     f"(SWG limit {limit})")
                values[i] = encode_text(value)
                # Report affected fields without logging any player data. Only
                # inspect exceptional values a second time, in the COPY pass.
                if values[i] != value:
                    stats = packed[i]
                    stats["rows"] += 1
                    for match in _SPECIAL.finditer(value):
                        cp = ord(match[0])
                        if cp == 0:
                            stats["nul"] += 1
                        elif cp >= _MARKER:
                            stats["literal"] += 1
                        else:
                            stats["raw"] += 1
            for i in floats:
                if values[i] is not None and not math.isfinite(values[i]):
                    raise ValueError(f"{table}.{columns[i]} row {count} is not finite")
            stream.write_row(values)
    target.execute(sql.SQL("SELECT count(*) FROM {}").format(name))
    if target.fetchone()[0] != count:
        raise ValueError(f"Row count mismatch in {table}")
    print(f"{table}: {count}", flush=True)
    for i, stats in sorted(packed.items()):
        print(f"  {table}.{columns[i]}  packed rows={stats['rows']}  NUL bytes={stats['nul']}  "
              f"non-UTF-8 bytes={stats['raw']}  literal markers={stats['literal']}", flush=True)
    return count


def restore_sequences(source, target):
    # LAST_NUMBER can be ahead of committed rows due to Oracle's sequence
    # caches. Preserve that high water mark, including gaps from deletions.
    source.execute("select sequence_name, last_number from user_sequences")
    numbers = dict(source)
    expected = {}
    for name, (table, column) in SEQUENCES.items():
        if name.upper() not in numbers:
            raise ValueError(f"Missing Oracle sequence {name}")
        target.execute(sql.SQL("SELECT coalesce(max({}), 0) FROM {}").format(
            sql.Identifier(column), sql.Identifier("public", table)))
        value = max(1, target.fetchone()[0] + 1, int(numbers[name.upper()]))
        target.execute("select setval(%s::regclass, %s, false)", (name, value))
        expected[name] = value
    return expected


def verify_sequences(target, expected_sequences):
    for name, expected_value in expected_sequences.items():
        target.execute(
            "select 1 from pg_sequences "
            "where schemaname = 'public' and sequencename = %s",
            (name,),
        )
        if target.fetchone() is None:
            raise ValueError(f"Missing PostgreSQL sequence {name}")
        target.execute(
            sql.SQL("SELECT last_value, is_called FROM {}").format(
                sql.Identifier("public", name)
            )
        )
        last_value, is_called = target.fetchone()
        next_value = int(last_value) + (1 if is_called else 0)
        if next_value < expected_value:
            raise ValueError(
                f"Sequence watermark mismatch in {name}: next={next_value}, expected>={expected_value}"
            )


def verify_table_values(source, target, table, columns, col_types=None):
    oracle_count, oracle_digest = multiset_digest(oracle_rows(source, table, columns), col_types=col_types)

    pg_name = sql.Identifier("public", table)
    pg_fields = sql.SQL(", ").join(map(sql.Identifier, columns))
    target.execute(sql.SQL("SELECT {} FROM {}").format(pg_fields, pg_name))
    decoded = (tuple(decode_text(v) for v in row) for row in target)
    pg_count, pg_digest = multiset_digest(decoded, col_types=col_types)

    if (oracle_count, oracle_digest) != (pg_count, pg_digest):
        raise ValueError(
            f"Value verification mismatch in {table}: "
            f"oracle=({oracle_count}, {oracle_digest[:12]}), "
            f"postgres=({pg_count}, {pg_digest[:12]})"
        )
    return pg_count


def _audit_notice_handler(diag):
    message = diag.message_primary or ""
    if message.startswith(("PROBLEM ", "INFO ", "int32 audit:", "RESULT:")):
        print(f"audit_pg: {message}", file=sys.stderr, flush=True)


def validate(target):
    target.execute((ROOT / "check.sql").read_text())
    conn = getattr(target, "connection", None)
    can_attach = conn is not None and hasattr(conn, "add_notice_handler") and hasattr(conn, "remove_notice_handler")
    if can_attach:
        conn.add_notice_handler(_audit_notice_handler)
    try:
        target.execute(load_audit_pg_sql())
    finally:
        if can_attach:
            conn.remove_notice_handler(_audit_notice_handler)
    # loader_get_character_name_list returns epoch seconds to BindableInt32.
    # CharacterNameLocator then adds seven hours before sending another int32.
    for column in ("create_time", "last_login_time"):
        target.execute(sql.SQL("""
            select 1 from players where floor(extract(epoch from {}))
                not between -2147483648 and 2147483647 - 7 * 3600 limit 1
        """).format(sql.Identifier(column)))
        if target.fetchone():
            raise ValueError(f"players.{column} is outside the 32-bit character time range")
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


def migrate(oracle, postgres, verify=False):
    with oracle.cursor() as source, postgres.cursor() as target:
        source.execute("set transaction read only")
        source.execute("select version_number from version_number")
        if source.fetchall() != [(272,)]:
            raise ValueError("Upgrade the source to v272 before importing")
        source.execute("select scheme from station_id_scheme where id = 1")
        if source.fetchone() not in (("gcc32",), ("gcc64",)):
            raise ValueError("Resolve the station ID scheme on Oracle before importing")
        check_depleted_timestamps(source)

        target.execute((ROOT / "guard.sql").read_text())
        target.execute("select to_regclass('public.version_number')")
        if target.fetchone()[0] is not None:
            raise ValueError("Target already contains a schema. Import into an empty database")
        target.execute((ROOT / "schema.sql").read_text())
        target.execute((ROOT / "text.sql").read_text())
        count = rows = 0
        copied = []
        col_types_map, limits = column_metadata(target)
        source.outputtypehandler = oracle_text_handler
        for table, columns in tables(source, target):
            rows += copy_table(source, target, table, columns, col_types_map[table], limits[table])
            copied.append((table, columns))
            count += 1
        expected_sequences = restore_sequences(source, target)
        validate(target)
        if verify:
            verified_rows = 0
            for table, columns in copied:
                verified_rows += verify_table_values(
                    source, target, table, columns, col_types=col_types_map[table]
                )
            verify_sequences(target, expected_sequences)
            print(f"Verified multiset checksums for {verified_rows} rows across {count} tables and {len(expected_sequences)} sequences.", flush=True)
        return count, rows


def verify_account_rule(oracle, executable):
    """Use the same witnesses as the update tool while the Oracle snapshot is still open."""
    with oracle.cursor() as source:
        source.execute("select scheme, basis from station_id_scheme where id = 1")
        scheme, basis = source.fetchone()
        source.execute("""
            select distinct p.station_id, v.value from players p
            join object_variables_view v on v.object_id = p.character_object
            where v.name = 'system.accountUsername' and p.station_id is not null and v.value is not null
        """)
        lines = ["label\t{}\t{}\n".format(scheme, basis)]
        lines.extend("{}\t{}\tplayers.station_id\n".format(station, name) for station, name in source)
        result = subprocess.run([executable, "verify"], input="".join(lines).encode(),
                                stderr=subprocess.PIPE)
        if result.returncode:
            raise ValueError("Account evidence contradicts the source station ID label")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--commit", action="store_true", help="commit the validated copy")
    parser.add_argument(
        "--verify",
        action="store_true",
        help="compare order-independent row/value multiset digests and sequence watermarks",
    )
    parser.add_argument("--cluster", default=os.environ.get("SWG_CLUSTER"), help="require this saved cluster before committing")
    parser.add_argument("--station-id-tool", help="verify the account label with the compiled stationIdScheme")
    args = parser.parse_args()
    if args.commit and not args.verify:
        parser.error("Use --verify for a rehearsal, then --verify --commit for a verified cutover.")
    if oracledb is None or psycopg is None:
        raise ValueError("Install import-requirements.txt (oracledb and psycopg) to run import_oracle.py")
    database = required("PGDATABASE")
    oracledb.defaults.fetch_decimals = True
    with oracledb.connect(user=required("SWG_ORACLE_USER"), password=required("SWG_ORACLE_PASSWORD"),
                          dsn=required("SWG_ORACLE_DSN")) as oracle, psycopg.connect() as postgres:
        if postgres.info.dbname != database:
            raise ValueError("PGDATABASE must be the name of the dedicated target database")
        tables_copied, rows = migrate(oracle, postgres, verify=args.verify)
        if args.cluster:
            with postgres.cursor() as target:
                target.execute("select count(*) from cluster_list where name=%s", (args.cluster,))
                if target.fetchone() != (1,):
                    raise ValueError("Destination cluster name must match the original Oracle world")
        if args.station_id_tool:
            verify_account_rule(oracle, args.station_id_tool)
        if args.commit:
            postgres.commit()
            print(f"Committed {rows} rows in {tables_copied} tables. Activate the copy and restore Station Chat before starting.")
        else:
            postgres.rollback()
            print(f"Dry run validated {rows} rows in {tables_copied} tables. No changes committed.")


if __name__ == "__main__":
    try:
        main()
    except Exception as error:
        known = (ValueError,)
        if oracledb is not None:
            known += (oracledb.Error,)
        if psycopg is not None:
            known += (psycopg.Error,)
        if not isinstance(error, known):
            raise
        # Avoid printing COPY's error context, which may include player data.
        print("Import failed:", str(error).splitlines()[0], file=sys.stderr)
        sys.exit(1)
