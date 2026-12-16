// fuzz_dd.c: the input is a 64DD IPL ROM image, as given to
// `cen64 -ddipl <ipl> -ddrom <disk> <pifrom>` with no cart. The stub PIF ROM
// jumps to the IPL at 0xA6000000, so the input's code drives the 64DD ASIC
// (dd/controller.c: seek/read commands, buffer manager, sector reads from
// the disk image, DS/C2 buffer DMA) besides the rest of the machine.
//
// The IPL ROM is a 4 MiB chip mapped whole at 0x06000000 and
// read_dd_ipl_rom() reads it with no length check, so the input is zero
// padded to that size (a shorter mapping is a harness artefact). The disk is
// a fixed blank image of the retail disk size, created once and mapped
// read-only (cen64 never writes the disk: dd_write_sector() is a stub).
// Sector reads take many cycles: a larger budget than the default.
#define CEN64_FUZZ_CYCLES 100000
#include "cen64_machine.h"
#include "pif_stub.h"

#define DD_IPL_SIZE 0x400000
#define DD_DISK_SIZE 0x3DEC800  // retail 64DD disk image (.ndd)

static struct rom_file disk;

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
  static uint8_t pif[PIF_ROM_SIZE];
  static uint8_t *ipl;
  struct rom_file iplrom;

  if (size == 0 || size > DD_IPL_SIZE)
    return -1;

  if (ipl == NULL) {
    const char *dir = getenv("TMPDIR");
    char path[4096];
    int fd;

    pif_stub_fill_to(pif, 0xA6000000);
    if ((ipl = malloc(DD_IPL_SIZE)) == NULL)
      abort();
    snprintf(path, sizeof(path), "%s/cen64-disk-XXXXXX",
      dir && *dir ? dir : "/tmp");
    if ((fd = mkstemp(path)) < 0 || ftruncate(fd, DD_DISK_SIZE) != 0)
      abort();
    close(fd);
    if (open_rom_file(path, &disk))
      abort();
    unlink(path);
  }

  memcpy(ipl, data, size);
  memset(ipl + size, 0, DD_IPL_SIZE - size);
  if (cen64_fuzz_map(ipl, DD_IPL_SIZE, &iplrom))
    return -1;

  cen64_fuzz_run_dd(pif, sizeof(pif), NULL, 0, 1, NULL, &iplrom, &disk);
  close_rom_file(&iplrom);
  return 0;
}
