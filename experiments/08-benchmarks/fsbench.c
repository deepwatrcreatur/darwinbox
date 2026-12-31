// Synthetic Wayland client for fractional-scaling benchmarks. Method, options and limits: README.md.
// One thread, one xdg_toplevel. Draws on every frame callback and logs one CSV line per frame.
#define _GNU_SOURCE
#include <errno.h>
#include <linux/input-event-codes.h>
#include <math.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES2/gl2.h>
#include <GLES2/gl2ext.h>
#include <wayland-client.h>
#include <wayland-egl.h>
#include "fractional-scale-v1-client.h"
#include "presentation-time-client.h"
#include "viewporter-client.h"
#include "wlr-virtual-pointer-unstable-v1-client.h"
#include "xdg-shell-client.h"

enum { NBUF = 4, NQ = 16, CLICK_MS = 241, LINE = 20 };  // LINE: text line height in logical pixels
struct frame { uint64_t n, begin, commit, click; int lw, lh, bw, bh; uint32_t scale; int64_t gpu_ns; bool gpu_wait, fb_wait, discarded; uint64_t present; uint32_t flags; };
struct buf { struct wl_buffer *wl; uint8_t *data; size_t size; int w, h; bool busy; };

static struct wl_display *dpy; static struct wl_compositor *comp; static struct wl_shm *shm; static struct xdg_wm_base *wm;
static struct wp_viewporter *vpr; static struct wp_presentation *pres; static struct wp_fractional_scale_manager_v1 *fsm;
static struct wl_seat *seat; static struct wl_pointer *ptr; static struct zwlr_virtual_pointer_manager_v1 *vpm; static struct zwlr_virtual_pointer_v1 *vp;
static struct { struct wl_output *o; char name[32]; } outs[4]; static int nouts;
static struct wl_surface *surf; static struct xdg_surface *xs; static struct xdg_toplevel *top; static struct wp_viewport *view; static struct wl_callback *cb;
static bool use_shm, oversample, resize, typing, input, configured, starved; static const char *output = "";
static int cfg_w = 640, cfg_h = 480, full_w, full_h; static uint32_t scale120 = 120;  // provisional: sway sends real values only after the first buffer
static uint64_t frame_no;
static uint64_t inject_t, click_t; static bool lit; static uint32_t clock_id = CLOCK_MONOTONIC;
static FILE *csv; static volatile sig_atomic_t stop;
static EGLDisplay ed; static EGLContext ec; static EGLSurface es; static EGLConfig ecfg; static struct wl_egl_window *ew;
static GLint u_size, u_unit, u_shift, u_lit; static bool have_timer; static struct { GLuint q; struct frame *f; } qs[NQ];
static PFNGLGENQUERIESEXTPROC gen_q; static PFNGLBEGINQUERYEXTPROC begin_q; static PFNGLENDQUERYEXTPROC end_q;
static PFNGLGETQUERYOBJECTUIVEXTPROC get_q; static PFNGLGETQUERYOBJECTUI64VEXTPROC get_q64;
static PFNEGLSWAPBUFFERSWITHDAMAGEKHRPROC swap_damage;
static struct buf bufs[NBUF]; static uint32_t *page; static int page_w, page_h;

static uint64_t now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000000000ull + t.tv_nsec; }
static void die(const char *m) { fprintf(stderr, "fsbench: %s\n", m); exit(1); }
static void on_signal(int s) { (void)s; stop = 1; }

