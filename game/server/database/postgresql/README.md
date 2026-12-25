# PostgreSQL server database

This directory implements the combined game and login schema for server protocol 272. PostgreSQL 14 or newer is required for recursive queries with cycle detection. New installations use PostgreSQL 19 on 64-bit Linux. PostgreSQL 16 remains a compatibility test target. Standalone CMake builds default to Oracle.

See the parent repository for [VM setup and optional migration](../../../../../docs/postgresql/INSTALL.md) or [Docker instructions](../../../../../docker/POSTGRESQL.md).

## Native build

On the prepared VM, log in as `swg` and run `swg-install`. In a clean checkout of the matching `swg-main` branch, the following commands install a fresh world and then start it.

```sh
ant swg
ant start
```

Use `ant stop` to request a final save. After a backup, `ant update_swg` updates the stopped installation on its original database. Startup and updates reject an empty or incompatible world. For migration, use the separate workflow below before creating a new world.

Outside the Tumbleweed VM, install the SWG build tools, libpq headers, the PostgreSQL client, Python 3 and the 8-bit PCRE2 library with its development headers. CMake also accepts PCRE1 on older installations. Set `java_home.64 = ${java.home}` in `local.properties` to follow the JDK running Ant, or supply a specific JDK path.

Create a dedicated empty UTF-8 database with an application role that owns it, can create objects in `public` and can create temporary tables. Keep `public` first in its search path. Configure authentication through libpq, for example with a matching `.pgpass` file. For an existing world, use the importer **before** running any setup or starting the server.

In the main checkout put the following in `local.properties`, using your own database address and cluster name.

```properties
bits = 64
compiler = gcc
db_backend = POSTGRESQL
dbip = 127.0.0.1
pg_port = 5432
pg_major = 19
db_service = swg
db_username = swg
db_password = @libpq
cluster_name = swg
```

Use a blank `dbip` and a local `PGHOST` socket directory for peer authentication. With `@libpq` the game and Ant use normal libpq authentication, including a private password file. Use the installed major when configuring an older server. Never point a new major at an older data directory. Run `ant swg` from the parent checkout.

Keep different backends in separate build and config directories. The DB protocol setting in the generated config must agree with the compiled driver. For a C++-only build use `cmake -S src -B build-pg -DSWG_DATABASE=POSTGRESQL -DCMAKE_BUILD_TYPE=RELEASE` followed by `cmake --build build-pg --parallel 4`.

## Database operations

Run `bash manage.sh` in this directory with standard libpq variables `PGHOST`, `PGPORT`, `PGDATABASE` and `PGUSER`. Supply authentication separately. The command needs an explicit `PGDATABASE`. Each invocation runs in one transaction with stop-on-error enabled.

| Action | Effect |
| --- | --- |
| `preflight` | Validate an empty destination or check an existing world. |
| `check` | Require an existing world. Check version, cluster, station ID label, clock and allocator ranges. |
| `initialize /path/to/templates.sql` | Install the schema, routines, seed data and templates atomically. Repeated initialization preserves existing data. |
| `install` | Initialize the schema without templates, or refresh functions and views on a valid world. |
| `boot /path/to/templates.sql` | Refresh routines and the existing cluster address. Load templates only when the table is empty. |
| `upgrade` | Refresh routines and views on the existing world. |
| `update /path/to/templates.sql` | Upgrade an existing world and add missing templates. |
| `refresh /path/to/templates.sql` | Add missing mappings. Reject conflicting CRCs. |
| `templates /path/to/templates.sql` | Explicitly replace all template mappings, including custom rows. Back up first. |
| `cluster` | Register `SWG_CLUSTER` or refresh its address from `SWG_ADDRESS`. |
| `limits` | Apply `SWG_ACCOUNT_LIMIT`, `SWG_CLUSTER_LIMIT` and `SWG_SLOTS`. |

`SWG_PG_MAJOR` checks the expected major. Run maintenance with the game stopped. Generate trusted templates with `ant process_templates`. The loader checks the final row count.

