#!/bin/sh
# Runs the accuracy test ROMs through the headless runner.
cd "$(dirname "$0")/.." || exit 1
if [ ! -d tests/roms/blargg ]; then
    echo "Test ROMs missing: run  sh tests/fetch_test_roms.sh  first"; exit 1
fi
pass=0; fail=0
for r in tests/roms/blargg/cpu_instrs/individual/*.gb tests/roms/blargg/instr_timing/instr_timing.gb; do
    if ./build/gbrun "$r" 4000 >/dev/null; then pass=$((pass+1)); echo "PASS $(basename "$r")";
    else fail=$((fail+1)); echo "FAIL $(basename "$r")"; fi
done
for t in dmg-acid2.gb cgb-acid2.gbc; do
    ./build/gbrun tests/roms/$t 120 build/${t%%.*}.ppm >/dev/null
    if python3 -I tests/cmp_ref.py build/${t%%.*}.ppm tests/roms/${t%%.*}-ref.png; then
        pass=$((pass+1)); echo "PASS $t"; else fail=$((fail+1)); echo "FAIL $t"; fi
done
echo "$pass passed, $fail failed"
[ $fail -eq 0 ]