static void finish(struct frame *f) {  // log once both the presentation event and the GPU timer have answered
  if (f->gpu_wait || f->fb_wait) return;
  fprintf(csv, "%lu,%lu,%lu,%lu,%d,%d,%d,%d,%u,%ld,%d,%u,%lu\n", f->n, f->begin, f->commit, f->present, f->lw, f->lh, f->bw, f->bh, f->scale,
          (long)f->gpu_ns, f->discarded, f->flags, f->click);
  free(f);
}
static void fb_out(void *d, struct wp_presentation_feedback *f, struct wl_output *o) { (void)d; (void)f; (void)o; }
static void fb_ok(void *d, struct wp_presentation_feedback *p, uint32_t hi, uint32_t lo, uint32_t ns, uint32_t re, uint32_t sh, uint32_t sl, uint32_t fl) {
  (void)re; (void)sh; (void)sl; struct frame *f = d;
  f->present = (((uint64_t)hi << 32) | lo) * 1000000000ull + ns; f->flags = fl; f->fb_wait = false; wp_presentation_feedback_destroy(p); finish(f);
}
static void fb_no(void *d, struct wp_presentation_feedback *p) { struct frame *f = d; f->discarded = true; f->fb_wait = false; wp_presentation_feedback_destroy(p); finish(f); }
static const struct wp_presentation_feedback_listener fb_l = {fb_out, fb_ok, fb_no};

// ---- GPU path. The picture is computed per pixel, so its cost follows the buffer size.
static const char *VS = "attribute vec2 p; void main() { gl_Position = vec4(p, 0.0, 1.0); }";
static const char *FS =
  "precision highp float; uniform vec2 size; uniform float unit, shift, lit;\n"
  "float h(vec2 v) { v = fract(v * vec2(0.1031, 0.1030)); v += dot(v, v.yx + 33.33); return fract((v.x + v.y) * v.x); }\n"
  "void main() {\n"
  "  vec2 b = vec2(gl_FragCoord.x, size.y - gl_FragCoord.y);\n"
  "  if (b.x < 256.0) { gl_FragColor = vec4(vec3(mod(floor(b.x), 2.0)), 1.0); return; }\n"            // one-pixel stripes for the sharpness check
  "  vec2 l = b / unit; l.y += shift; vec2 cell = floor(l / vec2(8.0, 20.0)); vec2 in_ = fract(l / vec2(8.0, 20.0));\n"
  "  vec2 dot_ = floor(in_ * vec2(6.0, 12.0)); float on = 0.0;\n"
  "  if (dot_.x < 5.0 && dot_.y > 1.0 && dot_.y < 10.0 && h(cell) > 0.18) on = step(0.5, h(cell * 17.0 + dot_));\n"
  "  vec3 bg = mix(vec3(0.12), vec3(0.2, 0.5, 0.3), lit); gl_FragColor = vec4(mix(bg, vec3(0.86, 0.86, 0.8), on), 1.0);\n"
  "}";
