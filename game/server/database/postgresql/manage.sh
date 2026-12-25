#!/usr/bin/env bash
# The endpoint and credentials come from libpq. Each action is one transaction.
set -euo pipefail
: "${PGDATABASE:?set PGDATABASE to a dedicated game database}"
action=${1:-check}
case "$action" in
    initialize|boot|update|refresh|templates)
        [[ -s "${2:-}" ]] || { echo "Missing compiled template list" >&2; exit 1; }
        template_file=$(realpath "$2")
        # Never execute a legacy delete-only file, or a partial COPY stream.
        [[ $(tail -n 1 "$template_file") =~ ^\\set\ swg_expected_rows\ [1-9][0-9]*$ ]] ||
            { echo "Incomplete template list. Regenerate with ant process_templates." >&2; exit 1; }
        ;;
esac
cd "$(dirname "$0")"
psql_args=(-X -w -q -1 -v ON_ERROR_STOP=1 -v "action=$action"
    -v "cluster=${SWG_CLUSTER:-swg}" -v "address=${SWG_ADDRESS:-127.0.0.1}"
    -v "account_limit=${SWG_ACCOUNT_LIMIT:-10}" -v "cluster_limit=${SWG_CLUSTER_LIMIT:-250}"
    -v "slots=${SWG_SLOTS:-10}" -v "major=${SWG_PG_MAJOR:-0}" -f guard.sql -f preflight.sql)
case "$action" in
    install|initialize|boot|upgrade|update)
        generated=$(mktemp)
        trap 'rm -f "$generated"' EXIT
        python3 generate_objects.py --with-upgrade > "$generated"
        psql_args+=(-f install.sql -f "$generated" -f configure.sql)
        ;;
    preflight|check|refresh|templates) ;;
    cluster|limits) psql_args+=(-f configure.sql) ;;
    *) echo "Usage: $0 {preflight|check|install|initialize|boot|upgrade|update|refresh|templates|cluster|limits} [templates.sql]" >&2; exit 2 ;;
esac
if [[ -n ${template_file:-} ]]; then
    psql_args+=(-v "template_file=$template_file" -f load_templates.sql)
fi
psql "${psql_args[@]}"
