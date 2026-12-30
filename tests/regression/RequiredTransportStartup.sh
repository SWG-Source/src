#!/bin/bash
# Run inside a network-disabled build container from exe/linux.
set -eu
ulimit -c 0
umask 077
work=$(mktemp -d)
trap 'rm -f "$work"/{required.cfg,LoginServer.log,ConnectionServer.log}; rmdir "$work"' EXIT
cat > "$work/required.cfg" <<EOF
[AccountService]
enabled=true
authenticationMode=required
endpoint=https://accounts.invalid
galaxy=fixture
apiKey=$(openssl rand -hex 32)
EOF
for server in LoginServer ConnectionServer; do
    result=0
    timeout -k 1s 8s "./bin/$server" -- "@$work/required.cfg" > "$work/$server.log" 2>&1 || result=$?
    if [ "$result" != 1 ] || ! grep -q 'transport must match' "$work/$server.log"; then
        echo "$server did not report a missing transport (status $result)" >&2
        grep -Ei 'fatal|error|invalid|transport' "$work/$server.log" | head -5 >&2 || true
        exit 1
    fi
    echo "PASS $server refused startup without a player transport (status $result)"
done
