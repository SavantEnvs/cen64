// cen64_machine.h: shared driver for the cen64 fuzz harnesses.
//
// Does what cen64_main() (cen64.c) does for a headless run -- map the ROM
// files with open_rom_file(), pick the save type from the cart database,
// open the IS Viewer, allocate and device_create() the machine -- and then
// cycles the device a bounded number of times exactly like device_spin()
// (device/device.c), after the vr4300_cp1_init()/rsp_late_init() calls that
// device_run() makes. cen64's own headless run stops the device before it
// executes anything (run_device() clears device->running at once), so the
// loop has to live here to execute any guest code.
//
// No setjmp() is needed: the only device_exit() caller (vi/controller.c) runs
// when a host window is closed, and these harnesses create the device with
// no_video set, so there is no window.
//
// State kept across inputs: none of the device (every input gets a freshly
// allocated and created machine; the ROMs are mapped from per-input temp
// files and the saves are fresh anonymous buffers). The angrylion RDP keeps
// file-scope globals (rdp/n64video.c) that angrylion_rdp_init() only partly
// resets; that is upstream's design for a process that boots once.

#ifndef CEN64_MACHINE_H
#define CEN64_MACHINE_H

#include "common.h"
#include "device/cart_db.h"
#include "device/device.h"
#include "os/common/alloc.h"
#include "os/common/rom_file.h"
#include "os/common/save_file.h"
#include "pi/is_viewer.h"
#include "rsp/cpu.h"
#include "vr4300/interface.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#ifndef CEN64_FUZZ_CYCLES
#define CEN64_FUZZ_CYCLES 30000
#endif

// Writes data to a fresh temp file and maps it with cen64's own ROM loader,
// the way cen64 loads every ROM named on its command line.
static int cen64_fuzz_map(const uint8_t *data, size_t size,
  struct rom_file *rom) {
  const char *dir = getenv("TMPDIR");
  char path[4096];
  int fd, rc;

  snprintf(path, sizeof(path), "%s/cen64-fuzz-XXXXXX",
    dir && *dir ? dir : "/tmp");
  if ((fd = mkstemp(path)) < 0)
    return -1;

  size_t off = 0;
  while (off < size) {
    ssize_t n = write(fd, data + off, size - off);
    if (n <= 0) {
      close(fd);
      unlink(path);
      return -1;
    }
    off += (size_t) n;
  }
  close(fd);

  rc = open_rom_file(path, rom);
  unlink(path);
  return rc;
}

// Optional hook: when set, called with the booted machine after the cycle
// loop and before the machine is destroyed (fuzz_gdb.c drives cen64's GDB
// stub against it).
static void (*cen64_fuzz_hook)(struct cen64_device *device, void *arg);
static void *cen64_fuzz_hook_arg;

static void cen64_fuzz_open_cart_saves(const struct rom_file *cart,
  struct save_file *eeprom, struct save_file *sram,
  struct save_file *flashram) {
  const struct cart_db_entry *cart_info;

  // Same save selection as cen64_main() with no save paths given.
  if (cart->size < 0x40 || (cart_info = cart_db_get_entry(cart->ptr)) == NULL)
    return;

  enum cart_db_save_type save_type = cart_info->save_type;
  if (strcmp(cart_info->rom_id, "NK4") == 0) {
    const uint8_t *rom = cart->ptr;
    if (rom[0x3e] == 'J' && rom[0x3f] < 2)
      save_type = CART_DB_SAVE_TYPE_SRAM_256KBIT;
  }

  switch (save_type) {
    case CART_DB_SAVE_TYPE_EEPROM_4KBIT:
      open_save_file(NULL, 0x200, eeprom, NULL);
      break;
    case CART_DB_SAVE_TYPE_EEPROM_16KBIT:
      open_save_file(NULL, 0x800, eeprom, NULL);
      break;
    case CART_DB_SAVE_TYPE_FLASH_1MBIT: {
      int created = 0;
      if (open_save_file(NULL, FLASHRAM_SIZE, flashram, &created) == 0 &&
          created)
        memset(flashram->ptr, 0xFF, FLASHRAM_SIZE);
      break;
    }
    case CART_DB_SAVE_TYPE_SRAM_256KBIT:
      open_save_file(NULL, 0x8000, sram, NULL);
      break;
    case CART_DB_SAVE_TYPE_SRAM_768KBIT:
      open_save_file(NULL, 0x18000, sram, NULL);
      break;
    case CART_DB_SAVE_TYPE_SRAM_1MBIT:
      open_save_file(NULL, 0x20000, sram, NULL);
      break;
  }
}

static void cen64_fuzz_close_save(struct save_file *f) {
  if (f->ptr != NULL)
    close_save_file(f);
}

