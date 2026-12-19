#!/usr/bin/env bash
# PGHOST, PGPORT, PGDATABASE, PGUSER and authentication come from libpq.
# Both Ant and Docker call this entry point. Every operation is atomic.
set -euo pipefail
if [[ "${1:-install}" == boot || "${1:-install}" == templates ]]; then
    [[ -s "${2:-}" ]] || { echo "Missing compiled template list" >&2; exit 1; }
    template_file=$(realpath "$2")
fi
cd "$(dirname "$0")"
: "${PGDATABASE:?set PGDATABASE to a dedicated game database}"
action=${1:-install}
psql_args=(-X -w -q -1 -v ON_ERROR_STOP=1 -v fresh=false
    -v "cluster=${SWG_CLUSTER:-swg}" -v "address=${SWG_ADDRESS:-127.0.0.1}"
    -v "account_limit=${SWG_ACCOUNT_LIMIT:-10}" -v "cluster_limit=${SWG_CLUSTER_LIMIT:-250}"
    -v "slots=${SWG_SLOTS:-10}" -v "action=$action")
case "$action" in
    install|boot)
        generated=$(mktemp)
        trap 'rm -f "$generated"' EXIT
        python3 generate_objects.py > "$generated"
        psql_args+=(-f install.sql -f "$generated" -f configure.sql)
        ;;
    check|templates) psql_args+=(-f guard.sql -f check.sql) ;;
    cluster|limits) psql_args+=(-f guard.sql -f check.sql -f configure.sql) ;;
    *) echo "Usage: $0 [install|boot|templates|check|cluster|limits] [templates.sql]" >&2; exit 2 ;;
esac
if [[ "$action" == boot || "$action" == templates ]]; then
    psql_args+=(-v "template_file=$template_file" -f load_templates.sql)
fi
psql "${psql_args[@]}"
