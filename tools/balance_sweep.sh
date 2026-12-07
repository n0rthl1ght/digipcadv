#!/usr/bin/env bash
# Build and run the balance probe against the portable model.
#
# It links the same objects the host tests do, so the numbers it prints are the numbers
# the game actually uses. Re-run it after touching any battle coefficient and update the
# "Measured balance" table in the README if the shape changed.
#
#   ./tools/balance_sweep.sh          # full table
#   ./tools/balance_sweep.sh --stage 5
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT/reconstructed"

# Same toolchain selection as run_host_tests.sh: a sysroot'd g++ when HOST_GCC_ROOT is
# set and usable, the system compiler otherwise.
if [ -n "${HOST_GCC_ROOT:-}" ] && [ -x "$HOST_GCC_ROOT/usr/bin/g++-15" ]; then
  CXX="$HOST_GCC_ROOT/usr/bin/g++-15"
  export LD_LIBRARY_PATH="$HOST_GCC_ROOT/usr/lib/x86_64-linux-gnu:$HOST_GCC_ROOT/lib/x86_64-linux-gnu"
  SYSROOT_FLAGS=(--sysroot="$HOST_GCC_ROOT" -nostdinc++
                 -idirafter "$HOST_GCC_ROOT/usr/include"
                 -idirafter "$HOST_GCC_ROOT/usr/include/x86_64-linux-gnu"
                 -isystem "$HOST_GCC_ROOT/usr/include/c++/15"
                 -isystem "$HOST_GCC_ROOT/usr/include/x86_64-linux-gnu/c++/15")
  LINK_FLAGS=(-L"$HOST_GCC_ROOT/usr/lib/gcc/x86_64-linux-gnu/15")
else
  CXX="${CXX:-g++}"
  SYSROOT_FLAGS=()
  LINK_FLAGS=()
fi

FLAGS=(-std=c++17 -fno-stack-protector -fno-exceptions -fno-rtti
       "${SYSROOT_FLAGS[@]}" -Iinclude -O1)

# Rebuild everything: a stale object once made this probe report a nonsense table.
rm -f /tmp/balance_local.o /tmp/balance_battle.o /tmp/balance_link.o \
      /tmp/balance_shim.o /tmp/balance_math.o /tmp/balance_probe.o /tmp/balance_probe
"$CXX" "${FLAGS[@]}" -c src/digiadv_local.cpp -o /tmp/balance_local.o
"$CXX" "${FLAGS[@]}" -c src/digiadv_battle.cpp -o /tmp/balance_battle.o
"$CXX" "${FLAGS[@]}" -c src/digiadv_link.cpp -o /tmp/balance_link.o
"$CXX" "${FLAGS[@]}" -c tests/host_shim.cpp -o /tmp/balance_shim.o
"$CXX" "${FLAGS[@]}" -fno-math-errno -c tests/host_math.cpp -o /tmp/balance_math.o
"$CXX" "${FLAGS[@]}" -c "$ROOT/tools/balance_probe.cpp" -o /tmp/balance_probe.o
"$CXX" -nostdlib -static -o /tmp/balance_probe \
    /tmp/balance_probe.o /tmp/balance_shim.o /tmp/balance_math.o \
    /tmp/balance_local.o /tmp/balance_battle.o /tmp/balance_link.o \
    "${LINK_FLAGS[@]}" -lgcc

/tmp/balance_probe "$@"
