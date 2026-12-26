#!/usr/bin/env bash
# Run only against an empty disposable database. The allocator test commits
# reservations, and the native integration tests insert test-only rows.
set -euo pipefail
: "${SWG_PG_TEST_DATABASE:?set SWG_PG_TEST_DATABASE to an empty scratch database}"
export PYTHONIOENCODING=utf-8 PGCLIENTENCODING=UTF8
export PGDATABASE="$SWG_PG_TEST_DATABASE"
cd "$(dirname "$0")"
query=(psql -X -w -qAt -v ON_ERROR_STOP=1)
if [[ $("${query[@]}" -c "select count(*) from pg_class where relnamespace='public'::regnamespace and relkind in ('r','p','v','m','S')") != 0 ]]; then
    echo "Expected an empty public schema in the test database" >&2
    exit 2
fi

templates=$(mktemp)
trap 'rm -f "$templates"' EXIT
printf '0xFFFFFFFF\tobject/test.iff\n' | perl ../../templates/processTemplateList.pl --postgresql > "$templates"
expect_rejection() {
    local message=$1 result
    shift
    if result=$("$@" 2>&1); then
        echo "Expected failure: $message" >&2
        exit 1
    fi
    [[ "$result" == *"$message"* ]] || { echo "$result" >&2; exit 1; }
}
# A wrong major, missing world or incomplete data file must never become a
# successful installation, even if the rest of the schema was valid.
bash ../manage.sh preflight
expect_rejection 'wrong PostgreSQL major' env SWG_PG_MAJOR=999 bash ../manage.sh preflight
for mode in boot check update upgrade refresh; do
    expect_rejection 'Expected an existing SWG world' bash ../manage.sh "$mode" "$templates"
done
sed -i 's/expected_rows 1/expected_rows 2/' "$templates"
expect_rejection 'Incomplete template list' bash ../manage.sh initialize "$templates"
[[ $("${query[@]}" -c "select to_regclass('public.version_number') is null") == t ]]
sed -i 's/expected_rows 2/expected_rows 1/' "$templates"
for backend in '' '--postgresql'; do
    expect_rejection 'Empty template list' perl ../../templates/processTemplateList.pl $backend < /dev/null
done
# Simultaneous first starts must share the schema and seed it exactly once.
bash ../manage.sh initialize "$templates" &
first_boot=$!
bash ../manage.sh initialize "$templates" &
second_boot=$!
status=0
wait "$first_boot" || status=1
wait "$second_boot" || status=1
if ((status != 0)); then exit 1; fi
[[ $("${query[@]}" -c "select id from object_templates where name = 'object/test.iff'") == -1 ]]
[[ $("${query[@]}" -c "select scheme from station_id_scheme") == gcc32 ]]

expect_rejection 'Configured cluster does not exist' env SWG_CLUSTER=unknown-test-cluster bash ../manage.sh boot "$templates"
expect_rejection 'Expected the SWG version 272' "${query[@]}" -1 -c 'update version_number set version_number = 273' -f ../check.sql
expect_rejection 'Unknown station ID scheme' "${query[@]}" -1 -c 'delete from station_id_scheme' -f ../check.sql
expect_rejection 'overlapping object ID ranges' "${query[@]}" -1 -c 'insert into free_object_ids values (1,10), (6,12)' -f ../check.sql
[[ $("${query[@]}" -c "select count(*) from cluster_list") == 1 ]]
bash ../manage.sh check
# Rehearse the one-time conversion of the previous PostgreSQL text format.
# A tab in a legacy auction was the name/quantity separator. All other tabs
# are data, as are literal private-use characters from a customized server.
"${query[@]}" <<'SQL'
drop view public.swg_text_format;
drop function public.swg_escape_text(text);
insert into market_auctions(item_id,item_name,user_description)
    values (770099911, 'Ore' || chr(9) || '    42', 'tab' || chr(9) || chr(983040));
