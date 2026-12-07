# Game model

Portable C++17 implementation of every DigiADV rule: needs, care, sleep, death,
evolution, jogress, training scoring, battles, items and save serialisation.

It has **no libc and no hardware dependency**: the host tests link against a tiny
shim (`tests/host_shim.cpp`), so the exact code that runs on the ESP32-S3 also
runs on a PC. That is what makes a twelve-hour evolution gate testable in
milliseconds.

```bash
./run_host_tests.sh            # 24 suites, no hardware
HOST_GCC_ROOT=/opt/host-gcc-root ./run_host_tests.sh   # sysroot'd g++
./run_socket_link_test.sh      # link protocol over a real TCP socket
```

Layout:

```
include/digiadv_local.h        LocalState and the model API
include/digiadv_evolutions.h   generated evolution table (do not edit)
include/digiadv_jogress.h      generated jogress table (do not edit)
include/digiadv_species_catalog.h, digiadv_battle_stats.h, digiadv_mode_changes.h
src/digiadv_local.cpp          clocks, care, evolution, training, items, saves
src/digiadv_battle.cpp         battle maths and session state
src/digiadv_link.cpp           link protocol over any byte transport
tests/                         24 suites and the libc-free shim
```

Regenerating the tables is `tools/build_digimon_db.py --emit-header` from the
repository root; `--check-header` proves the committed copies still match the
database, and that is what CI should run.
