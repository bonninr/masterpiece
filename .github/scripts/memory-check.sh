#!/bin/bash
# memory-check.sh build|suite|loading|random address|thread [seed]
step=$1; kind=$2; seed=${3:-1}; B=$PWD/build/check; T=$PWD/mp_tests; export OUT=$PWD/out T kind; mkdir -p "$OUT"

if [ "$step" = build ]; then
  grep -m1 "model name" /proc/cpuinfo; grep -qw avx2 /proc/cpuinfo && echo "avx2: yes" || echo "avx2: no"; nproc; free -g | head -2; gcc --version | head -1
  A=(-G Ninja -DCMAKE_BUILD_TYPE=Release -DMP_ENABLE_LTO=OFF -DMP_BUILD_STANDALONE=OFF -DMP_BUILD_PLUGIN=OFF -DMP_BUILD_TESTS=ON -DMP_ENABLE_SCORE=OFF
     "-DCMAKE_CXX_FLAGS_RELEASE=-O1 -g1 -DNDEBUG" "-DCMAKE_C_FLAGS_RELEASE=-O1 -g1 -DNDEBUG")
  if [ "$kind" = address ]; then
    A+=(-DMP_BUILD_ASAN=ON)
  else
    # The checker does not know the call that a timed wait makes by default.
    printf '#pragma once\n#ifdef __cplusplus\n#include <bits/c++config.h>\n#undef _GLIBCXX_USE_PTHREAD_COND_CLOCKWAIT\n#endif\n' > "$PWD/waits.h"
    A+=("-DCMAKE_CXX_FLAGS=-fsanitize=thread -fno-pie -include $PWD/waits.h" "-DCMAKE_C_FLAGS=-fsanitize=thread -fno-pie"
        "-DCMAKE_EXE_LINKER_FLAGS=-fsanitize=thread -no-pie" -DCMAKE_POSITION_INDEPENDENT_CODE=OFF)
  fi
  cmake -S . -B "$B" "${A[@]}" > configure.log 2>&1 || { tail -40 configure.log; exit 1; }
  ninja -C "$B" mp_tests > compile.log 2>&1 || { grep -E "error|FAILED|Killed" compile.log | sort -u | head -30; exit 1; }
  cp "$(find "$B" -type f -name mp_tests | head -1)" "$T"; ls -la "$T"; tar czf program.tar.gz mp_tests; ls -la program.tar.gz; rm -rf "$B"; df -h . | tail -1
  exit 0
fi

[ -f "$T" ] || tar xzf program.tar.gz
# one <name> <seconds> <seed> <arguments>: the test program in a home of its own, at fixed addresses, as the thread checker needs them.
one() {
  n=$1; s=$2; d=$3; shift 3; h=$(mktemp -d); mkdir -p "$h/t"; t0=$SECONDS
  (cd tests && HOME=$h TMPDIR=$h/t MP_FUZZ_SECONDS=$s MP_FUZZ_SEED=$d ASAN_OPTIONS=detect_leaks=0 UBSAN_OPTIONS=print_stacktrace=1 \
    TSAN_OPTIONS="halt_on_error=0 second_deadlock_stack=1 history_size=4 memory_limit_mb=6000" timeout $((s > 0 ? s + 900 : 2700)) xvfb-run -a setarch "$(uname -m)" -R "$T" "$@") > "$OUT/$n.txt" 2>&1
  e=$?; rm -rf "$h"
  echo "$n: exit $e, $((SECONDS-t0)) s, $(grep -aE ' run, ' "$OUT/$n.txt" | tail -1 | tr -s ' '), address $(grep -ac 'ERROR: AddressSanitizer' "$OUT/$n.txt"), undefined $(grep -ac 'runtime error' "$OUT/$n.txt"), thread $(grep -ac 'WARNING: ThreadSanitizer' "$OUT/$n.txt")"
}
export -f one
if [ "$step" = suite ]; then
  for p in $(seq 40); do echo "part-$p 0 1 --no-perf --part $p/40"; done | xargs -P 4 -L 1 bash -c 'one "$@"' _
elif [ "$step" = loading ]; then
  for g in functional.load functional.samples functional.cache functional.ui functional.voice functional.grandorgue functional.playing functional.odf; do echo "$g 0 1 --no-perf --only $g"; done | xargs -P 4 -L 1 bash -c 'one "$@"' _
else
  (while sleep 10; do free -m | awk -v t=$SECONDS '/^Mem/{if($7<4000) print "memory left: " $7 " MB at " t " s"}'; done) &
  watch=$!
  for g in ${TESTS:-play loading settings windows cache}; do echo "$g-$seed 300 $seed --only functional.fuzz.$g"; done | xargs -P 1 -L 1 bash -c 'one "$@"' _
fi
[ -n "$watch" ] && kill $watch 2>/dev/null
echo "=== failed tests"; grep -ahA2 '^\[FAIL' "$OUT"/*.txt | cut -c1-400 | head -60
echo "=== reports"; grep -ahE 'runtime error|SUMMARY: ' "$OUT"/*.txt | sed 's/^==[0-9]*==//' | sort | uniq -c | sort -rn | cut -c1-300 | head -60
grep -aqE 'runtime error|SUMMARY: |^\[FAIL' "$OUT"/*.txt && exit 1; exit 0
