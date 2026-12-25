#!/bin/sh
# The real daemon while an update fills the card: requests that only read must
# not wait for the disk, for each other, for the device service or for the log.
# usage: slow_disk_test.sh <webconfigd> <source dir> <fake_istate_server> <slow_disk.so>
set -u
daemon=$1
src=$2
tls=18444
root=$(mktemp -d)
data=$root/pst/webconfig
s=https://127.0.0.1:$tls
failed=0
fail() {
    echo "FAIL: $*"
    failed=1
}
mkdir -p "$data"
echo TESTCODE22 >"$data/setup-code"
FAKE_ISTATE_SLOW=$root/istate-slow $3 >"$root/istate" 2>&1 &
istate=$!
trap 'kill -9 $pid $istate $reader 2>/dev/null; rm -r "$root"' EXIT
pid= reader=
while ! [ -s "$root/istate" ]; do sleep 0.1; done
start() { # <file for the log> <arguments of this script>
    ASAN_OPTIONS=${ASAN_OPTIONS:+$ASAN_OPTIONS:}verify_asan_link_order=0 LD_PRELOAD=$5 \
        SLOW_DISK_DIR=$data SLOW_DISK_ON=$root/slow SLOW_DISK_MS=700 SLOW_DISK_LOG=$root/ops \
        WEBCONFIG_ISTATE_SOCKET=$(head -1 "$root/istate") \
        WEBCONFIG_DATA_DIR=$data WEBCONFIG_SYSROOT=$root WEBCONFIG_STATIC_DIR=$src/frontend \
        WEBCONFIG_PORT=$tls WEBCONFIG_PLAIN_PORT=0 WEBCONFIG_SETUP_CODE_FILE=$data/setup-code \
        "$daemon" >"$1" 2>&1 &
    pid=$!
    for _ in $(seq 100); do
        curl -sk -o /dev/null "$s/" && break
        sleep 0.1
    done
}
json='content-type: application/json'
sign_in() { # <path> <body>
    curl -sk -c "$root/jar" -o /dev/null -H "$json" -d "$2" "$s/api/v1/auth/$1"
    csrf=$(curl -sk -b "$root/jar" "$s/api/v1/auth/whoami" | sed 's/.*"csrf":"\([0-9a-f]*\)".*/\1/')
}
put() { curl -sk -m 60 -b "$root/jar" -H "x-csrf-token: $csrf" -H "$json" -X PUT -d "$2" "$s/api/v1$1"; }
telemetry() {
    put /monitoring/telemetry "{\"enabled\":false,\"server_url\":\"$1\",\"username\":\"\",\"password\":\"\",\"publish_interval_secs\":60,\"include_diagnostics\":false}"
}
# quick <what> <path>: answers 200 within a second.
quick() {
    set -- "$1" $(curl -sk -m 60 -b "$root/jar" -o /dev/null -w '%{http_code} %{time_total}' "$s$2")
    echo "$1: $3 s"
    [ "$2" = 200 ] || fail "$1: status $2"
    awk "BEGIN { exit !($3 < 1) }" || fail "$1 took $3 s"
}
reads() { # <while>
    for path in /api/v1/auth/whoami /api/v1/updates/status /api/v1/settings /api/v1/system \
        /api/v1/network /api/v1/alerts /api/v1/security /api/v1/system/users /; do
        quick "$1: $path" $path
    done
}

start "$root/log" "$@"
sign_in first-boot '{"username":"admin","password":"password1","setup_code":"TESTCODE22"}'
reads "disk idle"

# Reads touch nothing on the slow card.
touch "$root/slow"
reads "disk slow"
# The alert and certificate timers look at these files; no request does.
grep -v -e '/last-boot-reason$' -e '/cert.pem$' -e '/key.pem$' "$root/ops" >"$root/used" 2>/dev/null
[ -s "$root/used" ] && fail "reads used the disk: $(sort "$root/used" | uniq -c)"

# Nor do they wait for a change that is being written.
telemetry http://slow.example >"$root/put" &
change=$!
sleep 0.3
reads "during a change"
kill -0 $change 2>/dev/null || fail "the change was over before the reads"
wait $change
# The change itself is on the disk when it is answered.
grep -q slow.example "$root/put" || fail "the change failed: $(cat "$root/put")"
grep -q '^sync' "$root/ops" || fail "a change was answered without a sync"
rm "$root/slow"
kill -9 $pid
wait $pid 2>/dev/null
start "$root/log" "$@"
sign_in login '{"username":"admin","password":"password1"}'
curl -sk -b "$root/jar" "$s/api/v1/monitoring/telemetry" | grep -q slow.example ||
    fail "the change did not survive a crash"
curl -sk -b "$root/jar" "$s/api/v1/logs/audit" | grep -q monitoring.telemetry.put ||
    fail "the audit entry did not survive a crash"

# Status calls that wait for a slow device service hold up nothing else.
touch "$root/istate-slow"
for _ in 1 2 3; do
    curl -sk -b "$root/jar" -o /dev/null -w '%{time_total}\n' "$s/api/v1/updates/status" >>"$root/waits" &
    waiting="${waiting:-} $!"
done
sleep 0.3
for path in /api/v1/auth/whoami /api/v1/network /api/v1/alerts /; do quick "istate slow: $path" $path; done
wait $waiting
echo "three status calls at once, istate needs 3 s: $(sort -n "$root/waits" | tr '\n' ' ')"
awk '$1 > 4.5 { exit 1 }' "$root/waits" || fail "status calls waited for each other"
rm "$root/istate-slow"

# A log that nobody reads, as when journald waits for the card.
kill -9 $pid
wait $pid 2>/dev/null
mkfifo "$root/fifo"
sleep 1000 <"$root/fifo" &
reader=$!
start "$root/fifo" "$@"
timeout 30 curl -sk -o /dev/null "$s/api/v1/system?[1-1500]" || fail "requests hang when the log is full"
quick "log blocked: whoami" /api/v1/auth/whoami

exit $failed
