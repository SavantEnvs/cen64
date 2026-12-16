// fuzz_cart.c: the input is an N64 cart ROM image, as given to
// `cen64 <pifrom> <cart> -headless -is-viewer`. The machine boots from a
// fixed stub PIF ROM that jumps into the cart, so the cart's code drives the
// VR4300, RSP, RDP and the PI/SI/VI/AI MMIO (cart DMA, SRAM/FlashRAM saves
// chosen from the cart database, the IS Viewer, PIF commands).
#include "cen64_machine.h"
#include "pif_stub.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
  static uint8_t pif[PIF_ROM_SIZE];
  static int ready;

  // si_init() -> get_cic_seed() reads the cart's boot code at 0x40..0x1000
  // with no length check: a cart ROM is at least its header + boot code.
  if (size < 0x1000)
    return -1;
  if (!ready) {
    pif_stub_fill(pif);
    ready = 1;
  }
  cen64_fuzz_run(pif, sizeof(pif), data, size, 1, NULL);
  return 0;
}
