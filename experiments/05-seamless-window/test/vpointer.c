// Test helper: a virtual pointer that stays connected, driven by stdin lines "move X Y W H", "down", "up", "scroll N".
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <wayland-client.h>
#include "wlr-virtual-pointer-unstable-v1-client.h"
static struct zwlr_virtual_pointer_manager_v1 *m; static struct wl_seat *seat;
static void add(void *d, struct wl_registry *r, uint32_t n, const char *i, uint32_t v) {
  (void)d; (void)v;
  if (!strcmp(i, wl_seat_interface.name)) seat = wl_registry_bind(r, n, &wl_seat_interface, 1);
  if (!strcmp(i, zwlr_virtual_pointer_manager_v1_interface.name)) m = wl_registry_bind(r, n, &zwlr_virtual_pointer_manager_v1_interface, 1);
}
static void rm(void *d, struct wl_registry *r, uint32_t n) { (void)d; (void)r; (void)n; }
static const struct wl_registry_listener rl = {add, rm};
int main(void) {
  struct wl_display *d = wl_display_connect(NULL); if (!d) return 1;
  wl_registry_add_listener(wl_display_get_registry(d), &rl, NULL); wl_display_roundtrip(d); if (!m || !seat) return 2;
  struct zwlr_virtual_pointer_v1 *p = zwlr_virtual_pointer_manager_v1_create_virtual_pointer(m, seat);
  wl_display_roundtrip(d); puts("ready"); fflush(stdout);
  char l[128]; unsigned x, y, w, h; int n;
  while (fgets(l, sizeof l, stdin)) {
    struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); uint32_t ms = t.tv_sec * 1000 + t.tv_nsec / 1000000;
    if (sscanf(l, "move %u %u %u %u", &x, &y, &w, &h) == 4) zwlr_virtual_pointer_v1_motion_absolute(p, ms, x, y, w, h);
    else if (!strncmp(l, "down", 4)) zwlr_virtual_pointer_v1_button(p, ms, 0x110, 1);
    else if (!strncmp(l, "up", 2)) zwlr_virtual_pointer_v1_button(p, ms, 0x110, 0);
    else if (sscanf(l, "scroll %d", &n) == 1) zwlr_virtual_pointer_v1_axis(p, ms, 0, wl_fixed_from_int(n));
    zwlr_virtual_pointer_v1_frame(p); wl_display_roundtrip(d); puts("ok"); fflush(stdout);
  }
  wl_display_disconnect(d); return 0;
}