static GLuint shader(GLenum t, const char *s) { GLuint x = glCreateShader(t); GLint ok; glShaderSource(x, 1, &s, NULL); glCompileShader(x); glGetShaderiv(x, GL_COMPILE_STATUS, &ok); if (!ok) die("shader"); return x; }
static void gl_init(int w, int h) {
  ed = eglGetPlatformDisplay(EGL_PLATFORM_WAYLAND_KHR, dpy, NULL); EGLint n;
  if (!eglInitialize(ed, NULL, NULL) || !eglBindAPI(EGL_OPENGL_ES_API)) die("EGL");
  static const EGLint ca[] = {EGL_SURFACE_TYPE, EGL_WINDOW_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT, EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 0, EGL_NONE};
  static const EGLint xa[] = {EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE};
  EGLConfig all[64]; if (!eglChooseConfig(ed, ca, all, 64, &n) || !n) die("EGL config");
  ecfg = all[0]; for (int i = n - 1; i >= 0; i--) { EGLint r, a; eglGetConfigAttrib(ed, all[i], EGL_RED_SIZE, &r); eglGetConfigAttrib(ed, all[i], EGL_ALPHA_SIZE, &a); if (r == 8 && !a) ecfg = all[i]; }
  ec = eglCreateContext(ed, ecfg, EGL_NO_CONTEXT, xa); ew = wl_egl_window_create(surf, w, h);
  es = eglCreatePlatformWindowSurface(ed, ecfg, ew, NULL); if (!eglMakeCurrent(ed, es, es, ec)) die("eglMakeCurrent");
  eglSwapInterval(ed, 0);  // paced by our own frame callback instead
  GLuint p = glCreateProgram(); glAttachShader(p, shader(GL_VERTEX_SHADER, VS)); glAttachShader(p, shader(GL_FRAGMENT_SHADER, FS));
  glBindAttribLocation(p, 0, "p"); glLinkProgram(p); glUseProgram(p);
  u_size = glGetUniformLocation(p, "size"); u_unit = glGetUniformLocation(p, "unit"); u_shift = glGetUniformLocation(p, "shift"); u_lit = glGetUniformLocation(p, "lit");
  static const float tri[] = {-1, -1, 3, -1, -1, 3}; glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, tri); glEnableVertexAttribArray(0);
  const char *x = (const char *)glGetString(GL_EXTENSIONS); have_timer = x && strstr(x, "GL_EXT_disjoint_timer_query");
  if (have_timer) {
    gen_q = (void *)eglGetProcAddress("glGenQueriesEXT"); begin_q = (void *)eglGetProcAddress("glBeginQueryEXT"); end_q = (void *)eglGetProcAddress("glEndQueryEXT");
    get_q = (void *)eglGetProcAddress("glGetQueryObjectuivEXT"); get_q64 = (void *)eglGetProcAddress("glGetQueryObjectui64vEXT");
    for (int i = 0; i < NQ; i++) gen_q(1, &qs[i].q);
  }
  if (strstr(eglQueryString(ed, EGL_EXTENSIONS), "EGL_KHR_swap_buffers_with_damage")) swap_damage = (void *)eglGetProcAddress("eglSwapBuffersWithDamageKHR");
  printf("renderer=%s\nversion=%s\ntimer=%d\ndamage=%d\n", glGetString(GL_RENDERER), glGetString(GL_VERSION), have_timer, !!swap_damage); fflush(stdout);
}
static void gl_collect(void) {
  for (int i = 0; i < NQ; i++) if (qs[i].f) {
    GLuint ok = 0; get_q(qs[i].q, GL_QUERY_RESULT_AVAILABLE_EXT, &ok); if (!ok) continue;
    GLuint64 ns; get_q64(qs[i].q, GL_QUERY_RESULT_EXT, &ns); struct frame *f = qs[i].f; qs[i].f = NULL; f->gpu_ns = ns; f->gpu_wait = false; finish(f);
  }
}

// ---- CPU path. A page drawn once is copied row by row into wl_shm, which is what a copied-frame bridge does with received pixels.
static void page_make(int w, int h) {
  if (page_w == w && page_h == h) return;
  free(page); page_w = w; page_h = h; page = malloc((size_t)w * h * 4); if (!page) die("memory");
  uint32_t r = 1; for (size_t i = 0; i < (size_t)w * h; i++) { r ^= r << 13; r ^= r >> 17; r ^= r << 5; int x = i % w; page[i] = x < 256 ? (x & 1 ? 0xffffff : 0) : (r & 3) ? 0x1e1e1e : 0xdcdccc; }
}
static void b_release(void *d, struct wl_buffer *b) { (void)b; ((struct buf *)d)->busy = false; }
static const struct wl_buffer_listener buf_l = {b_release};
static struct buf *shm_get(int w, int h) {
  struct buf *b = NULL; for (int i = 0; i < NBUF && !b; i++) if (!bufs[i].busy) b = &bufs[i];
  if (!b || (b->wl && b->w == w && b->h == h)) return b;
  if (b->wl) { wl_buffer_destroy(b->wl); munmap(b->data, b->size); }
  b->w = w; b->h = h; b->size = (size_t)w * h * 4; int fd = memfd_create("fsbench", MFD_CLOEXEC);
  if (fd < 0 || ftruncate(fd, b->size) || (b->data = mmap(NULL, b->size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0)) == MAP_FAILED) die("shm");
  struct wl_shm_pool *p = wl_shm_create_pool(shm, fd, b->size); close(fd);
  b->wl = wl_shm_pool_create_buffer(p, 0, w, h, w * 4, WL_SHM_FORMAT_XRGB8888); wl_shm_pool_destroy(p); wl_buffer_add_listener(b->wl, &buf_l, b);
  return b;
}

