#!/usr/bin/env bash
# Free local CI runner for the SWG PostgreSQL tooling and regression suites.
# Runs all 7 suites against a disposable postgres:19-bookworm Docker container
# (and runs test_import_oracle.py with psycopg inside the Dockerfile.import image),
# leaving no running containers, networks, or images behind.
set -euo pipefail

REPO_ROOT="$(cd "$(dirname "$0")/../../../../.." && pwd)"
NET="swg-pg-local-ci-$$"
PG_NAME="swg-pg-local-ci-db-$$"
PG_IMAGE="${SWG_PG_TEST_IMAGE:-postgres:19-bookworm}"
IMPORT_IMG="swg-import-local-ci-$$"
WORK="$(mktemp -d -t swg-local-ci-XXXXXX)"

cleanup() {
    docker rm -fv "$PG_NAME" >/dev/null 2>&1 || true
    docker network rm "$NET" >/dev/null 2>&1 || true
    docker rmi "$IMPORT_IMG" >/dev/null 2>&1 || true
    rm -rf "$WORK"
}
trap cleanup EXIT

cd "$REPO_ROOT"

echo "=== Starting disposable $PG_IMAGE container ==="
docker network create "$NET" >/dev/null
docker run -d --name "$PG_NAME" --network "$NET" \
    -p 127.0.0.1::5432 \
    -e PGCTLTIMEOUT=180 -e POSTGRES_USER=swg -e POSTGRES_PASSWORD=swg -e POSTGRES_DB=swg_pg_ci \
    "$PG_IMAGE" >/dev/null

PGPORT_HOST="$(docker port "$PG_NAME" 5432/tcp | head -n1 | sed 's/.*://')"
# Never let an inherited service or address override the disposable database.
unset PGHOSTADDR PGSERVICE PGOPTIONS PGDATABASE
export PGHOST=127.0.0.1
export PGPORT="$PGPORT_HOST"
export PGUSER=swg
export PGPASSWORD=swg
export PGCLIENTENCODING=UTF8
export PYTHONIOENCODING=utf-8

# A cold initdb can take over a minute on a busy VM. Wait for TCP readiness.
for _ in $(seq 1 300); do
    if pg_isready -h "$PGHOST" -p "$PGPORT" -U "$PGUSER" -d swg_pg_ci >/dev/null 2>&1; then
        break
    fi
    [[ $(docker inspect -f '{{.State.Running}}' "$PG_NAME") == true ]] || break
    sleep 1
done
pg_isready -h "$PGHOST" -p "$PGPORT" -U "$PGUSER" -d swg_pg_ci || {
    docker logs --tail 30 "$PG_NAME" >&2
    exit 1
}

echo "=== 1. Default Oracle audit unchanged & PG audit fixtures ==="
perl game/server/database/tools/int32_audit/make_audit.pl | \
    diff -u game/server/database/tools/int32_audit/audit.sql -
python3 game/server/database/tools/int32_audit/test/audit_generation_test.py \
    --pg-fixtures "$WORK/fixtures"
