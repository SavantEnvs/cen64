// fuzz_pifrom.c: the input is the PIF boot ROM image, the first positional
// argument of `cen64 <pifrom> [cart] -headless`, run with no cart inserted.
// cen64 executes it from reset at 0xBFC00000, so it drives the VR4300 and
// every MMIO device directly. cen64 only warns about an unknown PIF ROM
// (load_roms()'s refusal is `#if 0`-ed out), so any image boots.
#include "cen64_machine.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
  // open_rom_file() cannot map an empty file; cen64 exits on that.
  if (size == 0)
    return -1;
  cen64_fuzz_run(data, size, NULL, 0, 1, NULL);
  return 0;
}
