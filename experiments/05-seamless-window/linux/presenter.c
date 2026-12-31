// One xdg_toplevel per guest window. Protocol, consent model and limits: ../README.md.
// Single thread, one poll loop. Pixels are read from the socket directly into wl_shm buffers.
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/random.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>
#include <linux/input-event-codes.h>
#include <openssl/crypto.h>
#include <openssl/hmac.h>
#include <wayland-client.h>
#include <xkbcommon/xkbcommon.h>
#include "presentation-time-client.h"
#include "viewporter-client.h"
#include "xdg-decoration-unstable-v1-client.h"
#include "xdg-shell-client.h"

_Static_assert(__BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__, "wire structs are little endian");
enum { HELLO = 1, AUTH, WELCOME, WINDOW_ADD, WINDOW_REMOVE, TITLE, FRAME, FRAME_ACK, RESIZE, FOCUS, KEY, POINTER,
       CLOSE_REQUEST, CLIPBOARD, PING, PONG, NOTE, TEST_OP, VISIBILITY };
enum { CAP_CAPTURE = 1, CAP_INPUT = 2, CAP_CLIPBOARD = 4, CAP_TEST = 8 };
enum { MAX_DIM = 8192, MAX_CONTROL = 65536, MAX_WINDOWS = 16, NBUF = 4 };
#define MAGIC 0x31584244u
struct hdr { uint32_t magic; uint16_t type, flags; uint64_t win; uint32_t len, rsv; };
struct meta { uint64_t id, shown, handled, sent; uint32_t w, h, stride, gen, dropped, captured; };
_Static_assert(sizeof(struct hdr) == 24 && sizeof(struct meta) == 56, "wire layout");

struct rec { uint64_t win; struct meta m; uint64_t hdr, done, commit, present; uint32_t counter, seq, nonuniform, bcolor; bool strip; };
struct buf { struct wl_buffer *wl; uint8_t *data; size_t size; uint32_t w, h, stride; bool busy; struct rec rec; };
struct win {
  uint64_t id; char title[1025];
  struct wl_surface *surf; struct xdg_surface *xs; struct xdg_toplevel *top; struct wp_viewport *vp;
  struct zxdg_toplevel_decoration_v1 *deco; struct wl_callback *cb;
  struct buf b[NBUF]; int pending;            // index of the newest frame not yet committed, or -1
  uint64_t owed[4]; int nowed;                // received frames not acknowledged yet
  bool asked;                                 // the compositor asked for a size the guest has not been told about
  bool configured, mapped, fixed;             // fixed: tiled, maximized or fullscreen, so the size is not ours
  int tw, th, cfgw, cfgh, reqw, reqh, fw, fh; // toplevel size, applied size, requested size, frame size
  uint32_t serial; uint64_t req_at;
};

static struct wl_display *dpy; static struct wl_compositor *comp; static struct wl_shm *shm; static struct xdg_wm_base *wm;
static struct wp_viewporter *vpr; static struct wp_presentation *pres; static struct zxdg_decoration_manager_v1 *decm;
static struct wl_seat *seat; static struct wl_pointer *ptr; static struct wl_keyboard *kbd;
static struct wl_data_device_manager *ddm; static struct wl_data_device *dd; static struct wl_data_offer *offer; static bool offer_text;
static struct xkb_context *xkb; static struct xkb_keymap *keymap; static struct xkb_state *xst;
static uint32_t pres_clock = CLOCK_MONOTONIC, last_serial;
static struct win *wins[MAX_WINDOWS], *kfocus, *pfocus; static double px, py;
static int sock = -1; static uint32_t caps, want = CAP_CAPTURE; static uint8_t token[32];
static bool scan, quit, clip_on; static FILE *csv; static uint64_t stall_until, last_pong;
static char *clip_out; static size_t clip_out_len; static struct wl_data_source *clip_src; static int clip_fd = -1; static char clip_in[MAX_CONTROL]; static size_t clip_in_len; static uint64_t clip_win, clip_deadline;
static uint8_t *out; static size_t out_len, out_cap;
static uint64_t best_rtt = UINT64_MAX; static int64_t clock_offset;  // guest clock minus ours, from the fastest ping
static uint64_t n_replaced, n_nobuf, n_commit, bytes_in;
static struct { struct hdr h; struct meta m; size_t off; uint8_t *body; struct win *w; struct buf *b; uint64_t t; } rx;
static volatile sig_atomic_t stop;

static uint64_t now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000000000ull + t.tv_nsec; }
static void clip_withdraw(void) { if (clip_src) wl_data_source_destroy(clip_src); clip_src = NULL; free(clip_out); clip_out = NULL; clip_out_len = 0; }
static void say(const char *f, ...) { va_list a; va_start(a, f); vprintf(f, a); va_end(a); putchar('\n'); fflush(stdout); }
static void die(const char *m) { fprintf(stderr, "presenter: %s\n", m); exit(1); }
static void on_signal(int s) { (void)s; stop = 1; }

// ---- outgoing messages
static void hangup(const char *why);
static void flush_out(void) {
  size_t o = 0;
  while (o < out_len) {
    ssize_t r = write(sock, out + o, out_len - o);
    if (r < 0 && errno == EINTR) continue;
    if (r < 0 && errno == EAGAIN) break;
    if (r <= 0) { out_len = 0; shutdown(sock, SHUT_RDWR); return; }  // the read side notices and hangs up
    o += r;
  }
  memmove(out, out + o, out_len - o); out_len -= o;
}
static void send_msg(uint16_t type, uint64_t win, const void *p, uint32_t len) {
  if (sock < 0) return;
  struct hdr h = {MAGIC, type, 0, win, len, 0};
  if (out_len + sizeof h + len > out_cap) { shutdown(sock, SHUT_RDWR); return; }  // peer stopped reading
  memcpy(out + out_len, &h, sizeof h); if (len) memcpy(out + out_len + sizeof h, p, len);
  out_len += sizeof h + len; flush_out();
}