// ---- frame loop
static void draw(void);
static void cb_done(void *d, struct wl_callback *c, uint32_t t) { (void)d; (void)t; wl_callback_destroy(c); cb = NULL; draw(); }
static const struct wl_callback_listener cb_l = {cb_done};
static void draw(void) {
  if (!configured || cb ) return;
  int lw = cfg_w, lh = cfg_h;
  if (resize) { double k = 0.725 + 0.225 * sin(frame_no * 2 * M_PI / 240); lw = full_w * k; lh = full_h * k; }  // 50% to 95% of the output, a new size almost every frame
  // Exact: the size the fractional-scale protocol asks for, rounded half up. Oversample: next integer scale, as macOS does with 2x backing.
  uint32_t s = oversample ? (scale120 + 119) / 120 * 120 : scale120;
  int bw = (lw * (int64_t)s + 60) / 120, bh = (lh * (int64_t)s + 60) / 120;
  struct buf *b = NULL;
  if (use_shm && !(b = shm_get(bw, bh))) { starved = true; return; }  // retried when the compositor releases a buffer
  struct frame *f = calloc(1, sizeof *f); *f = (struct frame){.n = frame_no++, .begin = now(), .click = click_t, .lw = lw, .lh = lh, .bw = bw, .bh = bh, .scale = scale120, .gpu_ns = -1, .fb_wait = true};
  click_t = 0;
  float shift = typing ? 0 : (f->n * 4) % (LINE * 4096);  // four logical pixels per frame
  int dy = 0, dh = bh;  // damaged rows, from the top
  if (typing) { dy = bh / 2; dh = LINE * s / 120; }
  if (use_shm) {
    page_make(bw, bh * 2); size_t row = (size_t)bw * 4; int off = typing ? 0 : (int)(f->n * 4 * s / 120) % bh;
    memcpy(b->data, page + (size_t)off * bw, row * bh);  // always the whole picture: buffers rotate, so older contents are stale
    if (lit) for (int y = 0; y < 8; y++) memset(b->data + y * row, 0x80, row);
  } else {
    if (!ew) gl_init(bw, bh);
    wl_egl_window_resize(ew, bw, bh, 0, 0); glViewport(0, 0, bw, bh); gl_collect();
    int q = -1; if (have_timer) for (int i = 0; i < NQ && q < 0; i++) if (!qs[i].f) q = i;
    if (q >= 0) { begin_q(GL_TIME_ELAPSED_EXT, qs[q].q); qs[q].f = f; f->gpu_wait = true; }
    glUniform2f(u_size, bw, bh); glUniform1f(u_unit, s / 120.0f); glUniform1f(u_shift, shift); glUniform1f(u_lit, lit); glDrawArrays(GL_TRIANGLES, 0, 3);
    if (q >= 0) end_q(GL_TIME_ELAPSED_EXT);
  }
  wp_viewport_set_destination(view, lw, lh); xdg_surface_set_window_geometry(xs, 0, 0, lw, lh);
  cb = wl_surface_frame(surf); wl_callback_add_listener(cb, &cb_l, NULL);
  wp_presentation_feedback_add_listener(wp_presentation_feedback(pres, surf), &fb_l, f);
  if (use_shm) { wl_surface_attach(surf, b->wl, 0, 0); wl_surface_damage_buffer(surf, 0, dy, bw, dh); b->busy = true; f->commit = now(); wl_surface_commit(surf); }
  else {
    EGLint r[4] = {0, bh - dy - dh, bw, dh};
    EGLBoolean ok = typing && swap_damage ? swap_damage(ed, es, r, 1) : eglSwapBuffers(ed, es);
    if (!ok) die("swap");
    f->commit = now();
  }
}

