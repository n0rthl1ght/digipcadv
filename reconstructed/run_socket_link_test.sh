#!/usr/bin/env bash
# Runs the link protocol over real TCP sockets through the relay.
#
# Separate from run_host_tests.sh on purpose: those suites are libc-free static
# binaries, and this one needs sockets, so it uses the same sysroot toolchain but
# links against libc.
set -euo pipefail

# Same toolchain selection as run_host_tests.sh: HOST_GCC_ROOT for a sysroot'd
# g++, otherwise the system g++.
if [ -n "${HOST_GCC_ROOT:-}" ] && [ -x "$HOST_GCC_ROOT/usr/bin/g++-15" ]; then
  ROOT="$HOST_GCC_ROOT"
  CXX="$ROOT/usr/bin/g++-15"
  export LD_LIBRARY_PATH="$ROOT/usr/lib/x86_64-linux-gnu:$ROOT/lib/x86_64-linux-gnu"
else
  ROOT=""
  CXX="${CXX:-g++}"
fi
if [ -n "$ROOT" ]; then
  SYSROOT_FLAGS=(--sysroot="$ROOT" -nostdinc++
                 -idirafter "$ROOT/usr/include"
                 -idirafter "$ROOT/usr/include/x86_64-linux-gnu"
                 -isystem "$ROOT/usr/include/c++/15"
                 -isystem "$ROOT/usr/include/x86_64-linux-gnu/c++/15")
  LINK_FLAGS=(-L"$ROOT/usr/lib/gcc/x86_64-linux-gnu/15")
else
  SYSROOT_FLAGS=()
  LINK_FLAGS=()
fi
PORT=${PORT:-50161}
cd "$(dirname "$0")"

FLAGS=(
  -std=c++17
  -fno-stack-protector
  -fno-exceptions
  -fno-rtti
  -nostdinc++
  "${SYSROOT_FLAGS[@]}"
  -Iinclude
  -O1
  -static
  -L"$ROOT/usr/lib/gcc/x86_64-linux-gnu/15"
)

rm -f /tmp/socket_link_test
"$CXX" "${FLAGS[@]}" -nostdlib++ -fno-math-errno tests/socket_link_test.cpp tests/host_math.cpp \
    src/digiadv_link.cpp src/digiadv_battle.cpp src/digiadv_local.cpp \
    -o /tmp/socket_link_test "${LINK_FLAGS[@]}" -lgcc

python3 ../tools/link_relay.py --bind 127.0.0.1 --port "$PORT" >/tmp/link_relay_test.log 2>&1 &
RELAY=$!
trap 'kill $RELAY 2>/dev/null || true' EXIT

# Wait for the relay's own line rather than probing the port: a probe would be
# paired as the first client and the two real ones would talk to it instead.
for _ in $(seq 1 100); do
  if grep -q "relay listening" /tmp/link_relay_test.log 2>/dev/null; then break; fi
  sleep 0.1
done

if ! grep -q "relay listening" /tmp/link_relay_test.log 2>/dev/null; then
  echo "relay did not start"
  cat /tmp/link_relay_test.log
  exit 1
fi

/tmp/socket_link_test 127.0.0.1 "$PORT"