// ---- windows and buffers
static struct win *find(uint64_t id) { for (int i = 0; i < MAX_WINDOWS; i++) if (wins[i] && wins[i]->id == id) return wins[i]; return NULL; }
static void record(const struct rec *r) {
  if (csv) fprintf(csv, "%016lx,%lu,%u,%u,%u,%u,%u,%d,%u,%u,%lu,%lu,%lu,%lu,%lu,%lu,%lu,%u,%u\n", r->win, r->m.id, r->m.w, r->m.h, r->m.gen,
      r->counter, r->seq, r->strip, r->nonuniform, r->bcolor, r->m.shown, r->m.handled, r->m.sent, r->hdr, r->done, r->commit, r->present, r->m.dropped, r->m.captured);
}
static void b_release(void *d, struct wl_buffer *b) { (void)b; ((struct buf *)d)->busy = false; }
static const struct wl_buffer_listener buf_l = {b_release};
static void buf_free(struct buf *b) {
  if (b->wl) wl_buffer_destroy(b->wl);
  if (b->data) munmap(b->data, b->size);
  memset(b, 0, sizeof *b);
}
static bool buf_size(struct buf *b, uint32_t w, uint32_t h, uint32_t stride) {
  if (b->wl && b->w == w && b->h == h && b->stride == stride) return true;
  buf_free(b);
  size_t n = (size_t)stride * h; int fd = memfd_create("darwinbox", MFD_CLOEXEC);
  if (fd < 0) return false;
  if (ftruncate(fd, n) || (b->data = mmap(NULL, n, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0)) == MAP_FAILED) { b->data = NULL; close(fd); return false; }
  struct wl_shm_pool *p = wl_shm_create_pool(shm, fd, n); close(fd);
  // XRGB: the guest's rounded corners show as opaque pixels instead of trusting its alpha convention.
  b->wl = wl_shm_pool_create_buffer(p, 0, w, h, stride, WL_SHM_FORMAT_XRGB8888); wl_shm_pool_destroy(p);
  wl_buffer_add_listener(b->wl, &buf_l, b);
  b->size = n; b->w = w; b->h = h; b->stride = stride; return true;
}
static struct buf *buf_get(struct win *w, const struct meta *m) {
  for (int i = 0; i < NBUF; i++) if (!w->b[i].busy && i != w->pending && buf_size(&w->b[i], m->w, m->h, m->stride)) return &w->b[i];
  return NULL;
}
static void ack_all(struct win *w) { for (int i = 0; i < w->nowed; i++) send_msg(FRAME_ACK, w->id, &w->owed[i], 8); w->nowed = 0; }

static void logical(struct win *w, int *lw, int *lh) {
  bool c = w->cfgw > 0 && w->cfgh > 0 && (w->fixed || w->req_at);
  *lw = c ? w->cfgw : w->fw; *lh = c ? w->cfgh : w->fh;
}
static void want_size(struct win *w) {  // one request at a time; the newest configure wins afterwards
  if (!w->asked || w->req_at || !w->fw || !(caps & CAP_INPUT)) return;
  w->asked = false;
  if ((w->cfgw == w->fw && w->cfgh == w->fh) || (w->cfgw == w->reqw && w->cfgh == w->reqh)) return;  // already so, or refused before
  w->reqw = w->cfgw; w->reqh = w->cfgh; w->req_at = now();
  uint32_t b[3] = {w->reqw, w->reqh, ++w->serial}; send_msg(RESIZE, w->id, b, 12);
  say("{\"ev\":\"resizeSent\",\"win\":\"%lx\",\"w\":%d,\"h\":%d,\"serial\":%u,\"t\":%lu}", w->id, w->reqw, w->reqh, w->serial, w->req_at);
}

struct fb { struct rec r; };
static void fb_out(void *d, struct wp_presentation_feedback *f, struct wl_output *o) { (void)d; (void)f; (void)o; }
static void fb_ok(void *d, struct wp_presentation_feedback *f, uint32_t hi, uint32_t lo, uint32_t ns, uint32_t re, uint32_t sh, uint32_t sl, uint32_t fl) {
  (void)re; (void)sh; (void)sl; (void)fl; struct fb *x = d;
  if (pres_clock == CLOCK_MONOTONIC) x->r.present = (((uint64_t)hi << 32) | lo) * 1000000000ull + ns;
  record(&x->r); free(x); wp_presentation_feedback_destroy(f);
}
static void fb_no(void *d, struct wp_presentation_feedback *f) { record(&((struct fb *)d)->r); free(d); wp_presentation_feedback_destroy(f); }
static const struct wp_presentation_feedback_listener fb_l = {fb_out, fb_ok, fb_no};

static void try_commit(struct win *w);
static void cb_done(void *d, struct wl_callback *c, uint32_t t) { (void)t; struct win *w = d; wl_callback_destroy(c); w->cb = NULL; try_commit(w); }
static const struct wl_callback_listener cb_l = {cb_done};

// Commit only when the compositor asked for a frame. While it does not (for example when the window is covered on the
// host), acknowledgements are withheld and the producer stops after two frames.
static void try_commit(struct win *w) {
  if (!w->configured || w->pending < 0 || w->cb || now() < stall_until) return;
  struct buf *b = &w->b[w->pending]; w->pending = -1;
  if (!w->req_at && (w->fw != (int)b->w || w->fh != (int)b->h)) w->reqw = w->reqh = 0;  // the guest resized itself: follow it
  w->fw = b->w; w->fh = b->h;
  if (w->req_at && b->rec.m.gen == w->serial) {
    say("{\"ev\":\"resizeShown\",\"win\":\"%lx\",\"w\":%u,\"h\":%u,\"serial\":%u,\"ms\":%.1f}", w->id, b->w, b->h, w->serial, (now() - w->req_at) / 1e6);
    w->req_at = 0;
  }
  want_size(w);  // before choosing the size: a newer configure must not be answered with the size it replaced
  int lw, lh; logical(w, &lw, &lh);
  if (w->vp) wp_viewport_set_destination(w->vp, lw, lh);
  wl_surface_attach(w->surf, b->wl, 0, 0); wl_surface_damage_buffer(w->surf, 0, 0, INT32_MAX, INT32_MAX);
  w->cb = wl_surface_frame(w->surf); wl_callback_add_listener(w->cb, &cb_l, w);
  b->rec.commit = now(); b->busy = true; n_commit++;
  if (pres) { struct fb *f = malloc(sizeof *f); f->r = b->rec; wp_presentation_feedback_add_listener(wp_presentation_feedback(pres, w->surf), &fb_l, f); }
  else record(&b->rec);
  wl_surface_commit(w->surf); ack_all(w);
  if (!w->mapped) { w->mapped = true; say("{\"ev\":\"mapped\",\"win\":\"%lx\",\"w\":%d,\"h\":%d}", w->id, lw, lh); }
}