static void fs_scale(void *d, struct wp_fractional_scale_v1 *f, uint32_t s) { (void)d; (void)f; if (s != scale120) { printf("scale=%u t=%lu\n", s, now()); fflush(stdout); } scale120 = s; }
static const struct wp_fractional_scale_v1_listener fs_l = {fs_scale};
static void xs_conf(void *d, struct xdg_surface *s, uint32_t serial) { (void)d; xdg_surface_ack_configure(s, serial); configured = true; }
static const struct xdg_surface_listener xs_l = {xs_conf};
static void top_conf(void *d, struct xdg_toplevel *t, int32_t w, int32_t h, struct wl_array *st) {
  (void)d; (void)t; (void)st;
  if (resize) { cfg_w = full_w; cfg_h = full_h; }
  else if (w > 0 && h > 0 && (w != cfg_w || h != cfg_h)) { cfg_w = w; cfg_h = h; printf("configure=%dx%d t=%lu\n", w, h, now()); fflush(stdout); }
}
static void top_close(void *d, struct xdg_toplevel *t) { (void)d; (void)t; stop = 1; }
static void top_bounds(void *d, struct xdg_toplevel *t, int32_t a, int32_t b) { (void)d; (void)t; (void)a; (void)b; }
static void top_caps(void *d, struct xdg_toplevel *t, struct wl_array *a) { (void)d; (void)t; (void)a; }
static const struct xdg_toplevel_listener top_l = {top_conf, top_close, top_bounds, top_caps};
static void wm_ping(void *d, struct xdg_wm_base *w, uint32_t s) { (void)d; xdg_wm_base_pong(w, s); }
static const struct xdg_wm_base_listener wm_l = {wm_ping};
static void clk(void *d, struct wp_presentation *p, uint32_t c) { (void)d; (void)p; clock_id = c; }
static const struct wp_presentation_listener clk_l = {clk};

// ---- input: a virtual pointer of the private compositor clicks on our own window; send and present times share one clock
static void p_enter(void *d, struct wl_pointer *p, uint32_t s, struct wl_surface *f, wl_fixed_t x, wl_fixed_t y) { (void)d; (void)s; (void)f; (void)x; (void)y; wl_pointer_set_cursor(p, s, NULL, 0, 0); }
static void p_leave(void *d, struct wl_pointer *p, uint32_t s, struct wl_surface *f) { (void)d; (void)p; (void)s; (void)f; }
static void p_motion(void *d, struct wl_pointer *p, uint32_t t, wl_fixed_t x, wl_fixed_t y) { (void)d; (void)p; (void)t; (void)x; (void)y; }
static void p_button(void *d, struct wl_pointer *p, uint32_t s, uint32_t t, uint32_t b, uint32_t st) { (void)d; (void)p; (void)s; (void)t; if (b == BTN_LEFT && st && inject_t) { lit = !lit; click_t = inject_t; inject_t = 0; } }
static void p_axis(void *d, struct wl_pointer *p, uint32_t t, uint32_t a, wl_fixed_t v) { (void)d; (void)p; (void)t; (void)a; (void)v; }
static void p_none(void *d, struct wl_pointer *p) { (void)d; (void)p; }
static void p_u(void *d, struct wl_pointer *p, uint32_t a) { (void)d; (void)p; (void)a; }
static void p_uu(void *d, struct wl_pointer *p, uint32_t a, uint32_t b) { (void)d; (void)p; (void)a; (void)b; }
static void p_ui(void *d, struct wl_pointer *p, uint32_t a, int32_t b) { (void)d; (void)p; (void)a; (void)b; }
static const struct wl_pointer_listener ptr_l = {.enter = p_enter, .leave = p_leave, .motion = p_motion, .button = p_button, .axis = p_axis, .frame = p_none, .axis_source = p_u, .axis_stop = p_uu, .axis_discrete = p_ui};
static void seat_caps(void *d, struct wl_seat *s, uint32_t c) { (void)d; if (input && (c & WL_SEAT_CAPABILITY_POINTER) && !ptr) { ptr = wl_seat_get_pointer(s); wl_pointer_add_listener(ptr, &ptr_l, NULL); } }
static void seat_name(void *d, struct wl_seat *s, const char *n) { (void)d; (void)s; (void)n; }
static const struct wl_seat_listener seat_l = {seat_caps, seat_name};
static uint32_t ms32(void) { return now() / 1000000; }
static void click(void) {
  static bool placed; uint64_t t = now();
  if (!placed) { zwlr_virtual_pointer_v1_motion_absolute(vp, ms32(), 1, 1, 2, 2); zwlr_virtual_pointer_v1_frame(vp); placed = true; }
  if (!inject_t && !click_t) {
    inject_t = t;
    zwlr_virtual_pointer_v1_button(vp, ms32(), BTN_LEFT, 1); zwlr_virtual_pointer_v1_frame(vp); zwlr_virtual_pointer_v1_button(vp, ms32(), BTN_LEFT, 0); zwlr_virtual_pointer_v1_frame(vp);
  }
}

