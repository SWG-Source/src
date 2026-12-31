#!/bin/bash
set -eu
export LD_LIBRARY_PATH=/opt/swg-quic:${LD_LIBRARY_PATH:-}
for file in ca.crt server.crt server.key quic.cfg client.pem; do
    test -s "/certs/$file" || { echo "Missing /certs/$file" >&2; exit 1; }
done
# Preserve the original across restarts. Only the container's writable layer changes.
cfg=/config-templates/servercommon.cfg
if [[ ! -f "$cfg.original" ]]; then cp "$cfg" "$cfg.original"; fi
umask 077
{ cat "$cfg.original"; echo; cat /certs/quic.cfg; } > "$cfg.new"
mv "$cfg.new" "$cfg"
if [[ ! -s chat/var/stationapi/stationchat.db ]]; then
    cp /config-templates/stationchat.db chat/var/stationapi/stationchat.db
fi
exec bash /entrypoint.sh
