#!/bin/sh
# Inside the build image: configure and build, printing only problems.
dir=${1:-build}
[ $# -gt 0 ] && shift
cmake -S . -B "$dir" -G Ninja -DCMAKE_BUILD_TYPE=Debug "$@" >/tmp/cfg.log 2>&1 || { tail -30 /tmp/cfg.log; exit 1; }
cmake --build "$dir" -- -k 0 >/tmp/build.log 2>&1 || { grep -E "error|Error" /tmp/build.log | head -40; exit 1; }
echo BUILD OK