The defaults are `swg`, `127.0.0.1`, 10, 250 and 10 respectively. Ant passes these values from project properties. The historical Oracle delta scripts and `drop_database` are Oracle-only. New PostgreSQL schema changes need a reviewed migration before a new protocol version can be used.

## Offline Oracle import

On an unused PostgreSQL VM or checkout, follow the [full transfer and recovery instructions](../../../../../docs/postgresql/INSTALL.md#optional-oracle-migration). Start with `ant prepare_migration`. Run `ant migrate_check` against a restored copy before cutover. Stop all source writers, take final backups and repeat the rehearsal. Only `ant migrate_commit` writes the verified copy. `ant migrate_activate` retries activation following a committed copy. Station Chat uses a separate SQLite backup.

For direct use of the importer, install the Python dependencies from `import-requirements.txt` in a virtual environment. Python 3.12 and 3.13 are suitable. Use one **combined** v272 Oracle game and login schema reachable with the Python driver's thin mode. First run the [read-only integer audit](../tools/int32_audit/README.md) and check the [account rule](../tools/station_id_scheme/README.md). Supply `SWG_ORACLE_DSN`, `SWG_ORACLE_USER`, `SWG_ORACLE_PASSWORD` and the libpq variables for a separate empty database. These examples run from this directory with a current build in the parent repository.

```sh
export SWG_CLUSTER=swg
tool=../../../../../build/bin/stationIdScheme
python import_oracle.py --verify --station-id-tool "$tool"
# Review skipped tables and checks before running a final offline transfer.
python import_oracle.py --verify --station-id-tool "$tool" --commit
bash manage.sh update ../../../../../build/templates.sql
```

`--commit` requires `--verify`. Both packaged workflows check the original cluster name and account rule. The Ant workflow stages chat, records the rehearsal and handles activation retries. For manual transfers restore the stopped chat backup separately and use `ant start` from the parent checkout. Keep Oracle intact for rollback before new player writes.

The importer creates the baseline in an empty PostgreSQL database, rejects pre-update-273 `resource_types.depleted_timestamp` values in `2147483648..4294967295` (see `SWG-Source/src#53`), copies named columns in foreign-key order from a read-only Oracle transaction, checks counts, restores the five sequence watermarks, and executes `../tools/int32_audit/audit_pg.sql` against the uncommitted target so narrow-column overflows (`rank`, `posture`, `color`, `port`, etc.) fail before commit. Passing `--verify` additionally compares order-independent, multiplicity-sensitive SHA-256 multiset digests of every copied table's values between Oracle and PostgreSQL (treating empty strings as NULL to match Oracle) and verifies every restored sequence watermark. It preserves the source `station_id_scheme`, signed CRCs, world clock and free ID ranges. It checks these ranges against existing object and message IDs. An unlabelled database must first be resolved using the [station ID tool](../tools/station_id_scheme/README.md), and a `gcc64` database can optionally be converted to `gcc32` with `stationIdScheme rekey` before or after import. Added columns or missing baseline tables stop the import. Additional Oracle tables are reported and skipped. Separate login, gold and per-cluster Oracle schemas, custom PL/SQL and external tools require their own conversion.

## Packed strings and existing PostgreSQL worlds

SWG puts NUL bytes inside strings. For example, `market_auctions.item_name` can contain a display name, a NUL, resource details and a quantity. The same byte can occur in other fields. **Leave these values intact in Oracle.** The importer, scalar binds, arrays and result readers use one reversible representation in PostgreSQL. `--verify` compares the original Oracle values with decoded PostgreSQL values. A tab and a NUL compare differently. During the copy, the log lists each affected field with counts of packed rows, NUL bytes, non-UTF-8 bytes and literal markers. These counts identify fields to check without printing player values.

PostgreSQL text format 1 reserves U+F0000 through U+F00FF. Each marker represents one byte, with U+F0000 representing NUL. Ordinary UTF-8, including tabs and line breaks, stays literal. Invalid UTF-8 bytes in narrow strings are escaped individually. A literal character in the reserved range is stored as four escaped UTF-8 bytes. Limits apply to the decoded bytes. SQL NULL and empty input follow the Oracle convention. See the [driver review](docs/driver-review.md) for the tested cases and limitations.

For third-party SQL writers, `public.swg_escape_text(value)` escapes a **literal** PostgreSQL string once. Use `encoded_nul` to assemble a packed field. Never escape an already encoded column again. For example, this read-only query produces a packed value.

```sql
select swg_escape_text('Minerai étoilé') || encoded_nul || swg_escape_text(' (iron)     42')
from public.swg_text_format where version = 1;
```

**Upgrading a PostgreSQL world from the earlier branch** requires a saved shutdown and a verified backup. Run `ant update_swg` using the matching parent and source release before `ant start`. Docker users should follow the [container update instructions](../../../../../docker/POSTGRESQL.md#back-up-restore-and-update). Startup refuses an unconverted world. The update converts tabs to separators only in legacy `market_auctions.item_name` and protects existing literal markers in game text. It records the format in `public.swg_text_format` in the same transaction. Repeating the update preserves newly written tabs. The old format conflated literal tabs with separators in that one field. Only a copy of the original Oracle values can resolve that ambiguity.

Keep the format view in backups. Never drop it to retry an update, start an old binary against the converted database or restore only the game tables. To roll back, restore the pre-update database, matching binaries, configuration and chat together.

## Integration tests

Run `bash game/server/database/postgresql/tests/run_ci_local.sh` from `src` for the disposable Docker suite. It defaults to PostgreSQL 19. Set `SWG_PG_TEST_IMAGE=postgres:16-bookworm` for the compatibility run. Install Docker, g++ with multilib support, libpq development files, the PostgreSQL client, Python and Perl.

Use a fresh database owned by the test role. The tests reserve real ID blocks and write test fixtures. Never point them at a live database. Run the following from the main checkout with libpq credentials configured.

```sh
export PGHOST=127.0.0.1 PGUSER=swg
# Have a database administrator create an empty swg_pg_test database owned by this user.
export SWG_PG_TEST_DATABASE=swg_pg_test
export SWG_PG_TEST_BUILD="$PWD/build"
bash src/game/server/database/postgresql/tests/run.sh
```

Omit `SWG_PG_TEST_BUILD` to skip the native server binaries. With g++ and libpq headers, `run.sh` also extracts the server SQL and checks translated parameters and result projections against the installed routines. With a configured PostgreSQL CMake tree the suite also builds and runs the three native database tests. It covers all 25 generated object types, character and market operations, concurrent ID allocation, cleanup, invalid startup state and repeated initialization.

For an end-to-end check, start an isolated two-planet cluster with Corellia and Tatooine, create a character, enter the world, send mail, log out and shut down normally. Record the account ID, character ID and inventory before restarting. Check that the same account can re-enter with those IDs and the same items. Verify the original mail and compare `safeLogout` and the `chatSpam` variables after a saved shutdown. Repeat with a save imported from an isolated Oracle instance. See [live persistence checks and SWG Test Studio notes](docs/live-persistence-and-test-studio.md) and `tests/capture_character_state.sql` for deterministic before/after SQL diffs and PostgreSQL fixture-reset patterns.

## Implementation notes

- `sharedDatabaseInterface/src_postgresql` implements the existing session, query and array interfaces with libpq. The adapter accepts the server's fixed package-call format and sends parameters separately. Native PostgreSQL statements use positional `$1` placeholders. It has no general PL/SQL interpreter.
- `generate_objects.py` reads the persister signatures used by the C++ generator and the baseline column types. It emits load, add, save and remove routines. Keep the generated bind order, SQL projections and C++ field widths synchronized.
- Network IDs are signed 64-bit values. The existing protocol stores unsigned 32-bit station IDs and CRCs in signed 32-bit form. Empty bound strings follow Oracle's NULL convention.
- The worker owns each snapshot transaction. Locator lists are temporary and clear on commit. Bulk operations bind one array per column and reject length mismatches. Results are buffered by libpq before the existing row-batch API consumes them. Measure peak memory and latency with your world before a production cutover.
- The backend covers the game server's database calls. Native SQL provided by administrators, historical reports and third-party tools may still use Oracle syntax. Chat data remains in SQLite.
