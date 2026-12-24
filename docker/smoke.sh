#!/bin/sh
# Manual smoke test, run inside the build image after `make test`.
root=$(mktemp -d)
mkdir -p "$root/usr/share/webconfig"
cp -r schemas "$root/usr/share/webconfig/schemas"
echo SMOKETEST2 >"$root/setup-code"
WEBCONFIG_SETUP_CODE_FILE=$root/setup-code WEBCONFIG_SYSROOT=$root WEBCONFIG_STATIC_DIR=frontend build/daemon/webconfigd >/tmp/d.log 2>&1 &
pid=$!
sleep 1
s=https://127.0.0.1:8443
c="curl -sk -m 10 -b /tmp/jar -c /tmp/jar"
echo "plain:"; curl -s -D- -o /dev/null http://127.0.0.1:8080/x?y=1 | grep -iE 'HTTP|location'
echo "static:"; $c -o /dev/null -w '%{http_code} %{content_type}\n' $s/some/deep/link
echo "anon:"; $c -w ' %{http_code}\n' $s/api/v1/system
$c -w ' %{http_code}\n' -H 'content-type: application/json' -d '{"username":"admin","password":"password123","setup_code":"SMOKETEST2"}' $s/api/v1/auth/first-boot
tok=$($c $s/api/v1/auth/whoami | sed 's/.*"csrf":"\([0-9a-f]*\)".*/\1/')
echo "authed:"; $c -o /dev/null -w '%{http_code}\n' $s/api/v1/system
$c -w ' %{http_code}\n' -X POST $s/api/v1/settings/confirm
$c -w ' %{http_code}\n' -X POST -H "x-csrf-token: $tok" $s/api/v1/settings/confirm
echo "head:"; $c -I $s/api/v1/system | head -3
echo "events:"; timeout 5 $c -N $s/api/v1/events
echo "anon upload (should be refused before the body is sent):"
head -c 20000000 /dev/zero >/tmp/big
curl -sk -m 10 -H 'Expect: 100-continue' -w ' %{http_code} sent=%{size_upload}\n' --data-binary @/tmp/big -X POST $s/api/v1/updates/upload
echo "oversize install:"; $c -w ' %{http_code}\n' --data-binary @/tmp/big -X POST $s/api/v1/updates/install
echo "authed upload:"; echo '{"platform":"zion","version":"2"}' >/dev/null
$c -w ' %{http_code}\n' -H "x-csrf-token: $tok" --data-binary @/tmp/big -X POST "$s/api/v1/updates/upload?name=t"
echo "big json body:"; head -c 300000 /dev/zero | tr '\0' ' ' >/tmp/ws; echo '{"hostname":"big"}' >>/tmp/ws
$c -w ' %{http_code}\n' -X PUT -H "x-csrf-token: $tok" -H 'content-type: application/json' --data-binary @/tmp/ws $s/api/v1/system | head -c 200; echo
echo "after:"; $c -o /dev/null -w '%{http_code}\n' $s/api/v1/system/info
kill $pid; sleep 1
echo "--- log"; tail -15 /tmp/d.log