static void xs_conf(void *d, struct xdg_surface *s, uint32_t serial) {
  struct win *w = d; xdg_surface_ack_configure(s, serial); w->configured = true; w->cfgw = w->tw; w->cfgh = w->th;
  w->asked = w->cfgw > 0 && w->cfgh > 0 && (w->cfgw != w->fw || w->cfgh != w->fh);
  if (w->mapped) { want_size(w); int lw, lh; logical(w, &lw, &lh); if (w->vp) wp_viewport_set_destination(w->vp, lw, lh); wl_surface_commit(w->surf); }
  try_commit(w);
}
static const struct xdg_surface_listener xs_l = {xs_conf};
static void top_conf(void *d, struct xdg_toplevel *t, int32_t cw, int32_t ch, struct wl_array *st) {
  (void)t; struct win *w = d; uint32_t *s; w->tw = cw; w->th = ch; w->fixed = false;
  wl_array_for_each(s, st) if (*s == XDG_TOPLEVEL_STATE_MAXIMIZED || *s == XDG_TOPLEVEL_STATE_FULLSCREEN || (*s >= XDG_TOPLEVEL_STATE_TILED_LEFT && *s <= XDG_TOPLEVEL_STATE_TILED_BOTTOM)) w->fixed = true;
}
static void win_free(struct win *w);
static void top_close(void *d, struct xdg_toplevel *t) {
  (void)t; struct win *w = d; say("{\"ev\":\"closeAsked\",\"win\":\"%lx\",\"forwarded\":%s}", w->id, caps & CAP_INPUT ? "true" : "false");
  if (caps & CAP_INPUT) send_msg(CLOSE_REQUEST, w->id, NULL, 0);  // the guest may refuse; the window stays until it confirms
  else win_free(w);  // view-only: stop showing it here and leave the guest alone
}
static void top_bounds(void *d, struct xdg_toplevel *t, int32_t a, int32_t b) { (void)d; (void)t; (void)a; (void)b; }
static void top_caps(void *d, struct xdg_toplevel *t, struct wl_array *a) { (void)d; (void)t; (void)a; }
static const struct xdg_toplevel_listener top_l = {top_conf, top_close, top_bounds, top_caps};

static void set_title(struct win *w, const uint8_t *s, size_t n) {  // guest text: printable ASCII and valid UTF-8 only
  size_t o = 0; bool ok = true;
  for (size_t i = 0; i < n && ok;) {
    int k = s[i] < 0x80 ? 1 : (s[i] & 0xE0) == 0xC0 && s[i] >= 0xC2 ? 2 : (s[i] & 0xF0) == 0xE0 ? 3 : (s[i] & 0xF8) == 0xF0 && s[i] <= 0xF4 ? 4 : 0;
    if (!k || i + k > n) { ok = false; break; }
    for (int j = 1; j < k; j++) if ((s[i + j] & 0xC0) != 0x80) ok = false;
    if ((s[i] == 0xE0 && s[i + 1] < 0xA0) || (s[i] == 0xED && s[i + 1] > 0x9F) || (s[i] == 0xF0 && s[i + 1] < 0x90) || (s[i] == 0xF4 && s[i + 1] > 0x8F)) ok = false;
    if (ok && o + k < sizeof w->title) { bool ctl = k == 1 && (s[i] < 0x20 || s[i] == 0x7F); if (!ctl) { memcpy(w->title + o, s + i, k); o += k; } }
    i += k;
  }
  w->title[ok ? o : 0] = 0; if (!ok) strcpy(w->title, "(invalid title)");
  if (w->top) xdg_toplevel_set_title(w->top, w->title);
}
static void win_show(struct win *w) {
  w->surf = wl_compositor_create_surface(comp); wl_surface_set_user_data(w->surf, w);
  if (vpr) w->vp = wp_viewporter_get_viewport(vpr, w->surf);
  w->xs = xdg_wm_base_get_xdg_surface(wm, w->surf); xdg_surface_add_listener(w->xs, &xs_l, w);
  w->top = xdg_surface_get_toplevel(w->xs); xdg_toplevel_add_listener(w->top, &top_l, w);
  xdg_toplevel_set_app_id(w->top, "dev.darwinbox.bridge"); xdg_toplevel_set_title(w->top, w->title);
  if (decm) { w->deco = zxdg_decoration_manager_v1_get_toplevel_decoration(decm, w->top);
    zxdg_toplevel_decoration_v1_set_mode(w->deco, ZXDG_TOPLEVEL_DECORATION_V1_MODE_CLIENT_SIDE); }  // the picture already has a title bar
  wl_surface_commit(w->surf);  // no buffer: ask for the first configure, map after the first valid frame
}
// The guest window left its screen. Drop the picture instead of leaving a stale one, but keep the identity.
static void win_hide(struct win *w) {
  if (!w->surf) return;
  if (kfocus == w) kfocus = NULL;
  if (pfocus == w) pfocus = NULL;
  if (rx.w == w) rx.b = NULL;  // the rest of a half-received frame is read and discarded
  if (w->cb) wl_callback_destroy(w->cb);
  if (w->deco) zxdg_toplevel_decoration_v1_destroy(w->deco);
  xdg_toplevel_destroy(w->top); xdg_surface_destroy(w->xs);
  if (w->vp) wp_viewport_destroy(w->vp);
  wl_surface_destroy(w->surf); for (int i = 0; i < NBUF; i++) buf_free(&w->b[i]);
  w->surf = NULL; w->xs = NULL; w->top = NULL; w->vp = NULL; w->deco = NULL; w->cb = NULL; w->pending = -1;
  w->configured = w->mapped = w->fixed = w->asked = false; w->tw = w->th = w->cfgw = w->cfgh = w->reqw = w->reqh = w->fw = w->fh = 0; w->req_at = 0;
  ack_all(w);
}
static void win_add(uint64_t id, const uint8_t *b, uint32_t n) {
  int s = 0; while (s < MAX_WINDOWS && wins[s]) s++;
  if (n < 8 || !id || find(id) || s == MAX_WINDOWS) { hangup("bad window add"); return; }
  struct win *w = calloc(1, sizeof *w); wins[s] = w; w->id = id; w->pending = -1;
  set_title(w, b + 8, n - 8); win_show(w);
  say("{\"ev\":\"add\",\"win\":\"%lx\",\"title\":\"%s\"}", id, strpbrk(w->title, "\"\\") ? "(quoted)" : w->title);
}
static void win_free(struct win *w) {
  win_hide(w);
  if (rx.w == w) rx.w = NULL;
  for (int i = 0; i < MAX_WINDOWS; i++) if (wins[i] == w) wins[i] = NULL;
  free(w);
}

