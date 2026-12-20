# PostgreSQL server database

This directory implements the combined game and login schema for server protocol 272. PostgreSQL 14 or newer is required for recursive queries with cycle detection. PostgreSQL 16 on 64-bit Linux is the tested configuration. Oracle remains the default build.

For a packaged build and an offline migration walkthrough, see [the main repository's Docker guide](../../../../../docker/POSTGRESQL.md).

## Native build

Use a separate checkout with the matching main repository, initialized submodules and unmodified config templates. The usual native SWG compiler, Java, CMake, Perl and Ant prerequisites still apply. Install the libpq development headers and library, the `psql` client and Python 3.6 or newer. This build has no OCI dependency.

Create a dedicated empty UTF-8 database with an application role that owns it, can create objects in `public` and can create temporary tables. Keep `public` first in its search path. Configure authentication through libpq, for example with a matching `.pgpass` file. For an existing world, use the importer **before** running any setup or starting the server.

In the main checkout put the following in `local.properties`, using your own database address and cluster name.

```properties
bits = 64
compiler = gcc
db_backend = POSTGRESQL
dbip = 127.0.0.1
pg_port = 5432
db_service = swg
db_username = swg
db_password = @libpq
cluster_name = swg
```

The `@libpq` token lets the game and Ant use the libpq password file or `PGPASSWORD` environment variable. Ensure credentials are available to the account starting the servers. The command below generates configs, builds the server and data, then initializes or validates the database. Replace `127.0.0.1` with the internal server address as needed. Set the client-facing address in the connection server config if it differs.

```sh
ant -Dfirstrun=true -DADDR4=127.0.0.1 update_configs
ant -Dnproc=4 compile_src compile_chat compile_java compile_miff compile_tab compile_tpf process_templates
ant -DADDR4=127.0.0.1 postgres_boot create_symlinks
```

Start the cluster with the normal server launcher. Keep different backends in separate build and config directories. The DB protocol setting in the generated config must agree with the compiled driver. For a C++-only build use `cmake -S src -B build-pg -DSWG_DATABASE=POSTGRESQL -DCMAKE_BUILD_TYPE=RELEASE` followed by `cmake --build build-pg --parallel 4`.

## Database operations

Run `bash manage.sh` in this directory with standard libpq variables `PGHOST`, `PGPORT`, `PGDATABASE` and `PGUSER`. Supply authentication separately. The command needs an explicit `PGDATABASE`. Each invocation runs in one transaction with stop-on-error enabled.

| Action | Effect |
| --- | --- |
| `install` | Initialize an empty schema, or validate v272 and reinstall functions and views. Only a new database gets seed data, default limits and a cluster. |
| `boot /path/to/templates.sql` | Install, refresh the named cluster's address and load templates if the table is empty. |
| `check` | Check version, station ID scheme, clock and allocator ranges. |
| `cluster` | Register `SWG_CLUSTER` or refresh its address from `SWG_ADDRESS`. |
| `limits` | Apply `SWG_ACCOUNT_LIMIT`, `SWG_CLUSTER_LIMIT` and `SWG_SLOTS`. |
| `templates /path/to/templates.sql` | Replace the template table using trusted PostgreSQL output from `processTemplateList.pl --postgresql`. |

The defaults are `swg`, `127.0.0.1`, 10, 250 and 10 respectively. Ant passes these values from project properties. The historical Oracle delta scripts and `drop_database` are Oracle-only. New PostgreSQL schema changes need a reviewed migration before a new protocol version can be used.

## Offline Oracle import

Use Python 3.12 with the optional dependencies from `import-requirements.txt`. Only the conversion tool needs the Python database drivers. Use a quiet copy of one **combined** v272 Oracle schema. Keep both game servers stopped. Preserve the original database backup and chat files. Set `SWG_ORACLE_DSN`, `SWG_ORACLE_USER`, `SWG_ORACLE_PASSWORD` and the destination libpq variables. The Oracle connection must support the Python driver's thin mode.

```sh
# Pre-import read-only audit on the Oracle source (run as schema owner):
#   sqlplus /nolog -> @../tools/int32_audit/audit.sql game  (and login / sp-character)
python3 -m venv /tmp/swg-import-venv
/tmp/swg-import-venv/bin/python -m pip install -r import-requirements.txt
/tmp/swg-import-venv/bin/python import_oracle.py --verify
# Review the dry run and any skipped custom tables before committing.
/tmp/swg-import-venv/bin/python import_oracle.py --verify --commit
bash manage.sh install
```

The importer creates the baseline in an empty PostgreSQL database, rejects pre-update-273 `resource_types.depleted_timestamp` values in `2147483648..4294967295` (see `SWG-Source/src#53`), copies named columns in foreign-key order from a read-only Oracle transaction, checks counts, restores the five sequence watermarks, and executes `../tools/int32_audit/audit_pg.sql` against the uncommitted target so narrow-column overflows (`rank`, `posture`, `color`, `port`, etc.) fail before commit. Passing `--verify` additionally compares order-independent, multiplicity-sensitive SHA-256 multiset digests of every copied table's values between Oracle and PostgreSQL (treating empty strings as NULL to match Oracle) and verifies every restored sequence watermark. It preserves the source `station_id_scheme`, signed CRCs, world clock and free ID ranges. It checks these ranges against existing object and message IDs. An unlabelled database must first be resolved using the [station ID tool](../tools/station_id_scheme/README.md), and a `gcc64` database can optionally be converted to `gcc32` with `stationIdScheme rekey` before or after import. Added columns or missing baseline tables stop the import. Additional Oracle tables are reported and skipped. Separate login, gold and per-cluster Oracle schemas, custom PL/SQL and external tools require their own conversion.

For `market_auctions.item_name`, SWG separates the display name from quantity or resource details with a NUL character. PostgreSQL text cannot store NUL, so the importer and server store this separator as a tab. `--verify` applies the same conversion to Oracle names before comparing them with the stored values. When loading listings, the server treats every tab in this field as a separator and converts it back to NUL. Leave the Oracle names intact and rebuild `SwgDatabaseServer` with `ant compile_src` before starting the imported world.

## Integration tests

Use a fresh database owned by the test role. The tests reserve real ID blocks and write test fixtures. Never point them at a live database. Run the following from the main checkout with libpq credentials configured.

```sh
export PGHOST=127.0.0.1 PGUSER=swg
# Have a database administrator create an empty swg_pg_test database owned by this user.
export SWG_PG_TEST_DATABASE=swg_pg_test
export SWG_PG_TEST_BUILD="$PWD/build-pg"
bash src/game/server/database/postgresql/tests/run.sh
```

Omit `SWG_PG_TEST_BUILD` for SQL-only tests. With a configured PostgreSQL CMake tree the suite also builds and runs the three native database tests. It covers all 25 generated object types, character and market operations, concurrent ID allocation, cleanup, invalid startup state and repeated initialization.

For an end-to-end check, start an isolated two-planet cluster with Tatooine and tutorial, create a character, enter the tutorial, log out and shut down normally. Record the account ID, character ID and inventory before restarting. Check that the same account can re-enter with those IDs and the same items. Repeat with a save imported from an isolated Oracle instance. See [live persistence checks and SWG Test Studio notes](docs/live-persistence-and-test-studio.md) and `tests/capture_character_state.sql` for deterministic before/after SQL diffs and PostgreSQL fixture-reset patterns.

## Implementation notes

- `sharedDatabaseInterface/src_postgresql` implements the existing session, query and array interfaces with libpq. The adapter accepts the server's fixed package-call format and sends parameters separately. Native PostgreSQL statements use positional `$1` placeholders. It has no general PL/SQL interpreter.
- `generate_objects.py` reads the persister signatures used by the C++ generator and the baseline column types. It emits load, add, save and remove routines. Keep the generated bind order, SQL projections and C++ field widths synchronized.
- Network IDs are signed 64-bit values. The existing protocol stores unsigned 32-bit station IDs and CRCs in signed 32-bit form. Empty bound strings follow Oracle's NULL convention.
- The worker owns each snapshot transaction. Locator lists are temporary and clear on commit. Bulk operations bind one array per column and reject length mismatches. Results are buffered by libpq before the existing row-batch API consumes them. Measure peak memory and latency with your world before a production cutover.
- The backend covers the game server's database calls. Native SQL provided by administrators, historical reports and third-party tools may still use Oracle syntax. Chat data remains in SQLite.