// Boots a machine from the given PIF ROM and (optional) cart ROM images and
// runs it for CEN64_FUZZ_CYCLES iterations of device_spin()'s loop body.
// ddipl_in/ddrom_in, when given, are the mapped 64DD IPL ROM and disk.
// controller_in, when given, is the four-entry controller array (as filled
// by parse_options()/load_paks()); otherwise controller 1 is plugged in with
// no pak, parse_options()'s default.
// Returns 0 when the machine ran, -1 when cen64 refused the images (the same
// conditions under which cen64_main() exits with "Failed to ...").
static int cen64_fuzz_run_dd(const uint8_t *pif, size_t pif_size,
  const uint8_t *cart_data, size_t cart_size, int is_viewer_output,
  const struct controller *controller_in,
  const struct rom_file *ddipl_in, const struct rom_file *ddrom_in) {
  static int alloc_ready;
  struct controller controller[4];
  struct rom_file ddipl, ddrom, pifrom, cart;
  struct save_file eeprom, sram, flashram;
  struct is_viewer is;
  struct cen64_mem mem;
  struct cen64_device *device;
  int status = -1;

  if (!alloc_ready) {
    if (!cart_db_is_well_formed() || cen64_alloc_init())
      abort();
    alloc_ready = 1;
  }

  if (controller_in != NULL)
    memcpy(controller, controller_in, sizeof(controller));
  else {
    memset(controller, 0, sizeof(controller));
    controller[0].present = 1;  // parse_options() default: one controller
  }
  const struct dd_variant *dd_variant = NULL;
  memset(&ddipl, 0, sizeof(ddipl));
  memset(&ddrom, 0, sizeof(ddrom));
  if (ddipl_in != NULL) {  // load_roms(): -ddipl names the IPL, then -ddrom
    ddipl = *ddipl_in;
    dd_variant = dd_identify_variant(&ddipl);
  }
  if (ddrom_in != NULL)
    ddrom = *ddrom_in;
  memset(&pifrom, 0, sizeof(pifrom));
  memset(&cart, 0, sizeof(cart));
  memset(&eeprom, 0, sizeof(eeprom));
  memset(&sram, 0, sizeof(sram));
  memset(&flashram, 0, sizeof(flashram));

  if (cen64_fuzz_map(pif, pif_size, &pifrom))
    return -1;

  if (cart_data != NULL && cen64_fuzz_map(cart_data, cart_size, &cart)) {
    close_rom_file(&pifrom);
    return -1;
  }

  if (cart_data != NULL)
    cen64_fuzz_open_cart_saves(&cart, &eeprom, &sram, &flashram);

  if (!is_viewer_init(&is, is_viewer_output))
    abort();

  if (cen64_alloc(&mem, sizeof(*device), false) == NULL)
    abort();
  device = (struct cen64_device *) mem.ptr;

  if (device_create(device, &ddipl, dd_variant, &ddrom, &pifrom, &cart,
      &eeprom, &sram, &flashram, &is, controller,
      true /* no_audio */, true /* no_video */, false) != NULL) {
    unsigned n, i;

    // device_run(): late init, then device_spin()'s loop, bounded.
    vr4300_cp1_init(device->vr4300);
    rsp_late_init(&device->rsp);
    for (n = 0; n < CEN64_FUZZ_CYCLES; n++) {
      for (i = 0; i < 2; i++) {
        vr4300_cycle(device->vr4300);
        rsp_cycle(&device->rsp);
        ai_cycle(&device->ai);
        pi_cycle(&device->pi);
        vi_cycle(&device->vi);
      }
      vr4300_cycle(device->vr4300);
    }
    if (cen64_fuzz_hook != NULL)
      cen64_fuzz_hook(device, cen64_fuzz_hook_arg);
    fflush(stdout);
    device_destroy(device, NULL);
    status = 0;
  } else if (device->vr4300 != NULL) {
    vr4300_free(device->vr4300);
  }

  cen64_free(&mem);
  iconv_close(is.cd);
  free(is.buffer);
  free(is.output_buffer);
  free(is.output_buffer_conv);
  cen64_fuzz_close_save(&eeprom);
  cen64_fuzz_close_save(&sram);
  cen64_fuzz_close_save(&flashram);
  if (cart_data != NULL)
    close_rom_file(&cart);
  close_rom_file(&pifrom);
  return status;
}

static int cen64_fuzz_run(const uint8_t *pif, size_t pif_size,
  const uint8_t *cart_data, size_t cart_size, int is_viewer_output,
  const struct controller *controller_in) {
  return cen64_fuzz_run_dd(pif, pif_size, cart_data, cart_size,
    is_viewer_output, controller_in, NULL, NULL);
}

#endif