// ---- incoming messages
static void inspect(struct buf *b) {  // decode the fixture's strip; with --scan also look for foreign pixels
  struct rec *r = &b->rec; uint32_t w = b->w, h = b->h; r->strip = false;
  if (w < 640 || h < 200) return;
#define PX(x, y) (*(uint32_t *)(b->data + (size_t)(y) * b->stride + (size_t)(x) * 4) & 0xFFFFFF)
  uint64_t bits = 0; for (int i = 0; i < 64; i++) bits = bits << 1 | ((PX(64 + i * 8 + 4, h - 36) >> 8 & 0xFF) > 127);
  uint32_t c = bits >> 24, s = bits >> 8 & 0xFFFF; uint8_t sum = c ^ c >> 8 ^ c >> 16 ^ c >> 24 ^ s ^ s >> 8 ^ 0x5A;
  if (bits >> 56 == 0xA5 && sum == (bits & 0xFF)) { r->strip = true; r->counter = c; r->seq = s; }
  if (!scan) return;
  for (uint32_t y = 0; y < h; y++) for (uint32_t x = 0; x < w; x++) {
    uint32_t p = PX(x, y); int R = p >> 16, G = p >> 8 & 0xFF, B = p & 0xFF;
    if ((R > 180 && G < 80 && B > 180) || (G > 180 && R < 80 && B < 80)) r->bcolor++;
    if (y >= 48 && y < h - 104 && x >= 32 && x < w - 32 && (abs(R - 32) > 12 || abs(G - 64) > 12 || abs(B - 112) > 12)) r->nonuniform++;
  }
#undef PX
}
static void frame_done(void) {
  struct win *w = rx.w; struct buf *b = rx.b; rx.b = NULL;
  if (!w) return;
  if (w->nowed == 4) { hangup("producer ignored the frame window"); return; }
  w->owed[w->nowed++] = rx.m.id;
  if (!b) { n_nobuf += w->surf != NULL; ack_all(w); return; }
  b->rec = (struct rec){.win = w->id, .m = rx.m, .hdr = rx.t, .done = now()}; inspect(b);
  if (w->pending >= 0) { n_replaced++; record(&w->b[w->pending].rec); }  // newest wins
  w->pending = b - w->b; try_commit(w);
}
static void control(uint16_t t, uint64_t id, uint8_t *p, uint32_t n) {
  struct win *w = find(id);
  switch (t) {
  case WINDOW_ADD: win_add(id, p, n); break;
  case WINDOW_REMOVE: { uint32_t r = 0; if (n >= 4) memcpy(&r, p, 4); say("{\"ev\":\"remove\",\"win\":\"%lx\",\"reason\":%u}", id, r); if (w) win_free(w); break; }
  case VISIBILITY: { uint32_t on; if (n != 4) { hangup("bad visibility"); return; } memcpy(&on, p, 4); if (!w) break;
    say("{\"ev\":\"visibility\",\"win\":\"%lx\",\"on\":%u}", id, on); if (!on) win_hide(w); else if (!w->surf) win_show(w); break; }
  case TITLE: if (w) { set_title(w, p, n); say("{\"ev\":\"title\",\"win\":\"%lx\"}", id); } break;
  case PONG: { uint64_t v[2]; if (n != 16) { hangup("bad pong"); return; } memcpy(v, p, 16); uint64_t t1 = now(); last_pong = t1;
    if (v[0] <= t1 && t1 - v[0] < best_rtt) { best_rtt = t1 - v[0]; clock_offset = (int64_t)(v[1] - (v[0] + best_rtt / 2)); }
    say("{\"ev\":\"pong\",\"rtt_us\":%.0f,\"best_rtt_us\":%.0f,\"offset_ns\":%ld}", (t1 - v[0]) / 1e3, best_rtt / 1e3, clock_offset); break; }
  case CLIPBOARD:
    if (!clip_on || !ddm || !dd || !last_serial) { say("{\"ev\":\"clipboardIgnored\"}"); break; }
    clip_withdraw(); clip_out = malloc(n + 1); memcpy(clip_out, p, n); clip_out_len = n;
    extern const struct wl_data_source_listener src_l;
    struct wl_data_source *s = clip_src = wl_data_device_manager_create_data_source(ddm); wl_data_source_add_listener(s, &src_l, NULL);
    wl_data_source_offer(s, "text/plain;charset=utf-8"); wl_data_source_offer(s, "text/plain");
    wl_data_device_set_selection(dd, s, last_serial); say("{\"ev\":\"clipboardOffered\",\"bytes\":%u}", n); break;
  case NOTE: { for (uint32_t i = 0; i < n; i++) if (p[i] < 0x20) p[i] = ' '; say("{\"ev\":\"note\",\"t\":%lu,\"note\":%.*s}", now(), (int)n, (char *)p); break; }
  default: hangup("unexpected message");
  }
}
static bool pull(void *p, size_t base, size_t n) {  // continue a partial read of [base, base+n) of the current message
  while (rx.off < base + n) {
    ssize_t r = read(sock, (uint8_t *)p + (rx.off - base), base + n - rx.off);
    if (r < 0 && errno == EINTR) continue;
    if (r < 0 && errno == EAGAIN) return false;
    if (r <= 0) { hangup("connection closed"); return false; }
    rx.off += r; bytes_in += r;
  }
  return true;
}
static void receive(void) {
  static uint8_t body[MAX_CONTROL], trash[65536];
  for (int budget = 0; budget < 64 && sock >= 0; budget++) {
    if (!pull(&rx.h, 0, sizeof rx.h)) return;
    if (rx.h.magic != MAGIC) { hangup("bad magic"); return; }
    if (rx.h.type != FRAME) {
      if (rx.h.len > MAX_CONTROL) { hangup("oversized message"); return; }
      if (!pull(body, sizeof rx.h, rx.h.len)) return;
      rx.off = 0; control(rx.h.type, rx.h.win, body, rx.h.len); continue;
    }
    size_t m0 = sizeof rx.h, p0 = m0 + sizeof rx.m; bool first = rx.off < p0;
    if (first && rx.off == m0) rx.t = now();
    if (!pull(&rx.m, m0, sizeof rx.m)) return;
    size_t len = (size_t)rx.m.stride * rx.m.h;
    if (first) {
      if (!rx.m.w || !rx.m.h || rx.m.w > MAX_DIM || rx.m.h > MAX_DIM || rx.m.stride < rx.m.w * 4 || rx.m.stride > MAX_DIM * 4 + 4096 || rx.m.stride % 4 ||
          rx.h.len != sizeof rx.m + len) { hangup("bad frame"); return; }
      rx.w = find(rx.h.win); rx.b = rx.w && rx.w->surf ? buf_get(rx.w, &rx.m) : NULL;
    }
    if (rx.b) { if (!pull(rx.b->data, p0, len)) return; }
    else while (rx.off < p0 + len) { size_t n = p0 + len - rx.off; if (n > sizeof trash) n = sizeof trash; if (!pull(trash, rx.off, n)) return; }
    rx.off = 0; frame_done(); rx.w = NULL;
  }
}