(
    cd "$WORK/fixtures"
    run_expect_ok() {
        local db=$1 file=$2 needle=$3 out
        out=$(psql -X -w -v ON_ERROR_STOP=1 -d "$db" -f "$file" 2>&1)
        grep -q "$needle" <<< "$out" || { echo "Missing '$needle' in $file: $out" >&2; exit 1; }
        echo "  PASS ok: $file"
    }
    run_expect_fail() {
        local db=$1 file=$2 needle=$3 out
        if out=$(psql -X -w -v ON_ERROR_STOP=1 -d "$db" -f "$file" 2>&1); then
            echo "Expected failure for $file: $out" >&2
            exit 1
        fi
        grep -qi "$needle" <<< "$out" || { echo "Missing '$needle' in $file: $out" >&2; exit 1; }
        echo "  PASS fail: $file"
    }
    createdb swg_fx_empty
    for c in empty-combined.sql empty-game.sql invalid-kind.sql; do
        run_expect_fail swg_fx_empty "$c" "error"
    done
    dropdb swg_fx_empty

    createdb swg_fx_game
    psql -X -w -q -v ON_ERROR_STOP=1 -d swg_fx_game -f setup-game.sql
    run_expect_ok swg_fx_game clean-game.sql "RESULT: CLEAN"
    run_expect_ok swg_fx_game null-info.sql "RESULT: CLEAN"
    run_expect_fail swg_fx_game wrong-schema.sql "missing"
    run_expect_fail swg_fx_game out-of-range.sql "PROBLEM"
    run_expect_fail swg_fx_game fraction.sql "PROBLEM"
    run_expect_fail swg_fx_game missing-column.sql "missing"
    dropdb swg_fx_game

    createdb swg_fx_login
    psql -X -w -q -v ON_ERROR_STOP=1 -d swg_fx_login -f setup-login.sql
    run_expect_ok swg_fx_login clean-login.sql "RESULT: CLEAN"
    dropdb swg_fx_login

    createdb swg_fx_sp
    psql -X -w -q -v ON_ERROR_STOP=1 -d swg_fx_sp -f setup-sp-character.sql
    run_expect_ok swg_fx_sp clean-sp-character.sql "RESULT: CLEAN"
    dropdb swg_fx_sp

    createdb swg_fx_combined
    psql -X -w -q -v ON_ERROR_STOP=1 -d swg_fx_combined -f setup-game.sql -f setup-login.sql -f setup-sp-character.sql
    run_expect_ok swg_fx_combined clean-combined.sql "RESULT: CLEAN"
    dropdb swg_fx_combined
)

echo "=== 2. PostgreSQL database integration suite (run.sh) ==="
createdb swg_run_sh
SWG_PG_TEST_DATABASE=swg_run_sh bash game/server/database/postgresql/tests/run.sh
dropdb swg_run_sh

echo "=== 3. Dockerfile.import build & smoke test ==="
docker build -f game/server/database/postgresql/Dockerfile.import -t "$IMPORT_IMG" game/server/database/postgresql
docker run --rm --entrypoint python "$IMPORT_IMG" -c \
    "import import_oracle; b = import_oracle.load_audit_pg_sql(); assert 'RESULT: CLEAN' in b; print('Dockerfile.import OK')"

echo "=== 4. test_import_oracle.py (unit + live psycopg migrate(verify=True)) ==="
createdb swg_import_ref
psql -X -w -q -v ON_ERROR_STOP=1 -d swg_import_ref -f game/server/database/postgresql/schema.sql
docker run --rm --network "$NET" \
    -v "$REPO_ROOT/game/server/database:/db:ro" \
    -w /db/postgresql \
    -e PGHOST="$PG_NAME" -e PGPORT=5432 -e PGUSER=swg -e PGPASSWORD=swg -e PGDATABASE=swg_import_ref \
    --entrypoint python "$IMPORT_IMG" -m unittest -v \
    tests.test_import_oracle.ImportOracleLiveMigrateTest
PGDATABASE=swg_import_ref python3 -m unittest -v \
    game/server/database/postgresql/tests/test_import_oracle.py
dropdb swg_import_ref

echo "=== 5. stationIdScheme PostgreSQL tests (-m64 and -m32) ==="
for bits in 64 32; do
    echo "--- stationIdScheme -m${bits} ---"
    g++ "-m${bits}" -std=c++17 -Wall -Wextra \
        -DLINUX=1 -Dlinux=1 -D_USING_STL=1 -DDEBUG_LEVEL=0 -DPRODUCTION=1 \
        -Iengine/shared/library/sharedFoundation/include/public \
        -Iengine/shared/library/sharedFoundationTypes/include/public \
        -Iengine/shared/library/sharedDebug/include/public \
        engine/server/application/StationIdScheme/src/linux/main.cpp \
        engine/shared/library/sharedFoundation/src/shared/StationIdFromAccountName.cpp \
        -o "$WORK/stationIdScheme-${bits}"
    db="swg_rekey_${bits}"
    createdb "$db"
    PGDATABASE="$db" STATION_ID_SCHEME_BIN="$WORK/stationIdScheme-${bits}" \
        python3 -m unittest -v game/server/database/tools/station_id_scheme/test/test_rekey_pg.py
    dropdb "$db"
