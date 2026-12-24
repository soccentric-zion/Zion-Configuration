#!/bin/sh
# The real daemon over real sockets: what the port that is not TLS does.
# usage: transport_test.sh <webconfigd> <source dir> <fake_istate_server>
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
$3 >"$root/istate" 2>&1 &
istate=$!
trap 'stop; kill $istate' EXIT
while ! [ -s "$root/istate" ]; do sleep 0.1; done
WEBCONFIG_ISTATE_SOCKET=$(head -1 "$root/istate")
export WEBCONFIG_ISTATE_SOCKET
start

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
grep -qi '^strict-transport-security:' "$root/h" && fail "HSTS would send browsers to port 443"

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

# An update package passes through without being stored or held in memory.
curl -sk -c "$root/jar" -o /dev/null -H 'content-type: application/json' \
    -d '{"username":"admin","password":"password1"}' "$s/api/v1/auth/login"
csrf=$(curl -sk -b "$root/jar" "$s/api/v1/auth/whoami" | sed 's/.*"csrf":"\([0-9a-f]*\)".*/\1/')
piece=524288
count=80
id=$(curl -sk -b "$root/jar" -H "x-csrf-token: $csrf" -H 'content-type: application/json' \
    -d "{\"filename\":\"os.swu\",\"size_bytes\":$((piece * count))}" "$s/api/v1/updates/upload" |
    sed 's/.*"upload_id":"\([0-9a-f]*\)".*/\1/')
head -c $piece /dev/urandom >"$root/piece"
rss() { sed -n 's/^VmRSS:[^0-9]*\([0-9]*\).*/\1/p' /proc/$pid/status; }
before=$(rss)
i=0
while [ $i -lt $count ]; do
    code=$(curl -sk -b "$root/jar" -H "x-csrf-token: $csrf" -o "$root/b" -w '%{http_code}' -T "$root/piece" \
        "$s/api/v1/updates/upload/$id?offset=$((i * piece))")
    [ "$code" = 200 ] || { fail "piece $i: $code $(cat "$root/b")"; break; }
    i=$((i + 1))
done
grown=$(($(rss) - before))
echo "memory: $before kB before the upload, $grown kB more after 40 MB"
case $daemon in *asan*) ;; *) [ $grown -lt 12000 ] || fail "the upload is held in memory" ;; esac
[ -z "$(find "$data" -type f -size +100k ! -name 'config.db*')" ] || fail "the upload is stored"
for _ in $(seq 50); do
    state=$(curl -sk -b "$root/jar" "$s/api/v1/updates/upload/$id")
    case $state in *'"done"'* | *'"failed"'*) break ;; esac
    sleep 0.1
done
case $state in *'"state":"done"'*) ;; *) fail "upload ended with: $state" ;; esac

[ $failed = 0 ] || tail -20 "$root/log"
exit $failed