// ---- connection
static bool xfer(int fd, void *p, size_t n, bool wr) {  // blocking, 5 s limit per call, used by the handshake only
  for (size_t o = 0; o < n;) {
    ssize_t r = wr ? write(fd, (char *)p + o, n - o) : read(fd, (char *)p + o, n - o);
    if (r < 0 && errno == EINTR) continue;
    if (r <= 0) return false;
    o += r;
  }
  return true;
}
static void mac(const char *label, const uint8_t *t, size_t n, uint8_t o[32]) {
  uint8_t m[128]; size_t l = strlen(label); memcpy(m, label, l); memcpy(m + l, t, n); unsigned k = 32;
  if (!HMAC(EVP_sha256(), token, 32, m, l + n, o, &k)) die("HMAC");
}
static bool dial(const char *path) {
  struct sockaddr_un a = {.sun_family = AF_UNIX}; if (strlen(path) >= sizeof a.sun_path) die("socket path too long");
  strcpy(a.sun_path, path); int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
  struct timeval tv = {5, 0}; setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv); setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
  if (connect(fd, (void *)&a, sizeof a)) { close(fd); return false; }
  struct ucred c; socklen_t cl = sizeof c;
  if (getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &c, &cl) || c.uid != getuid()) { say("{\"ev\":\"rejected\",\"why\":\"peer uid\"}"); close(fd); return false; }
  struct hdr h; struct { uint32_t ver, offered; uint8_t nonce[32]; } hello; struct { uint32_t req; uint8_t nonce[32], proof[32]; } au; struct { uint32_t granted; uint8_t proof[32]; } wl;
  uint8_t t[76], good[32];
  if (!xfer(fd, &h, sizeof h, false) || h.magic != MAGIC || h.type != HELLO || h.len != sizeof hello || !xfer(fd, &hello, sizeof hello, false) || hello.ver != 1) goto bad;
  au.req = want; if (getrandom(au.nonce, 32, 0) != 32) die("getrandom");
  memcpy(t, &hello.ver, 4); memcpy(t + 4, &hello.offered, 4); memcpy(t + 8, &au.req, 4); memcpy(t + 12, hello.nonce, 32); memcpy(t + 44, au.nonce, 32);
  mac("dbx1-client", t, sizeof t, au.proof);
  h = (struct hdr){MAGIC, AUTH, 0, 0, sizeof au, 0};
  if (!xfer(fd, &h, sizeof h, true) || !xfer(fd, &au, sizeof au, true) || !xfer(fd, &h, sizeof h, false) || h.magic != MAGIC || h.type != WELCOME || h.len != sizeof wl || !xfer(fd, &wl, sizeof wl, false)) goto bad;
  mac("dbx1-server", t, sizeof t, good);
  if (CRYPTO_memcmp(good, wl.proof, 32) || wl.granted != (hello.offered & want)) { say("{\"ev\":\"rejected\",\"why\":\"server proof\"}"); close(fd); return false; }
  fcntl(fd, F_SETFL, O_NONBLOCK); sock = fd; caps = wl.granted; clip_on = caps & CAP_CLIPBOARD; out_len = 0; memset(&rx, 0, sizeof rx); last_pong = now(); best_rtt = UINT64_MAX;
  say("{\"ev\":\"connected\",\"caps\":%u,\"t\":%lu}", caps, now()); return true;
bad:
  say("{\"ev\":\"rejected\",\"why\":\"handshake\"}"); close(fd); return false;
}
static void hangup(const char *why) {  // window identities end with the session, so every toplevel goes away
  if (sock < 0) return;
  close(sock); sock = -1; caps = 0; clip_on = false; clip_withdraw(); int n = 0;
  for (int i = 0; i < MAX_WINDOWS; i++) if (wins[i]) { n += wins[i]->mapped; win_free(wins[i]); }
  memset(&rx, 0, sizeof rx); say("{\"ev\":\"disconnected\",\"why\":\"%s\",\"destroyed\":%d,\"t\":%lu}", why, n, now());
}