insert into biographies values (770099911, chr(983295) || 'pilot');
create table operator_notes(note text);
insert into operator_notes values (chr(983040));
SQL
expect_rejection 'Legacy PostgreSQL text format' bash ../manage.sh boot "$templates"
# Fail at the last step of a real upgrade. Both the replacement routines
# and the conversion of packed values must roll back with the templates.
sed -i 's|object/test.iff|object/conflict.iff|' "$templates"
expect_rejection 'pk_object_templates' bash ../manage.sh update "$templates"
sed -i 's|object/conflict.iff|object/test.iff|' "$templates"
[[ $("${query[@]}" -c "select to_regclass('public.swg_text_format') is null and
                          to_regprocedure('public.swg_escape_text(text)') is null and
                          item_name = 'Ore' || chr(9) || '    42' from market_auctions where item_id=770099911") == t ]]
bash ../manage.sh upgrade
expect_rejection 'Unknown SWG PostgreSQL text format' "${query[@]}" -1 \
    -c "create or replace view swg_text_format as select 2 as version, chr(983040) as encoded_nul" -f ../check.sql
"${query[@]}" -c "drop function public.swg_escape_text(text)"
"${query[@]}" -c "insert into market_auctions(item_id,item_name)
                  values (770099912, 'literal' || chr(9) || 'tab' || chr(983040) || '   3')"
bash ../manage.sh upgrade
"${query[@]}" <<'SQL'
do $$
begin
    if (select item_name from market_auctions where item_id=770099911)
       is distinct from 'Ore' || chr(983040) || '    42'
    or (select user_description from market_auctions where item_id=770099911)
       is distinct from 'tab' || chr(9) || chr(983283) || chr(983216) || chr(983168) || chr(983168)
    or (select biography from biographies where object_id=770099911)
       is distinct from chr(983283) || chr(983216) || chr(983171) || chr(983231) || 'pilot'
    or (select item_name from market_auctions where item_id=770099912)
       is distinct from 'literal' || chr(9) || 'tab' || chr(983040) || '   3'
    or (select note from operator_notes) is distinct from chr(983040) then
        raise exception 'Legacy text upgrade lost, re-escaped or modified unrelated data';
    end if;
end $$;
delete from market_auctions where item_id in (770099911,770099912);
delete from biographies where object_id=770099911;
drop table operator_notes;
SQL
audit_out=$("${query[@]}" -v ON_ERROR_STOP=1 -f ../../tools/int32_audit/audit_pg.sql 2>&1)
[[ "$audit_out" == *'RESULT: CLEAN (combined,'* ]] || { echo "$audit_out" >&2; exit 1; }
expect_rejection 'Integer audit failed' bash -c '
    psql -X -w -v ON_ERROR_STOP=1 -1 -c "insert into objects (object_id) values (770099901); insert into creature_objects (object_id, rank) values (770099901, 256);" -f ../../tools/int32_audit/audit_pg.sql
'
[[ $("${query[@]}" -c "select count(*) from objects where object_id = 770099901") == 0 ]]
python3 objects.py | "${query[@]}"
"${query[@]}" -f roundtrip.sql
"${query[@]}" -f queries.sql
"${query[@]}" -f operations.sql
"${query[@]}" -f maintenance.sql
python3 concurrency.py
if command -v g++ >/dev/null 2>&1; then
    python3 run_cpp_tests.py --contracts
fi
before=$("${query[@]}" -c "select max(start_id) from free_object_ids")
# Rehearse an upgrade with existing account IDs and non-default limits.
"${query[@]}" -c "update station_id_scheme set scheme='gcc64', basis='asserted'"
SWG_ACCOUNT_LIMIT=17 SWG_SLOTS=9 bash ../manage.sh limits
printf '0x00000002\tobject/one.iff\n0x00000002\tobject/two.iff\n' |
    perl ../../templates/processTemplateList.pl --postgresql > "$templates"
expect_rejection 'pk_object_templates' bash ../manage.sh templates "$templates"
[[ $("${query[@]}" -c "select id from object_templates") == -1 ]]
printf '0x00000002\tobject/replaced.iff\n' | perl ../../templates/processTemplateList.pl --postgresql > "$templates"
bash ../manage.sh boot "$templates"
[[ $("${query[@]}" -c "select scheme, basis from station_id_scheme") == 'gcc64|asserted' ]]
[[ $("${query[@]}" -c "select account_limit, num_slots from default_char_limits cross join default_character_slots where character_type_id=1") == '17|9' ]]
[[ $("${query[@]}" -c "select id from object_templates") == -1 ]]
# Routine updates keep local templates and fail on conflicting mappings.
bash ../manage.sh update "$templates"
bash ../manage.sh update "$templates"
[[ $("${query[@]}" -c "select count(*) from object_templates where id in (-1,2)") == 2 ]]
sed -i 's/replaced/other/' "$templates"
expect_rejection 'pk_object_templates' bash ../manage.sh refresh "$templates"
sed -i 's/other/replaced/' "$templates"
sed -i 's/expected_rows 1/expected_rows 2/' "$templates"
expect_rejection 'Incomplete template list' bash ../manage.sh templates "$templates"
[[ $("${query[@]}" -c "select count(*) from object_templates") == 2 ]]
sed -i 's/expected_rows 2/expected_rows 1/' "$templates"
bash ../manage.sh templates "$templates"
[[ $("${query[@]}" -c "select id from object_templates") == 2 ]]
after=$("${query[@]}" -c "select max(start_id) from free_object_ids")
[[ "$before" == "$after" ]] || { echo "Reinstall reset the ID allocator" >&2; exit 1; }

# Optional build directory (absolute path) for the native tests.
if [[ -n "${SWG_PG_TEST_BUILD:-}" ]]; then
    grep -iq '^SWG_DATABASE:STRING=POSTGRESQL$' "$SWG_PG_TEST_BUILD/CMakeCache.txt" ||
        { echo "Expected a PostgreSQL CMake build directory" >&2; exit 2; }
    export SWG_INT32_TEST_DSN="$PGDATABASE"
    export SWG_INT32_TEST_USER="${PGUSER:?set PGUSER}"
    export SWG_INT32_TEST_PASSWORD=@libpq
    tests=(int32_db_binding_test int32_cluster_list_test int32_snapshot_send_test)
    cmake --build "$SWG_PG_TEST_BUILD" --target "${tests[@]}" --parallel "${MAKE_JOBS:-2}"
    for test in "${tests[@]}"; do "$SWG_PG_TEST_BUILD/bin/$test"; done
fi
echo 'PostgreSQL integration tests passed'