done

echo "=== 6. src_postgresql standalone C++ tests (-m64 with libpq, -m32 unit) ==="
createdb swg_cpp_test
psql -X -w -q -v ON_ERROR_STOP=1 -d swg_cpp_test \
    -f game/server/database/postgresql/schema.sql \
    -f game/server/database/postgresql/views.sql \
    -f game/server/database/postgresql/core.sql
psql -X -w -q -v ON_ERROR_STOP=1 -d swg_cpp_test \
    -c "insert into version_number (version_number, min_version_number) values (272, 272);" \
    -c "insert into free_object_ids (start_id, end_id) values (1000000, null);"
PGDATABASE=swg_cpp_test python3 game/server/database/postgresql/tests/run_cpp_tests.py --arch 64
python3 game/server/database/postgresql/tests/run_cpp_tests.py --arch 32 --skip-libpq
dropdb swg_cpp_test

echo "=== 7. capture_character_state.sql smoke test ==="
createdb swg_capture_test
psql -X -w -q -v ON_ERROR_STOP=1 -d swg_capture_test \
    -f game/server/database/postgresql/schema.sql \
    -f game/server/database/postgresql/views.sql
psql -X -w -q -v ON_ERROR_STOP=1 -d swg_capture_test -c "
    insert into objects (object_id, scene_id, x, y, z, cash_balance, bank_balance, contained_by, load_with, deleted)
        values (1001, 'tatooine', 1.5, 2.5, 3.5, 10, 20, 0, 1001, 0),
               (1002, 'tatooine', 0, 0, 0, 0, 0, 1001, 1001, 0);
    insert into players (character_object, station_id, uc_character_name, character_full_name, create_time, last_login_time)
        values (1001, -1890265955, 'ALICE', 'Alice', '2026-09-28 14:35:20', '2026-09-28 14:35:20');
    insert into player_objects (object_id, station_id) values (1002, -1890265955);
    insert into waypoints (object_id, waypoint_id, location_x, location_y, location_z, location_scene, name, color, active)
        values (1001, 1003, 1, 2, 3, 0, 'Base', 1, 'Y');
    insert into object_variable_names (id, name) values (1, 'test.flag'), (2, '_zone');
    insert into object_variables (object_id, name_id, type, value, detached)
        values (1001, 1, 2, 'ok', 0), (1001, 2, 2, 'start', 0);
"
out=$(psql -X -w -qAt -v ON_ERROR_STOP=1 -v character_id=1001 -d swg_capture_test \
    -f game/server/database/postgresql/tests/capture_character_state.sql)
for tag in 'PLAYER|' 'OBJECT|' 'RELATED|' 'PLAYEROBJECT|' 'WAYPOINT|' 'OBJVAR|'; do
    grep -q "^${tag}" <<< "$out" || { echo "Missing ${tag} section" >&2; exit 1; }
done
expected=$'OBJVAR|1001|_zone|2|start\nOBJVAR|1001|test.flag|2|ok'
if [[ $(grep '^OBJVAR|' <<< "$out") != "$expected" ]]; then
    echo "Unexpected variable values or sort order in the character snapshot" >&2
    exit 1
fi
echo "OK: capture_character_state.sql emitted all 6 sections with stable variable ordering"
dropdb swg_capture_test

echo "=== ALL 7 LOCAL CI SUITES PASSED ==="