// ---- input
static void sent(const char *k, struct win *w) { say("{\"ev\":\"sent\",\"kind\":\"%s\",\"win\":\"%lx\",\"t\":%lu}", k, w->id, now()); }
static void pointer_msg(uint32_t kind, int32_t v) {
  struct win *w = pfocus; int lw, lh; if (!w || !w->mapped || !(caps & CAP_INPUT)) return;
  if (w->req_at && kind == 1 && v) { say("{\"ev\":\"staleGeometry\"}"); return; }  // the target may move under the pointer
  logical(w, &lw, &lh); int32_t b[4] = {kind, px * w->fw / lw * 256, py * w->fh / lh * 256, v}; send_msg(POINTER, w->id, b, 16);
}
static struct win *of(struct wl_surface *s) { return s ? wl_surface_get_user_data(s) : NULL; }
static void p_enter(void *d, struct wl_pointer *p, uint32_t s, struct wl_surface *f, wl_fixed_t x, wl_fixed_t y) { (void)d; (void)p; (void)s; pfocus = of(f); px = wl_fixed_to_double(x); py = wl_fixed_to_double(y); }
static void p_leave(void *d, struct wl_pointer *p, uint32_t s, struct wl_surface *f) { (void)d; (void)p; (void)s; (void)f; pfocus = NULL; }
static void p_motion(void *d, struct wl_pointer *p, uint32_t t, wl_fixed_t x, wl_fixed_t y) { (void)d; (void)p; (void)t; px = wl_fixed_to_double(x); py = wl_fixed_to_double(y); pointer_msg(0, 0); }
static void p_button(void *d, struct wl_pointer *p, uint32_t s, uint32_t t, uint32_t b, uint32_t st) { (void)d; (void)p; (void)t; last_serial = s; if (b == BTN_LEFT && pfocus) { sent(st ? "down" : "up", pfocus); pointer_msg(1, st); } }
static void p_axis(void *d, struct wl_pointer *p, uint32_t t, uint32_t a, wl_fixed_t v) { (void)d; (void)p; (void)t; if (a == 0 && pfocus) { sent("scroll", pfocus); pointer_msg(2, -v); } }
static void p_nop(void *d, struct wl_pointer *p) { (void)d; (void)p; }
static void p_nop1(void *d, struct wl_pointer *p, uint32_t a) { (void)d; (void)p; (void)a; }
static void p_nop2(void *d, struct wl_pointer *p, uint32_t a, uint32_t b) { (void)d; (void)p; (void)a; (void)b; }
static void p_disc(void *d, struct wl_pointer *p, uint32_t a, int32_t b) { (void)d; (void)p; (void)a; (void)b; }
static const struct wl_pointer_listener ptr_l = {.enter = p_enter, .leave = p_leave, .motion = p_motion, .button = p_button, .axis = p_axis, .frame = p_nop, .axis_source = p_nop1, .axis_stop = p_nop2, .axis_discrete = p_disc};

static void k_map(void *d, struct wl_keyboard *k, uint32_t f, int32_t fd, uint32_t n) {
  (void)d; (void)k; char *m = f == 1 ? mmap(NULL, n, PROT_READ, MAP_PRIVATE, fd, 0) : MAP_FAILED; close(fd); if (m == MAP_FAILED) return;
  struct xkb_keymap *km = xkb_keymap_new_from_string(xkb, m, XKB_KEYMAP_FORMAT_TEXT_V1, 0); munmap(m, n); if (!km) return;
  xkb_state_unref(xst); xkb_keymap_unref(keymap); keymap = km; xst = xkb_state_new(km);
}
static void focus(struct win *w, uint32_t on) { if (w && caps & CAP_INPUT) send_msg(FOCUS, w->id, &on, 4); if (w) say("{\"ev\":\"focus\",\"win\":\"%lx\",\"on\":%u}", w->id, on); }
static void k_enter(void *d, struct wl_keyboard *k, uint32_t s, struct wl_surface *f, struct wl_array *a) { (void)d; (void)k; (void)a; last_serial = s; kfocus = of(f); focus(kfocus, 1); }
static void k_leave(void *d, struct wl_keyboard *k, uint32_t s, struct wl_surface *f) { (void)d; (void)k; (void)s; (void)f; focus(kfocus, 0); kfocus = NULL; }
static void paste(struct win *w) {  // only an explicit Ctrl+V sends the host clipboard, never focus alone
  int p[2]; if (!offer || !offer_text || clip_fd >= 0 || pipe2(p, O_CLOEXEC | O_NONBLOCK)) return;
  wl_data_offer_receive(offer, "text/plain;charset=utf-8", p[1]); close(p[1]); clip_fd = p[0]; clip_in_len = 0; clip_win = w->id; clip_deadline = now() + 1000000000ull;
}
static void k_key(void *d, struct wl_keyboard *k, uint32_t s, uint32_t t, uint32_t c, uint32_t st) {
  (void)d; (void)k; (void)t; last_serial = s; if (!kfocus || !xst || !(caps & CAP_INPUT)) return;
  static const char *mod[4] = {XKB_MOD_NAME_SHIFT, XKB_MOD_NAME_CTRL, XKB_MOD_NAME_ALT, XKB_MOD_NAME_LOGO};
  struct { uint32_t code, down, mods; char text[32]; } b = {c, st == 1, 0, ""}; int n = xkb_state_key_get_utf8(xst, c + 8, b.text, sizeof b.text);
  for (int i = 0; i < 4; i++) if (xkb_state_mod_name_is_active(xst, mod[i], XKB_STATE_MODS_EFFECTIVE) > 0) b.mods |= 1u << i;
  if (st == 1 && clip_on && b.mods == 2 && xkb_state_key_get_one_sym(xst, c + 8) == XKB_KEY_v) paste(kfocus);
  sent(st ? "keyDown" : "keyUp", kfocus); send_msg(KEY, kfocus->id, &b, 12 + (n < 0 ? 0 : n > 31 ? 31 : n));
}
static void k_mods(void *d, struct wl_keyboard *k, uint32_t s, uint32_t a, uint32_t b, uint32_t c, uint32_t g) { (void)d; (void)k; (void)s; if (xst) xkb_state_update_mask(xst, a, b, c, 0, 0, g); }
static void k_rep(void *d, struct wl_keyboard *k, int32_t a, int32_t b) { (void)d; (void)k; (void)a; (void)b; }
static const struct wl_keyboard_listener kbd_l = {k_map, k_enter, k_leave, k_key, k_mods, k_rep};
static void s_caps(void *d, struct wl_seat *s, uint32_t c) {
  (void)d;
  if (c & WL_SEAT_CAPABILITY_POINTER && !ptr) { ptr = wl_seat_get_pointer(s); wl_pointer_add_listener(ptr, &ptr_l, NULL); }
  else if (!(c & WL_SEAT_CAPABILITY_POINTER) && ptr) { wl_pointer_release(ptr); ptr = NULL; pfocus = NULL; }
  if (c & WL_SEAT_CAPABILITY_KEYBOARD && !kbd) { kbd = wl_seat_get_keyboard(s); wl_keyboard_add_listener(kbd, &kbd_l, NULL); }
  else if (!(c & WL_SEAT_CAPABILITY_KEYBOARD) && kbd) { wl_keyboard_release(kbd); kbd = NULL; focus(kfocus, 0); kfocus = NULL; }
}
static void s_name(void *d, struct wl_seat *s, const char *n) { (void)d; (void)s; (void)n; }
static const struct wl_seat_listener seat_l = {s_caps, s_name};

