#!/usr/bin/env bash
# mayhem/build.sh: builds cen64 (sanitized) and the fuzz harnesses, plus
# a normally-built cart runner that mayhem/test.sh uses as its oracle.
#
# cen64 is one CMake executable with no library target, so the harnesses link
# CMake's object files for it minus os/posix/main.c (which only holds main()).
set -euo pipefail
[ -n "${SOURCE_DATE_EPOCH:-}" ] || unset SOURCE_DATE_EPOCH

: "${SANITIZER_FLAGS=-fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer}"
: "${DEBUG_FLAGS:=-g -gdwarf-3}"
: "${CC:=clang}" ; : "${CXX:=clang++}" ; : "${LIB_FUZZING_ENGINE:=-fsanitize=fuzzer}"
: "${MAYHEM_JOBS:=$(nproc)}"
: "${COVERAGE_FLAGS=}"
: "${STANDALONE_FUZZ_MAIN:?STANDALONE_FUZZ_MAIN (from the base image) is required}"
export CC CXX

cd "$SRC"
M="$SRC/mayhem"
OUT="$M/out"
mkdir -p "$OUT"

# -msse4 matches CEN64_ARCH_SUPPORT=SSE4.1 (the default, Native, would tie the
# image to the build host's CPU). The build type "Fuzz" is unknown to the
# CMakeLists, so it adds no flags of its own: no -DNDEBUG, the asserts stay.
ARCH_FLAGS="-msse4"
LIBS="-lGL -lopenal -lX11 -lpthread -lm"

cen64_objects() {
  find "$1/CMakeFiles/cen64.dir" -name '*.c.o' ! -path '*/os/posix/main.c.o' | LC_ALL=C sort
}

harness_includes() {
  echo "-I$SRC -I$1 -I$SRC/arch/x86_64 -I$SRC/os/common -I$SRC/os/unix/x86_64 -I$SRC/os/posix -I$SRC/os/x11 -I/usr/include/AL"
}

# 1) cen64 itself, sanitized + coverage-instrumented.
cmake -S "$SRC" -B "$M/build-fuzz" -DCMAKE_BUILD_TYPE=Fuzz \
  -DCEN64_ARCH_SUPPORT=SSE4.1 \
  -DCMAKE_C_FLAGS="$SANITIZER_FLAGS -fsanitize=fuzzer-no-link $DEBUG_FLAGS"
cmake --build "$M/build-fuzz" -j"$MAYHEM_JOBS"

# 2) Harnesses: libFuzzer binary + standalone reproducer each.
mapfile -t OBJS < <(cen64_objects "$M/build-fuzz")
INC=$(harness_includes "$M/build-fuzz")
$CXX $SANITIZER_FLAGS $DEBUG_FLAGS -c "$M/lsan_off.cc" -o "$OUT/lsan_off.o"
$CC $SANITIZER_FLAGS $DEBUG_FLAGS -c "$STANDALONE_FUZZ_MAIN" -o "$OUT/standalone_main.o"
for h in fuzz_cart fuzz_pifrom fuzz_options fuzz_tpak fuzz_dd fuzz_gdb; do
  # shellcheck disable=SC2086
  $CC -std=gnu99 $ARCH_FLAGS $SANITIZER_FLAGS $DEBUG_FLAGS $INC -c "$M/harness/$h.c" -o "$OUT/$h.o"
  # shellcheck disable=SC2086
  $CXX $SANITIZER_FLAGS $DEBUG_FLAGS $LIB_FUZZING_ENGINE "$OUT/$h.o" "${OBJS[@]}" \
    "$OUT/lsan_off.o" $LIBS -o "$OUT/$h"
  # shellcheck disable=SC2086
  $CXX $SANITIZER_FLAGS $DEBUG_FLAGS "$OUT/$h.o" "$OUT/standalone_main.o" "${OBJS[@]}" \
    "$OUT/lsan_off.o" $LIBS -o "$OUT/$h-standalone"
done

# 3) Test oracle: cen64 with its normal flags (RelWithDebInfo), plus the cart
#    driver linked against the standalone main, so test.sh can boot test ROMs.
cmake -S "$SRC" -B "$M/build-test" -DCMAKE_BUILD_TYPE=RelWithDebInfo \
  -DCEN64_ARCH_SUPPORT=SSE4.1 -DCMAKE_C_FLAGS="$COVERAGE_FLAGS"
cmake --build "$M/build-test" -j"$MAYHEM_JOBS"
mapfile -t TOBJS < <(cen64_objects "$M/build-test")
TINC=$(harness_includes "$M/build-test")
# shellcheck disable=SC2086
$CC -std=gnu99 -O2 $ARCH_FLAGS $COVERAGE_FLAGS $TINC "$M/harness/fuzz_cart.c" \
  "$STANDALONE_FUZZ_MAIN" "${TOBJS[@]}" $LIBS $COVERAGE_FLAGS -o "$OUT/cen64_run_cart"
# shellcheck disable=SC2086
$CC -std=gnu99 -O2 $ARCH_FLAGS $COVERAGE_FLAGS $TINC "$M/harness/fuzz_tpak.c" \
  "$STANDALONE_FUZZ_MAIN" "${TOBJS[@]}" $LIBS $COVERAGE_FLAGS -o "$OUT/cen64_run_tpak"
# shellcheck disable=SC2086
$CC -std=gnu99 -O2 $ARCH_FLAGS $COVERAGE_FLAGS $TINC "$M/harness/fuzz_dd.c" \
  "$STANDALONE_FUZZ_MAIN" "${TOBJS[@]}" $LIBS $COVERAGE_FLAGS -o "$OUT/cen64_run_dd"

ls -l "$OUT"/fuzz_cart "$OUT"/fuzz_gdb "$OUT"/fuzz_pifrom "$OUT"/fuzz_options "$OUT"/fuzz_tpak "$OUT"/fuzz_dd "$OUT"/cen64_run_cart "$OUT"/cen64_run_tpak "$OUT"/cen64_run_dd
