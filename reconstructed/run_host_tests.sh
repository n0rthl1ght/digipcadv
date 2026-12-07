#!/usr/bin/env bash
# Host test runner for the DigiADV model.
#
# The toolchain is a sysroot'd g++ (the box has no multilib libstdc++), so the
# include and library paths are explicit. Written as a script because inline
# one-liners kept getting mangled and once produced a FALSE GREEN: the compile
# failed, the suites linked against stale objects and still reported exit=0.
set -euo pipefail

# Two toolchains are supported:
#   * HOST_GCC_ROOT=<dir> -- a sysroot'd g++ (see docs/building.md). Needed on
#     machines without a multilib libstdc++, which is what this project was
#     developed on;
#   * a normal system g++ otherwise.
if [ -n "${HOST_GCC_ROOT:-}" ] && [ -x "$HOST_GCC_ROOT/usr/bin/g++-15" ]; then
  ROOT="$HOST_GCC_ROOT"
  CXX="$ROOT/usr/bin/g++-15"
  export LD_LIBRARY_PATH="$ROOT/usr/lib/x86_64-linux-gnu:$ROOT/lib/x86_64-linux-gnu"
  SYSROOT_FLAGS=(--sysroot="$ROOT" -nostdinc++
                 -idirafter "$ROOT/usr/include"
                 -idirafter "$ROOT/usr/include/x86_64-linux-gnu"
                 -isystem "$ROOT/usr/include/c++/15"
                 -isystem "$ROOT/usr/include/x86_64-linux-gnu/c++/15")
else
  ROOT=""
  CXX="${CXX:-g++}"
  SYSROOT_FLAGS=()
fi
# libgcc lives beside the sysroot compiler; a system g++ finds its own.
if [ -n "$ROOT" ]; then
  LINK_FLAGS=(-L"$ROOT/usr/lib/gcc/x86_64-linux-gnu/15")
else
  LINK_FLAGS=()
fi

cd "$(dirname "$0")"

FLAGS=(
  -std=c++17
  -fno-stack-protector
  -fno-exceptions
  -fno-rtti
  "${SYSROOT_FLAGS[@]}"
  -Iinclude
  -O1
)

# Always rebuild from scratch: a stale object is indistinguishable from a pass.
rm -f /tmp/local.o /tmp/battle.o /tmp/link.o /tmp/host_shim.o /tmp/host_math.o
rm -f /tmp/*_test.o /tmp/home_walk_test /tmp/training_play_test /tmp/training_failure_test \
      /tmp/training_settlement_test /tmp/evolution_test /tmp/mode_change_test \
      /tmp/battle_test /tmp/battle_session_test /tmp/egg_test /tmp/jogress_test /tmp/needs_test /tmp/save_test /tmp/simulation_test /tmp/sleep_test /tmp/link_test /tmp/flow_test /tmp/lifecycle_test /tmp/playthrough_test /tmp/branch_conditions_test /tmp/battle_command_test /tmp/battle_playthrough_test /tmp/opponent_mix_test /tmp/invariant_sweep_test

"$CXX" "${FLAGS[@]}" -c src/digiadv_local.cpp -o /tmp/local.o
"$CXX" "${FLAGS[@]}" -c src/digiadv_battle.cpp -o /tmp/battle.o
"$CXX" "${FLAGS[@]}" -c src/digiadv_link.cpp -o /tmp/link.o
"$CXX" "${FLAGS[@]}" -c tests/host_shim.cpp -o /tmp/host_shim.o
"$CXX" "${FLAGS[@]}" -fno-math-errno -c tests/host_math.cpp -o /tmp/host_math.o

for t in home_walk_test training_play_test training_failure_test training_settlement_test \
         evolution_test mode_change_test battle_test battle_session_test egg_test jogress_test needs_test save_test simulation_test sleep_test link_test flow_test lifecycle_test playthrough_test branch_conditions_test battle_command_test battle_playthrough_test opponent_mix_test invariant_sweep_test; do
  "$CXX" "${FLAGS[@]}" -c "tests/$t.cpp" -o "/tmp/$t.o"
  "$CXX" -nostdlib -static -o "/tmp/$t" "/tmp/$t.o" /tmp/host_shim.o /tmp/host_math.o /tmp/local.o /tmp/battle.o /tmp/link.o \
      "${LINK_FLAGS[@]}" -lgcc
  if /tmp/$t; then
    echo "$t ok"
  else
    echo "$t FAILED (exit $?)"
    exit 1
  fi
done

# Two checks that existed but were never run: one is pure compile-time asserts over
# the training rules table, the other is a standalone program for the original
# session maths. A test nobody executes is not coverage, so both are gated here.
"$CXX" "${FLAGS[@]}" -c tests/training_rules_test.cpp -o /tmp/training_rules.o
echo "training_rules_test ok (compile-time assertions)"

"$CXX" "${FLAGS[@]}" -static -o /tmp/training_session_test tests/training_session_test.cpp \
    "${LINK_FLAGS[@]}" -lgcc
if /tmp/training_session_test; then
  echo "training_session_test ok"
else
  echo "training_session_test FAILED (exit $?)"
  exit 1
fi

echo "all suites passed"