static void o_geom(void *d, struct wl_output *o, int32_t x, int32_t y, int32_t a, int32_t b, int32_t c, const char *m, const char *n, int32_t t) { (void)d; (void)o; (void)x; (void)y; (void)a; (void)b; (void)c; (void)m; (void)n; (void)t; }
static void o_mode(void *d, struct wl_output *o, uint32_t f, int32_t w, int32_t h, int32_t r) { (void)d; (void)o; (void)f; (void)w; (void)h; (void)r; }
static void o_done(void *d, struct wl_output *o) { (void)d; (void)o; }
static void o_scale(void *d, struct wl_output *o, int32_t s) { (void)d; (void)o; (void)s; }
static void o_name(void *d, struct wl_output *o, const char *n) { (void)o; snprintf(outs[(intptr_t)d].name, sizeof outs[0].name, "%s", n); }
static void o_desc(void *d, struct wl_output *o, const char *n) { (void)d; (void)o; (void)n; }
static const struct wl_output_listener out_l = {o_geom, o_mode, o_done, o_scale, o_name, o_desc};
static void reg_add(void *d, struct wl_registry *r, uint32_t n, const char *i, uint32_t v) {
  (void)d;
#define BIND(var, iface, ver) else if (!strcmp(i, iface.name)) var = wl_registry_bind(r, n, &iface, v < ver ? v : ver)
  if (!strcmp(i, wl_output_interface.name) && nouts < 4) { outs[nouts].o = wl_registry_bind(r, n, &wl_output_interface, v < 4 ? v : 4); wl_output_add_listener(outs[nouts].o, &out_l, (void *)(intptr_t)nouts); nouts++; }
  BIND(comp, wl_compositor_interface, 4); BIND(shm, wl_shm_interface, 1); BIND(wm, xdg_wm_base_interface, 1); BIND(vpr, wp_viewporter_interface, 1);
  BIND(pres, wp_presentation_interface, 1); BIND(fsm, wp_fractional_scale_manager_v1_interface, 1); BIND(seat, wl_seat_interface, 5); BIND(vpm, zwlr_virtual_pointer_manager_v1_interface, 1);
}
static void reg_del(void *d, struct wl_registry *r, uint32_t n) { (void)d; (void)r; (void)n; }
static const struct wl_registry_listener reg_l = {reg_add, reg_del};

