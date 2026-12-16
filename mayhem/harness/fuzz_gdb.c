// fuzz_gdb.c: the input is the byte stream a GDB client sends to cen64's
// remote-debug stub (`cen64 -debug localhost:<port> ...`, gdb/gdb.c and
// gdb/protocol.c). The stub listens on all interfaces (gdb_init() leaves
// sin_addr zero), so this stream is network-reachable.
//
// Per input the harness boots a fresh machine (cen64_machine.h, stub PIF ROM,
// no cart), then sets up a struct gdb from gdb_alloc() the way gdb_init()
// does -- device, flags, client mutex and condition variable -- except that
// `client` is one end of a non-blocking socketpair instead of an accepted
// TCP connection, and no thread is started. The input is pushed through the
// other end and read with upstream's own gdb_read(), then handled with the
// body of gdb_thread()'s loop: gdb_parse_packet(), the '+' ack,
// gdb_handle_packet(), the 0x03 interrupt scan and gdb_mark_read(). Unlike
// gdb_thread(), which handles one packet per recv() because a real client
// waits for each reply, every complete packet in the buffer is handled.
//
// The debugger is never connected to the VR4300 (device_connect_debugger()
// is not called), so gdb_handle_breakpoint(), the only place the stub waits
// on client_semaphore, is never reached; `c`/`vCont;c`/`vKill` only signal
// it. The replies the stub sends are drained and discarded after each
// packet. Nothing is kept across inputs: the machine, the struct gdb and the
// socketpair are all created and destroyed per input.
#define CEN64_FUZZ_CYCLES 2000
#include "cen64_machine.h"
#include "gdb/gdb.h"
#include "gdb/protocol.h"
#include "pif_stub.h"

#include <fcntl.h>
#include <sys/socket.h>

// Non-static in gdb/gdb.c, used by gdb_thread(); no header declares them.
int gdb_read(struct gdb *gdb);
void gdb_mark_read(struct gdb *gdb, int handled_bytes);
bool gdb_parse_packet(const char *input, int len, const char **command_start,
  const char **command_end);

struct gdb_input {
  const uint8_t *data;
  size_t size;
};

static void drain(int fd) {
  char buf[4096];
  while (recv(fd, buf, sizeof(buf), 0) > 0)
    ;
}

// gdb_thread()'s inner loop body, repeated while a packet was handled.
static void handle_pending(struct gdb *gdb, int peer) {
  for (;;) {
    const char *command_start = NULL, *command_end = NULL;
    int handled_bytes = 0, search_end = gdb->pending_data, at;
    bool did_handle = false;

    if (gdb_parse_packet(gdb->packet_buffer, gdb->pending_data,
        &command_start, &command_end)) {
      send(gdb->client, "+", strlen("+"), 0);
      gdb_handle_packet(gdb, command_start, command_end);
      handled_bytes = (command_end - gdb->packet_buffer) + 3;
      search_end = command_start - gdb->packet_buffer;
      did_handle = true;
    }

    for (at = 0; at < search_end && gdb->packet_buffer[at] != '$'; at++) {
      if (gdb->packet_buffer[at] == 0x03)
        vr4300_signal_break(gdb->device->vr4300);
    }
    if (at > handled_bytes)
      handled_bytes = at;

    gdb_mark_read(gdb, handled_bytes);
    drain(peer);
    if (!did_handle || gdb->pending_data <= 0)
      break;
  }
}

static void run_gdb(struct cen64_device *device, void *arg) {
  const struct gdb_input *in = (const struct gdb_input *) arg;
  struct gdb *gdb;
  int sv[2];
  size_t off = 0;

  if (socketpair(AF_UNIX, SOCK_STREAM, 0, sv))
    abort();
  fcntl(sv[0], F_SETFL, fcntl(sv[0], F_GETFL) | O_NONBLOCK);
  fcntl(sv[1], F_SETFL, fcntl(sv[1], F_GETFL) | O_NONBLOCK);

  // gdb_init() after accept(), minus the initial breakpoint at 0x80000000
  // and the thread.
  gdb = gdb_alloc();
  gdb->socket = -1;
  gdb->client = sv[0];
  gdb->device = device;
  gdb->flags = GDB_FLAGS_INITIAL | GDB_FLAGS_CONNECTED;
  if (cen64_mutex_create(&gdb->client_mutex) ||
      cen64_cv_create(&gdb->client_semaphore))
    abort();

  // As gdb_thread(): read while the client is connected ('D' and vKill
  // disconnect it), at most MAX_GDB_PACKET_SIZE bytes per gdb_read().
  while (off < in->size && (gdb->flags & GDB_FLAGS_CONNECTED)) {
    size_t chunk = in->size - off;
    if (chunk > MAX_GDB_PACKET_SIZE)
      chunk = MAX_GDB_PACKET_SIZE;
    ssize_t n = send(sv[1], in->data + off, chunk, 0);
    if (n <= 0)
      abort();
    off += (size_t) n;
    if (gdb_read(gdb) <= 0)
      break;
    handle_pending(gdb, sv[1]);
  }

  cen64_mutex_destroy(&gdb->client_mutex);
  cen64_cv_destroy(&gdb->client_semaphore);
  close(sv[0]);
  close(sv[1]);
  free(gdb);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
  static uint8_t pif[PIF_ROM_SIZE];
  static int ready;
  struct gdb_input in = { data, size };

  if (!ready) {
    pif_stub_fill(pif);
    ready = 1;
  }
  cen64_fuzz_hook = run_gdb;
  cen64_fuzz_hook_arg = &in;
  cen64_fuzz_run(pif, sizeof(pif), NULL, 0, 0, NULL);
  return 0;
}