// ---- clipboard
static void src_target(void *d, struct wl_data_source *s, const char *m) { (void)d; (void)s; (void)m; }
static void src_send(void *d, struct wl_data_source *s, const char *m, int32_t fd) { (void)d; (void)s; (void)m; fcntl(fd, F_SETFL, O_NONBLOCK); if (clip_on && write(fd, clip_out, clip_out_len) < 0) say("{\"ev\":\"clipboardWriteFailed\"}"); close(fd); }
static void src_cancel(void *d, struct wl_data_source *s) { (void)d; (void)s; clip_withdraw(); }
static void src_nop(void *d, struct wl_data_source *s) { (void)d; (void)s; }
static void src_act(void *d, struct wl_data_source *s, uint32_t a) { (void)d; (void)s; (void)a; }
const struct wl_data_source_listener src_l = {src_target, src_send, src_cancel, src_nop, src_nop, src_act};
static void of_mime(void *d, struct wl_data_offer *o, const char *m) { (void)d; (void)o; if (!strcmp(m, "text/plain;charset=utf-8")) offer_text = true; }
static void of_u(void *d, struct wl_data_offer *o, uint32_t a) { (void)d; (void)o; (void)a; }
static const struct wl_data_offer_listener of_l = {of_mime, of_u, of_u};
static void dd_offer(void *d, struct wl_data_device *x, struct wl_data_offer *o) { (void)d; (void)x; offer_text = false; wl_data_offer_add_listener(o, &of_l, NULL); }
static void dd_enter(void *d, struct wl_data_device *x, uint32_t s, struct wl_surface *f, wl_fixed_t a, wl_fixed_t b, struct wl_data_offer *o) { (void)d; (void)x; (void)s; (void)f; (void)a; (void)b; if (o) wl_data_offer_destroy(o); }
static void dd_leave(void *d, struct wl_data_device *x) { (void)d; (void)x; }
static void dd_motion(void *d, struct wl_data_device *x, uint32_t t, wl_fixed_t a, wl_fixed_t b) { (void)d; (void)x; (void)t; (void)a; (void)b; }
static void dd_sel(void *d, struct wl_data_device *x, struct wl_data_offer *o) { (void)d; (void)x; if (offer) wl_data_offer_destroy(offer); offer = o; }
static const struct wl_data_device_listener dd_l = {dd_offer, dd_enter, dd_leave, dd_motion, dd_leave, dd_sel};
static void clip_read(void) {
  ssize_t r = read(clip_fd, clip_in + clip_in_len, sizeof clip_in - clip_in_len);
  if (r > 0) { clip_in_len += r; if (clip_in_len < sizeof clip_in) return; }
  else if (r < 0 && (errno == EAGAIN || errno == EINTR)) return;
  close(clip_fd); clip_fd = -1; if (r < 0 || !clip_on) return;
  send_msg(CLIPBOARD, clip_win, clip_in, clip_in_len); say("{\"ev\":\"clipboardSent\",\"bytes\":%zu}", clip_in_len);
}

// ---- globals and main loop
static void wm_ping(void *d, struct xdg_wm_base *w, uint32_t s) { (void)d; xdg_wm_base_pong(w, s); }
static const struct xdg_wm_base_listener wm_l = {wm_ping};
static void pr_clock(void *d, struct wp_presentation *p, uint32_t c) { (void)d; (void)p; pres_clock = c; }
static const struct wp_presentation_listener pr_l = {pr_clock};
static void g_add(void *d, struct wl_registry *r, uint32_t n, const char *i, uint32_t v) {
  (void)d;
#define BIND(var, iface, ver) else if (!strcmp(i, iface.name)) var = wl_registry_bind(r, n, &iface, v < ver ? v : ver)
  if (0) {} BIND(comp, wl_compositor_interface, 4); BIND(shm, wl_shm_interface, 1); BIND(wm, xdg_wm_base_interface, 5); BIND(vpr, wp_viewporter_interface, 1);
  BIND(pres, wp_presentation_interface, 1); BIND(decm, zxdg_decoration_manager_v1_interface, 1); BIND(ddm, wl_data_device_manager_interface, 3); BIND(seat, wl_seat_interface, 5);
}
static void g_rm(void *d, struct wl_registry *r, uint32_t n) { (void)d; (void)r; (void)n; }
static const struct wl_registry_listener reg_l = {g_add, g_rm};

