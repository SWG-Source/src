#!/bin/bash
# Private development CA only. Keep the authority directory off the game host.
set -euo pipefail
umask 077
cd /credentials
mkdir -p authority game api
exec 9>authority/renew.lock
flock -n 9 || exit 1
d=$(mktemp -d)
trap 'rm -f "$d/server.key" "$d/request" "$d/ext" "$d/server.crt"; rmdir "$d"' EXIT
chown 1654:1654 api
chmod 700 authority game api
if [[ ! -e authority/ca.key && ! -e authority/ca.crt ]]; then
    openssl req -x509 -newkey rsa:3072 -nodes -days 730 -subj /CN=SWG-local-development -addext basicConstraints=critical,CA:TRUE -keyout authority/ca.key -out authority/ca.crt 2>/dev/null
fi
openssl x509 -in authority/ca.crt -checkend 8035200 -noout >/dev/null || { echo "Rotate the local CA and redistribute trust first."; exit 1; }
for name in api game; do
    host=accounts-api
    [[ $name != game ]] || host=localhost
    if [[ -e "$name/server.key" && -e "$name/server.crt" ]] &&
        openssl x509 -in "$name/server.crt" -checkend "${RENEW_WINDOW_SECONDS:-2592000}" -noout >/dev/null &&
        openssl verify -verify_hostname "$host" -CAfile authority/ca.crt "$name/server.crt" >/dev/null; then continue; fi
    openssl req -newkey rsa:2048 -nodes -subj "/CN=$host" -keyout "$d/server.key" -out "$d/request" 2>/dev/null
    printf 'subjectAltName=DNS:%s\nextendedKeyUsage=serverAuth\nbasicConstraints=critical,CA:FALSE\n' "$host" >"$d/ext"
    openssl x509 -req -in "$d/request" -CA authority/ca.crt -CAkey authority/ca.key -CAcreateserial -days 90 -extfile "$d/ext" -out "$d/server.crt"
    openssl verify -verify_hostname "$host" -CAfile authority/ca.crt "$d/server.crt"
    owner=0
    [[ $name != api ]] || owner=1654
    for file in server.key server.crt; do
        install -m 0600 -o "$owner" -g "$owner" "$d/$file" "$name/.$file.next"
        mv -f "$name/.$file.next" "$name/$file"
    done
    echo "Renewed $name. Restart its listener to load the certificate."
done
cp authority/ca.crt game/ca.crt
