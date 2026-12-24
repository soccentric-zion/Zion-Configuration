#!/bin/sh
# Compare istate/proto with Zion-Instrumentation, which owns the files.
#   check-protos.sh          fail when a copy differs
#   check-protos.sh --sync   take the current files
# The source is PROTO_SOURCE: a directory or a base URL.
set -eu
cd "$(dirname "$0")/../istate/proto"
source=${PROTO_SOURCE:-https://raw.githubusercontent.com/soccentric-zion/Zion-Instrumentation/master/proto}
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
for f in *.proto; do
    case $source in
        http*) curl -fsSL --max-time 30 -o "$tmp/$f" "$source/$f" ;;
        *) cp "$source/$f" "$tmp/$f" ;;
    esac || { echo "check-protos: cannot read $source/$f" >&2; exit 2; }
done
if [ "${1:-}" = --sync ]; then
    cp "$tmp"/*.proto .
    sha256sum ./*.proto | sed 's# \./# #' >SHA256SUMS
    exit 0
fi
status=0
for f in *.proto; do
    cmp -s "$f" "$tmp/$f" || { echo "istate/proto/$f differs from $source/$f (run: make sync-protos)" >&2; status=1; }
done
exit $status
