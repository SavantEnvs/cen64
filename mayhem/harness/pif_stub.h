// pif_stub.h: a minimal self-written PIF boot ROM (the real one is
// copyrighted). The VR4300 resets to 0xBFC00000 (the PIF ROM); this stub
// jumps straight to cart code at 0xB0001000, the first byte after the
// header + boot-code area that si/cic.c checksums (pif_stub_fill_to() jumps
// elsewhere, e.g. to the 64DD IPL ROM at 0xA6000000).
#ifndef PIF_STUB_H
#define PIF_STUB_H
#include <stdint.h>
#include <string.h>

#define PIF_ROM_SIZE 0x7C0  // size of the real PIF boot ROM image

static void pif_stub_fill_to(uint8_t rom[PIF_ROM_SIZE], uint32_t entry) {
  const uint8_t code[] = {
    0x3C, 0x08, entry >> 24, entry >> 16,  // lui   t0, entry >> 16
    0x35, 0x08, entry >> 8, entry,         // ori   t0, t0, entry & 0xFFFF
    0x01, 0x00, 0x00, 0x08,                // jr    t0
    0x00, 0x00, 0x00, 0x00,                // nop
  };
  memset(rom, 0, PIF_ROM_SIZE);
  memcpy(rom, code, sizeof(code));
}

static void pif_stub_fill(uint8_t rom[PIF_ROM_SIZE]) {
  pif_stub_fill_to(rom, 0xB0001000);
}
#endif
