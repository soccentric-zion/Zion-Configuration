#!/bin/sh
# The real daemon over real sockets: what the port that is not TLS does.
# usage: transport_test.sh <webconfigd> <source dir>
set -u
daemon=$1
src=$2
tls=18443
plain=18080
root=$(mktemp -d)
failed=0
fail() {
    echo "FAIL: $*"
    failed=1
}
# expect <what> <wanted> <got>
expect() { [ "$2" = "$3" ] || fail "$1: wanted '$2', got '$3'"; }

echo TESTCODE22 >"$root/setup-code"
data=$root/pst/webconfig
mkdir -p "$data/certs"
echo old >"$data/certs/old.pem" # from a version that left files readable
chmod 755 "$data" "$data/certs"
chmod 644 "$data/certs/old.pem"
start() {
    WEBCONFIG_DATA_DIR=$data WEBCONFIG_SYSROOT=$root WEBCONFIG_STATIC_DIR=$src/frontend WEBCONFIG_PORT=$tls \
    WEBCONFIG_PLAIN_PORT=$plain WEBCONFIG_SETUP_CODE_FILE=$root/setup-code \
    WEBCONFIG_HOSTNAME=zion-test "$daemon" >>"$root/log" 2>&1 &
    pid=$!
    for _ in $(seq 100); do
        curl -sk -o /dev/null "https://127.0.0.1:$tls/" && break
        sleep 0.1
    done
}
stop() {
    kill $pid 2>/dev/null
    wait $pid 2>/dev/null
}
start
trap stop EXIT

p=http://127.0.0.1:$plain
for method in GET HEAD POST PUT DELETE PATCH OPTIONS; do
    for path in / /index.html /core/app.js /api/v1/auth/login /api/v1/auth/first-boot \
        /api/v1/system '/x?next=//evil.example'; do
        body=
        case $method in POST | PUT | PATCH) body='{"username":"admin","password":"password1"}' ;; esac
        head=
        [ $method = HEAD ] && head=-I
        curl -s $head -m 5 -D "$root/h" -o "$root/b" -X $method ${body:+--data "$body"} "$p$path"
        expect "$method $path status" 308 "$(sed -n '1s/^HTTP[^ ]* \([0-9]*\).*/\1/p' "$root/h")"
        expect "$method $path location" "https://127.0.0.1:$tls$path" \
            "$(tr -d '\r' <"$root/h" | sed -n 's/^location: //p')"
        [ $method != HEAD ] && [ -s "$root/b" ] && fail "$method $path has a body"
        grep -qiE '^(strict-transport-security|set-cookie):' "$root/h" && fail "$method $path headers"
    done
done
location() { curl -s -m 5 -o /dev/null -w '%{redirect_url}' "$@"; }
expect "name kept" "https://zion.local:$tls/a" "$(location -H 'Host: zion.local' "$p/a")"
expect "hostile host" "https://127.0.0.1:$tls/a" "$(location -H 'Host: x@evil.example' "$p/a")"
expect "no host" "https://127.0.0.1:$tls/a" "$(location -0 -H 'Host:' "$p/a")"

s=https://127.0.0.1:$tls
curl -sk -D "$root/h" -o /dev/null -H 'content-type: application/json' \
    -d '{"username":"admin","password":"password1","setup_code":"TESTCODE22"}' "$s/api/v1/auth/first-boot"
grep -qi '^set-cookie: id=.*secure' "$root/h" || fail "first-boot cookie is not Secure"
grep -qi '^strict-transport-security:' "$root/h" || fail "no HSTS over TLS"

# Everything lives in the data directory, is private, and survives a restart.
[ -f "$data/config.db" ] || fail "config.db is not in WEBCONFIG_DATA_DIR"
cert=$(cat "$data/cert.pem")
open=$(find "$data" ! -type l -perm /077)
[ -z "$open" ] || fail "readable by others: $open"
stop
start
expect "certificate kept" "$cert" "$(cat "$data/cert.pem")"
expect "account kept" 200 "$(curl -sk -o /dev/null -w '%{http_code}' -H 'content-type: application/json' \
    -d '{"username":"admin","password":"password1"}' "$s/api/v1/auth/login")"
curl -s --cacert "$data/cert.pem" --resolve "zion-test.local:$tls:127.0.0.1" -o /dev/null \
    "https://zion-test.local:$tls/" || fail "certificate does not verify for its own name"
curl -s --cacert "$data/cert.pem" -o /dev/null "$s/" || fail "certificate does not verify by address"

[ $failed = 0 ] || tail -20 "$root/log"
exit $failed