int main(int c, char **v) {
  const char *path = NULL;
  for (int i = 1; i < c; i++) {
    if (!strcmp(v[i], "--shm")) use_shm = true; else if (!strcmp(v[i], "--oversample")) oversample = true; else if (!strcmp(v[i], "--typing")) typing = true;
    else if (!strcmp(v[i], "--input")) input = true; else if (!strcmp(v[i], "--resize") && i + 1 < c) resize = sscanf(v[++i], "%dx%d", &full_w, &full_h) == 2;
    else if (!strcmp(v[i], "--output") && i + 1 < c) output = v[++i]; else if (!strcmp(v[i], "--frames") && i + 1 < c) path = v[++i]; else die("usage: see README.md");
  }
  if (!path || !(csv = fopen(path, "w"))) die("--frames FILE is required");
  setvbuf(csv, NULL, _IOFBF, 1 << 20); fprintf(csv, "n,begin,commit,present,lw,lh,bw,bh,scale120,gpu_ns,discarded,flags,click\n");
  signal(SIGTERM, on_signal); signal(SIGINT, on_signal);
  if (!(dpy = wl_display_connect(NULL))) die("no compositor");
  struct wl_registry *r = wl_display_get_registry(dpy); wl_registry_add_listener(r, &reg_l, NULL); wl_display_roundtrip(dpy);
  if (!comp || !shm || !wm || !vpr || !pres || !fsm) die("a required protocol is missing");  // no integer-scale fallback: the row would mean something else
  wp_presentation_add_listener(pres, &clk_l, NULL); xdg_wm_base_add_listener(wm, &wm_l, NULL);
  if (input) { if (!seat || !vpm) die("no virtual pointer"); vp = zwlr_virtual_pointer_manager_v1_create_virtual_pointer(vpm, seat); wl_seat_add_listener(seat, &seat_l, NULL); }
  wl_display_roundtrip(dpy); if (clock_id != CLOCK_MONOTONIC) die("presentation clock is not CLOCK_MONOTONIC");
  surf = wl_compositor_create_surface(comp); view = wp_viewporter_get_viewport(vpr, surf);
  wp_fractional_scale_v1_add_listener(wp_fractional_scale_manager_v1_get_fractional_scale(fsm, surf), &fs_l, NULL);
  xs = xdg_wm_base_get_xdg_surface(wm, surf); xdg_surface_add_listener(xs, &xs_l, NULL); top = xdg_surface_get_toplevel(xs); xdg_toplevel_add_listener(top, &top_l, NULL);
  char id[64]; snprintf(id, sizeof id, "fsbench%s", resize ? "-resize" : ""); xdg_toplevel_set_app_id(top, id); xdg_toplevel_set_title(top, id);
  if (!resize) { struct wl_output *o = NULL; for (int i = 0; i < nouts; i++) if (!strcmp(outs[i].name, output)) o = outs[i].o; xdg_toplevel_set_fullscreen(top, o); }
  wl_surface_commit(surf);
  uint64_t start = now(), next = start + 2000000000ull;
  while (!stop) {
    if (cb == NULL && (frame_no == 0 || starved)) { starved = false; draw(); }
    while (wl_display_prepare_read(dpy)) wl_display_dispatch_pending(dpy);
    if (cb == NULL && starved) { bool any = false; for (int i = 0; i < NBUF; i++) any |= !bufs[i].busy; if (any) { wl_display_cancel_read(dpy); continue; } }
    wl_display_flush(dpy);
    int64_t left = input ? ((int64_t)(next - now()) + 999999) / 1000000 : 1000; struct pollfd p = {wl_display_get_fd(dpy), POLLIN, 0};
    if (poll(&p, 1, left < 0 ? 0 : left) > 0) wl_display_read_events(dpy); else wl_display_cancel_read(dpy);
    if (wl_display_dispatch_pending(dpy) < 0) die("connection lost");
    if (input && now() >= next) { click(); next += CLICK_MS * 1000000ull; }
  }
  fclose(csv); return 0;
}
