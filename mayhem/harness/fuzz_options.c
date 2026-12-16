// fuzz_options.c: the input is a cen64 command line (NUL-separated
// arguments, argv[0] excluded), handed to parse_options() exactly as
// cen64_main() does, with the same four-entry controller array. The parser
// only records paths, so no file is opened.
#include "common.h"
#include "device/options.h"
#include "si/pak.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
  struct controller controller[4] = { { 0, }, };
  struct cen64_options options = default_cen64_options;
  const char *argv[65];  // + the NULL terminator a real argv has
  int argc = 0;
  char *buf;
  size_t i, start = 0;

  options.controller = controller;
  if ((buf = malloc(size + 1)) == NULL)
    return 0;
  memcpy(buf, data, size);
  buf[size] = '\0';

  for (i = 0; i <= size && argc < 64; i++) {
    if (buf[i] == '\0') {
      argv[argc++] = buf + start;
      start = i + 1;
    }
  }

  argv[argc] = NULL;  // parse_options() may read argv[argc], as C allows

  // cen64_main() needs a PIF ROM path at least (argc < 3 prints usage).
  if (argc >= 1)
    parse_options(&options, argc, argv);

  // parse_controller_options() strdup()s these; cen64 keeps them for life.
  for (i = 0; i < 4; i++) {
    free((char *) controller[i].mempak_path);
    free((char *) controller[i].tpak_rom_path);
    free((char *) controller[i].tpak_save_path);
  }
  free(buf);
  return 0;
}
