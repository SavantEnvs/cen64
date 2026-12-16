#!/usr/bin/env bash
# mayhem/test.sh: boots self-written test cart ROMs (mayhem/testdata, made by
# mayhem/tools/gen_roms.py) on the normally-built cen64 and checks what the
# guest program prints through the IS Viewer: a string, a computed sum, a
# word read back after a PI cart->RDRAM DMA, a completed SI DMA, and a
# completed Transfer Pak session (mayhem/harness/fuzz_tpak.c's driver cart)
# and 64DD sector reads driven from an IPL ROM (mayhem/harness/fuzz_dd.c).
set -uo pipefail
[ -n "${SOURCE_DATE_EPOCH:-}" ] || unset SOURCE_DATE_EPOCH
: "${SRC:=/mayhem}"
cd "$SRC"

emit_ctrf() {
  local tool="$1" passed="$2" failed="$3" skipped="${4:-0}" pending="${5:-0}" other="${6:-0}"
  local tests=$(( passed + failed + skipped + pending + other ))
  cat > "${CTRF_REPORT:-$SRC/ctrf-report.json}" <<JSON
{
  "results": {
    "tool": { "name": "$tool" },
    "summary": {
      "tests": $tests,
      "passed": $passed,
      "failed": $failed,
      "pending": $pending,
      "skipped": $skipped,
      "other": $other
    }
  }
}
JSON
  printf 'CTRF {"results":{"tool":{"name":"%s"},"summary":{"tests":%d,"passed":%d,"failed":%d,"pending":%d,"skipped":%d,"other":%d}}}\n' \
    "$tool" "$tests" "$passed" "$failed" "$pending" "$skipped" "$other"
  [ "$failed" -eq 0 ]
}

RUN="$SRC/mayhem/out/cen64_run_cart"
if [ ! -x "$RUN" ]; then
  echo "missing $RUN: run mayhem/build.sh first" >&2
  emit_ctrf "cen64-rom-tests" 0 1
  exit 1
fi

passed=0; failed=0
check() {  # check <rom> <expected line> [runner]
  local out
  out=$(timeout 120 "${3:-$RUN}" "$SRC/mayhem/testdata/$1" 2>&1)
  if grep -qxF -- "$2" <<<"$out"; then
    echo "PASS $1: $2"; passed=$((passed + 1))
  else
    echo "FAIL $1: expected '$2', got:"; echo "$out" | tail -5; failed=$((failed + 1))
  fi
}

check hello.z64  "HELLO CEN64"
check sum.z64    "SUM=000013BA"
check pi_dma.z64 "PI=80371240"
check si_dma.z64 "SI OK"
# Saves picked from the cart database: 4 kbit EEPROM (PIF) and SRAM (PI DMA).
check save_clb.z64 "SAVE OK"
check save_cfz.z64 "SAVE OK"
# Transfer pak: the driver cart runs a joybus session against this GB ROM.
check gb_13.gb   "TPAK DONE" "$SRC/mayhem/out/cen64_run_tpak"
# 64DD: an IPL program seeks and reads sectors through the DD ASIC.
check dd_ipl.n64 "DD OK"     "$SRC/mayhem/out/cen64_run_dd"

emit_ctrf "cen64-rom-tests" "$passed" "$failed"
