#!/bin/bash
set -euo pipefail
umask 077
issue() {
    local name=$1 subject=$2 usage=$3 dest=$4
    if [[ -s "$dest.crt" ]] && openssl x509 -in "$dest.crt" -checkend 86400 -noout >/dev/null; then return; fi
    if [[ ! -e "$name-ca.key" && ! -e "$name-ca.crt" ]]; then
        openssl req -x509 -newkey rsa:3072 -nodes -days 180 -subj "/CN=SWG development $name" -addext basicConstraints=critical,CA:TRUE -keyout "$name-ca.key" -out "$name-ca.crt" 2>/dev/null
    fi
    openssl x509 -in "$name-ca.crt" -checkend 691200 -noout
    openssl req -newkey rsa:2048 -nodes -subj "/CN=$subject" -keyout "$dest.key" -out "$name.csr" 2>/dev/null
    printf 'subjectAltName=DNS:%s\nextendedKeyUsage=%s\nbasicConstraints=critical,CA:FALSE\n' "$subject" "$usage" >"$name.ext"
    openssl x509 -req -in "$name.csr" -CA "$name-ca.crt" -CAkey "$name-ca.key" -CAcreateserial -days 7 -extfile "$name.ext" -out "$dest.crt"
    openssl verify -CAfile "$name-ca.crt" "$dest.crt"
}
case "${1:-}" in
    world)
        issue game swg-test.invalid serverAuth private/server
        issue client world-test clientAuth private/client
        cat private/client.crt private/client.key >private/client.pem ;;
    gateway)
        issue gateway accounts-gateway serverAuth tls/gateway
        chown 101:101 tls/gateway.crt tls/gateway.key
        chmod 644 tls/api-ca.crt tls/client-ca.crt ;;
    *) exit 2 ;;
esac