static void command(char *l) {  // line commands on stdin, used by the tests
  uint64_t id; int n = 0; l[strcspn(l, "\n")] = 0;
  if (!strncmp(l, "stall ", 6)) stall_until = now() + strtoull(l + 6, NULL, 10) * 1000000ull;
  else if (!strcmp(l, "drop")) hangup("asked to drop");
  else if (!strcmp(l, "quit")) quit = true;
  else if (!strcmp(l, "clipboard off")) { clip_on = false; clip_withdraw(); }
  else if (!strcmp(l, "bufs")) { for (int i = 0; i < MAX_WINDOWS; i++) if (wins[i]) { int c = 0; for (int j = 0; j < NBUF; j++) c += wins[i]->b[j].wl != NULL; say("{\"ev\":\"bufs\",\"win\":\"%lx\",\"n\":%d}", wins[i]->id, c); } }
  else if (sscanf(l, "op %lx %n", &id, &n) == 1 && n) send_msg(TEST_OP, id, l + n, strlen(l + n));
  else say("{\"ev\":\"badCommand\"}");
}
static bool read_token(const char *p) {
  struct stat st; int fd = open(p, O_RDONLY | O_NOFOLLOW | O_CLOEXEC); if (fd < 0) return false;
  bool ok = !fstat(fd, &st) && S_ISREG(st.st_mode) && st.st_uid == getuid() && !(st.st_mode & 077) && st.st_size == 32 && read(fd, token, 32) == 32; close(fd); return ok;
}
int main(int c, char **v) {
  const char *path = NULL, *tok = NULL, *cs = NULL; int retries = 0;
  for (int i = 1; i < c; i++) {
    if (!strcmp(v[i], "--socket") && i + 1 < c) path = v[++i]; else if (!strcmp(v[i], "--token") && i + 1 < c) tok = v[++i];
    else if (!strcmp(v[i], "--frames") && i + 1 < c) cs = v[++i]; else if (!strcmp(v[i], "--retries") && i + 1 < c) retries = atoi(v[++i]);
    else if (!strcmp(v[i], "--input")) want |= CAP_INPUT; else if (!strcmp(v[i], "--clipboard")) want |= CAP_CLIPBOARD;
    else if (!strcmp(v[i], "--test-ops")) want |= CAP_TEST; else if (!strcmp(v[i], "--scan")) scan = true; else die("unknown option");
  }
  if (!path || !tok) die("usage: presenter --socket PATH --token FILE [--input] [--clipboard] [--retries N] [--frames CSV] [--scan] [--test-ops]");
  if (!read_token(tok)) die("token must be a 32-byte file of mine with mode 0600");
  if (cs) { csv = fopen(cs, "we"); if (!csv) die("cannot open csv"); fputs("win,frame,w,h,gen,counter,seq,strip,nonuniform,bcolor,g_shown,g_handled,g_sent,header,done,commit,present,dropped,captured\n", csv); }
  signal(SIGPIPE, SIG_IGN); signal(SIGTERM, on_signal); signal(SIGINT, on_signal);
  out_cap = 1 << 20; out = malloc(out_cap); xkb = xkb_context_new(0);
  if (!(dpy = wl_display_connect(NULL))) die("no Wayland display");
  struct wl_registry *reg = wl_display_get_registry(dpy); wl_registry_add_listener(reg, &reg_l, NULL); wl_display_roundtrip(dpy);
  if (!comp || !shm || !wm) die("compositor lacks wl_compositor, wl_shm or xdg_wm_base");
  xdg_wm_base_add_listener(wm, &wm_l, NULL); if (pres) wp_presentation_add_listener(pres, &pr_l, NULL);
  if (seat) { wl_seat_add_listener(seat, &seat_l, NULL); if (ddm) { dd = wl_data_device_manager_get_data_device(ddm, seat); wl_data_device_add_listener(dd, &dd_l, NULL); } }
  wl_display_roundtrip(dpy); say("{\"ev\":\"ready\",\"viewporter\":%d,\"presentation\":%d,\"seat\":%d,\"presentation_clock\":%u}", !!vpr, !!pres, !!seat, pres_clock);
  uint64_t next_dial = 0, next_ping = 0, backoff = 250000000ull; bool in_open = true; FILE *in = fdopen(0, "r"); fcntl(0, F_SETFL, O_NONBLOCK); setvbuf(in, NULL, _IONBF, 0);
  static char line[4096]; size_t ll = 0; int rc = 0;
  while (!quit && !stop) {
    uint64_t t = now();
    if (sock < 0 && t >= next_dial) {
      if (dial(path)) { backoff = 250000000ull; next_ping = 0; }
      else if (retries-- <= 0) { rc = 4; break; }
      else { next_dial = now() + backoff; backoff = backoff < 2000000000ull ? backoff * 2 : 4000000000ull; }
    }
    if (sock >= 0 && t >= next_ping) { send_msg(PING, 0, &t, 8); next_ping = t + 1000000000ull; }
    if (sock >= 0 && t - last_pong > 6000000000ull && t > last_pong) hangup("no pong");
    if (clip_fd >= 0 && t > clip_deadline) { close(clip_fd); clip_fd = -1; }
    for (int i = 0; i < MAX_WINDOWS; i++) if (wins[i]) {
      if (wins[i]->req_at && t - wins[i]->req_at > 1000000000ull) { say("{\"ev\":\"resizeTimeout\",\"win\":\"%lx\"}", wins[i]->id); wins[i]->req_at = 0; }
      try_commit(wins[i]);
    }
    while (wl_display_prepare_read(dpy)) wl_display_dispatch_pending(dpy);
    if (wl_display_flush(dpy) < 0 && errno != EAGAIN) { wl_display_cancel_read(dpy); rc = 5; break; }
    bool had = sock >= 0;
    struct pollfd p[4] = {{wl_display_get_fd(dpy), POLLIN, 0}, {sock, POLLIN | (out_len ? POLLOUT : 0), 0}, {in_open ? 0 : -1, POLLIN, 0}, {clip_fd, POLLIN, 0}};
    poll(p, 4, stall_until > t ? 10 : 100);
    if (p[0].revents) wl_display_read_events(dpy); else wl_display_cancel_read(dpy);
    if (wl_display_dispatch_pending(dpy) < 0) { say("{\"ev\":\"waylandError\",\"code\":%d}", wl_display_get_error(dpy)); rc = 5; break; }
    if (sock >= 0 && p[1].revents & POLLOUT) flush_out();
    if (had && sock >= 0 && p[1].revents & (POLLIN | POLLHUP | POLLERR)) receive();
    if (clip_fd >= 0 && p[3].revents) clip_read();
    if (p[2].revents) { char ch; ssize_t r; while ((r = read(0, &ch, 1)) == 1) { if (ll < sizeof line - 1) line[ll++] = ch; if (ch == '\n') { line[ll] = 0; command(line); ll = 0; } } if (r == 0) in_open = false; }
  }
  hangup("quit"); if (rc != 5) wl_display_roundtrip(dpy);
  struct rusage u; getrusage(RUSAGE_SELF, &u);
  say("{\"ev\":\"exit\",\"commits\":%lu,\"replaced\":%lu,\"nobuf\":%lu,\"bytes\":%lu,\"cpu_s\":%.3f,\"maxrss_mb\":%ld}", n_commit, n_replaced, n_nobuf, bytes_in,
      u.ru_utime.tv_sec + u.ru_stime.tv_sec + (u.ru_utime.tv_usec + u.ru_stime.tv_usec) / 1e6, u.ru_maxrss >> 10);
  if (csv) fclose(csv);
  OPENSSL_cleanse(token, sizeof token); wl_registry_destroy(reg); wl_display_disconnect(dpy); return rc;
}
