# Live persistence checks and SWG Test Studio on PostgreSQL

This note pairs the PostgreSQL backend with the persistence-diff workflow and
automated gameplay testing used during the 32-to-64-bit Oracle server migration.

## 1. Save / restart / reload SQL diff checklist

`tests/capture_character_state.sql` produces a deterministic, sorted,
pipe-delimited snapshot of a character's `players`, `objects`, contained /
`load_with` related objects, `player_objects`, `waypoints`, and
`object_variables_view` rows.

```sh
# 1. Before graceful shutdown (after creating a character / waypoint / item)
psql -X -qAt -v ON_ERROR_STOP=1 -v character_id=368004720 -d swg \
    -f game/server/database/postgresql/tests/capture_character_state.sql > before-restart.txt

# 2. Stop the cluster gracefully, wait for final save, restart it
psql -X -qAt -v ON_ERROR_STOP=1 -v character_id=368004720 -d swg \
    -f game/server/database/postgresql/tests/capture_character_state.sql > after-restart.txt
diff -u before-restart.txt after-restart.txt

# 3. Log the character back in, log out, wait for full unload, snapshot again
psql -X -qAt -v ON_ERROR_STOP=1 -v character_id=368004720 -d swg \
    -f game/server/database/postgresql/tests/capture_character_state.sql > after-reload.txt
diff -u after-restart.txt after-reload.txt
```

What to expect (observed in the September 2026 64-bit Oracle migration smoke):

- Between live pre-shutdown and post-restart, ground `y` can settle (e.g., `0` →
  final ground height) during the final save; confirm identity, contained
  objects, waypoints, balances, and objvars remain identical.
- Between post-restart and post-reconnect, only `last_login_time` should change
  when the character did not move or mutate state.
- Run `game/server/database/tools/int32_audit/audit_pg.sql` afterwards and
  confirm `RESULT: CLEAN`.

## 2. Pre- and post-import Oracle → PostgreSQL verification

Before running `import_oracle.py`, run the read-only integer audit on the
Oracle source:

```sh
sqlplus /nolog
# connect as the schema owner, then:
@game/server/database/tools/int32_audit/audit.sql game
@game/server/database/tools/int32_audit/audit.sql login
# if character_profile is used:
@game/server/database/tools/int32_audit/audit.sql sp-character
```

Run `import_oracle.py --verify` for a rehearsal. Use `--verify --commit`
only for the final transfer. Review the packed-field counts for embedded
NULs and invalid bytes. In addition to row counts, verification covers

- the pre-update-273 `resource_types.depleted_timestamp` range
  `2147483648..4294967295`, including unsigned `0xFFFFFFFF`
- the uncommitted target's integer audit, including narrow types and `LOAD_RANGE`
- order-independent, multiplicity-sensitive SHA-256 multiset digests of every
  copied table, comparing the original Oracle values with decoded PostgreSQL
  values, including embedded NULs, tabs and literal marker characters
- all five PostgreSQL sequence watermarks.

Before the rehearsal, record a listing with a quantity, a biography, an object
variable and a letter from a test account. Include non-ASCII text. Check the
original values and client display before the transfer, then again after a
saved restart. Check Oracle client and database character sets when the source
already contains replacement characters. Station Chat uses a separate SQLite
file. A byte-identical backup can preserve a message that lost Unicode during
the original send. See the [driver review](driver-review.md) for the observed
case and SQL checks.

## 3. Running automated gameplay suites (SWG Test Studio / protocol driver)

When driving the PostgreSQL Docker stack (`swg-main/docker/docker-compose.postgresql.yml`)
with an external protocol-driver harness such as SWG Test Studio:

- Point the protocol driver at the PostgreSQL cluster's published game ports on
  an isolated test network, using dedicated non-god test characters.
- Suites covering `login_relogin`, `create_character`, `gamma_shuttle`,
  `ord_round_trip`, `ship_and_group`, and `terminal_journey` require no Oracle
  dependencies on the client side; only server-side fixture snapshot/reset
  helpers change.
- For fast isolated fixture reset on PostgreSQL (analogous to Oracle's `WGC_`
  schema copy / snapshot table copy):
  - **Template database copy** (fastest when no sessions are connected to the
    template): `CREATE DATABASE swg_test_run TEMPLATE swg_test_baseline;`
  - **Archive snapshot/restore**: `pg_dump -U swg -d swg -Fc > baseline.dump`
    followed by `pg_restore --exit-on-error --clean --if-exists -U swg -d swg_test_run < baseline.dump`.
- Combine each gameplay suite with `capture_character_state.sql` before and
  after a graceful cluster stop/start to prove end-to-end save parity rather
  than in-memory state only.
