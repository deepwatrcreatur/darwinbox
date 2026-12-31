// Darwinbox R03: synthetic user-space probe of buffer identity on a Linux host. No root, no kernel modules, no Apple input.
//
//   A  what each Vulkan driver says about HOST_ALLOCATION and DMA_BUF memory (import/export, linear images, modifiers)
//   B  host-pointer import of ordinary pages: the GPU uses the process's pages (xnulinux's guest-blob path, minus fki)
//   C  the same kind of pages as a real DMA-BUF through /dev/udmabuf (memfd pages only)
//   D  a GPU image exported as DMA-BUF and imported by a second VkDevice (same GPU, then the other GPUs), both directions
//   E  explicit synchronization: SYNC_FD semaphore <-> dma-buf fences
//   F  lifetime: the importer still reads after the exporter is gone; descriptors are not leaked
//   G  Wayland: linux-dmabuf feedback and whether the compositor takes the buffers (no surface, nothing is shown)
//      with --commit: two toplevels, damage and wl_buffer.release. For a private headless compositor.
//
// Result words: PASS (checked and held), FAIL (checked and did not hold), UNSUP (the driver or system says no).
#define _GNU_SOURCE
#include <errno.h>
#include <dirent.h>
#include <fcntl.h>
#include <poll.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <time.h>
#include <unistd.h>
#include <linux/dma-buf.h>
#include <linux/udmabuf.h>
#include <linux/io_uring.h>
#include <sys/syscall.h>
#include <vulkan/vulkan.h>
#include <wayland-client.h>
#include "linux-dmabuf-v1-client.h"
#include "xdg-shell-client.h"

#define W 1920u
#define H 1080u
#define FMT VK_FORMAT_B8G8R8A8_UNORM
#define DRM_XRGB8888 0x34325258u
#define DRM_ARGB8888 0x34325241u
#define HOSTBIT VK_EXTERNAL_MEMORY_HANDLE_TYPE_HOST_ALLOCATION_BIT_EXT
#define DMABIT VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT
#define DIE(...) do { fprintf(stderr, __VA_ARGS__); fputc('\n', stderr); exit(2); } while (0)
#define CK(x) do { VkResult r_ = (x); if (r_) DIE("%s:%d %s = %d", __FILE__, __LINE__, #x, r_); } while (0)

static int fails;
static void result(const char *word, const char *fmt, ...) {
  va_list ap; va_start(ap, fmt); printf("  %-5s ", word); vprintf(fmt, ap); putchar('\n'); va_end(ap);
  if (!strcmp(word, "FAIL")) fails++;
}

static VkInstance inst;
typedef struct {
  VkPhysicalDevice pd; VkDevice dev; VkQueue q; uint32_t qf; VkCommandPool pool; char name[256];
  int host, dma, mod, sem, foreign; VkDeviceSize hostalign;
  PFN_vkGetMemoryFdKHR getfd; PFN_vkGetMemoryFdPropertiesKHR fdprops; PFN_vkGetMemoryHostPointerPropertiesEXT hostprops;
  PFN_vkGetImageDrmFormatModifierPropertiesEXT modprops; PFN_vkGetSemaphoreFdKHR semget; PFN_vkImportSemaphoreFdKHR semimp;
} Dev;

static int has(VkExtensionProperties *e, uint32_t n, const char *s) {
  for (uint32_t i = 0; i < n; i++) if (!strcmp(e[i].extensionName, s)) return 1;
  return 0;
}
static Dev mkdev(VkPhysicalDevice pd) {
  Dev d = {.pd = pd};
  VkPhysicalDeviceExternalMemoryHostPropertiesEXT hp = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_MEMORY_HOST_PROPERTIES_EXT};
  VkPhysicalDeviceProperties2 p = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, &hp};
  static VkExtensionProperties e[512]; uint32_t n = 512;
  vkEnumerateDeviceExtensionProperties(pd, NULL, &n, e);
  d.host = has(e, n, "VK_EXT_external_memory_host");
  d.dma = has(e, n, "VK_EXT_external_memory_dma_buf") && has(e, n, "VK_KHR_external_memory_fd");
  d.mod = has(e, n, "VK_EXT_image_drm_format_modifier");
  d.sem = has(e, n, "VK_KHR_external_semaphore_fd");
  d.foreign = has(e, n, "VK_EXT_queue_family_foreign");
  if (!d.host) p.pNext = NULL;
  vkGetPhysicalDeviceProperties2(pd, &p);
  snprintf(d.name, sizeof d.name, "%s", p.properties.deviceName);
  d.hostalign = d.host ? hp.minImportedHostPointerAlignment : 0;
  const char *x[8]; uint32_t nx = 0;
  if (d.host) x[nx++] = "VK_EXT_external_memory_host";
  if (d.dma) { x[nx++] = "VK_EXT_external_memory_dma_buf"; x[nx++] = "VK_KHR_external_memory_fd"; }
  if (d.mod) x[nx++] = "VK_EXT_image_drm_format_modifier";
  if (d.sem) x[nx++] = "VK_KHR_external_semaphore_fd";
  if (d.foreign) x[nx++] = "VK_EXT_queue_family_foreign";
  VkQueueFamilyProperties qf[16]; uint32_t nq = 16;
  vkGetPhysicalDeviceQueueFamilyProperties(pd, &nq, qf);
  while (d.qf < nq && !(qf[d.qf].queueFlags & VK_QUEUE_GRAPHICS_BIT)) d.qf++;
  if (d.qf == nq) DIE("no graphics queue");
  float prio = 1;
  VkDeviceQueueCreateInfo qc = {VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueFamilyIndex = d.qf, .queueCount = 1, .pQueuePriorities = &prio};
  VkDeviceCreateInfo dc = {VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .queueCreateInfoCount = 1, .pQueueCreateInfos = &qc,
    .enabledExtensionCount = nx, .ppEnabledExtensionNames = x};
  CK(vkCreateDevice(pd, &dc, NULL, &d.dev));
  vkGetDeviceQueue(d.dev, d.qf, 0, &d.q);
  VkCommandPoolCreateInfo pc = {VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, .queueFamilyIndex = d.qf};
  CK(vkCreateCommandPool(d.dev, &pc, NULL, &d.pool));
#define G(f, s) d.f = (void *)vkGetDeviceProcAddr(d.dev, s)
  G(getfd, "vkGetMemoryFdKHR"); G(fdprops, "vkGetMemoryFdPropertiesKHR"); G(hostprops, "vkGetMemoryHostPointerPropertiesEXT");
  G(modprops, "vkGetImageDrmFormatModifierPropertiesEXT"); G(semget, "vkGetSemaphoreFdKHR"); G(semimp, "vkImportSemaphoreFdKHR");
  return d;
}
static void rmdev(Dev *d) { vkDeviceWaitIdle(d->dev); vkDestroyCommandPool(d->dev, d->pool, NULL); vkDestroyDevice(d->dev, NULL); d->dev = NULL; }

static int memtype(Dev *d, uint32_t bits, VkMemoryPropertyFlags want) {
  VkPhysicalDeviceMemoryProperties m; vkGetPhysicalDeviceMemoryProperties(d->pd, &m);
  for (uint32_t i = 0; i < m.memoryTypeCount; i++) if ((bits >> i & 1) && (m.memoryTypes[i].propertyFlags & want) == want) return (int)i;
  return -1;
}
static VkCommandBuffer begin(Dev *d) {
  VkCommandBufferAllocateInfo a = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = d->pool, .commandBufferCount = 1};
  VkCommandBuffer c; CK(vkAllocateCommandBuffers(d->dev, &a, &c));
  VkCommandBufferBeginInfo b = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO}; CK(vkBeginCommandBuffer(c, &b)); return c;
}
static VkResult try_run(Dev *d, VkCommandBuffer c, VkSemaphore wait, VkSemaphore signal, int idle) {
  CK(vkEndCommandBuffer(c));
  VkPipelineStageFlags st = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
  VkSubmitInfo s = {VK_STRUCTURE_TYPE_SUBMIT_INFO, .waitSemaphoreCount = !!wait, .pWaitSemaphores = &wait, .pWaitDstStageMask = &st,
    .commandBufferCount = 1, .pCommandBuffers = &c, .signalSemaphoreCount = !!signal, .pSignalSemaphores = &signal};
  VkResult r = vkQueueSubmit(d->q, 1, &s, 0);
  return r || !idle ? r : vkQueueWaitIdle(d->q);
}
static void run(Dev *d, VkCommandBuffer c, VkSemaphore wait, VkSemaphore signal, int idle) { CK(try_run(d, c, wait, signal, idle)); }

typedef struct { VkBuffer b; VkDeviceMemory m; uint32_t *p; VkDeviceSize size; } Buf;
static const char *stage;   // the call that refused the last import_buf
static Buf staging(Dev *d, VkDeviceSize size) {
  Buf b = {.size = size};
  VkBufferCreateInfo c = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = size, .usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT};
  CK(vkCreateBuffer(d->dev, &c, NULL, &b.b));
  VkMemoryRequirements r; vkGetBufferMemoryRequirements(d->dev, b.b, &r);
  int t = memtype(d, r.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT | VK_MEMORY_PROPERTY_HOST_CACHED_BIT);
  if (t < 0) t = memtype(d, r.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
  VkMemoryAllocateInfo a = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = r.size, .memoryTypeIndex = (uint32_t)t};
  CK(vkAllocateMemory(d->dev, &a, NULL, &b.m)); CK(vkBindBufferMemory(d->dev, b.b, b.m, 0));
  CK(vkMapMemory(d->dev, b.m, 0, VK_WHOLE_SIZE, 0, (void **)&b.p));
  return b;
}
static void rmbuf(Dev *d, Buf *b) { vkDestroyBuffer(d->dev, b->b, NULL); vkFreeMemory(d->dev, b->m, NULL); }

// A buffer over memory that is not Vulkan's: a host pointer (ptr) or a dma-buf (fd, taken over on success).
static VkResult import_buf(Dev *d, void *ptr, int fd, VkDeviceSize size, Buf *out) {
  VkExternalMemoryHandleTypeFlagBits type = ptr ? HOSTBIT : DMABIT;
  VkExternalMemoryBufferCreateInfo e = {VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_BUFFER_CREATE_INFO, .handleTypes = type};
  VkBufferCreateInfo c = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, &e, .size = size, .usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT};
  Buf b = {.size = size}; VkResult r; stage = "vkCreateBuffer";
  if ((r = vkCreateBuffer(d->dev, &c, NULL, &b.b))) return r;
  VkMemoryRequirements q; vkGetBufferMemoryRequirements(d->dev, b.b, &q);
  uint32_t bits; stage = ptr ? "vkGetMemoryHostPointerPropertiesEXT" : "vkGetMemoryFdPropertiesKHR";
  if (ptr) { VkMemoryHostPointerPropertiesEXT h = {VK_STRUCTURE_TYPE_MEMORY_HOST_POINTER_PROPERTIES_EXT}; r = d->hostprops(d->dev, type, ptr, &h); bits = h.memoryTypeBits; }
  else { VkMemoryFdPropertiesKHR h = {VK_STRUCTURE_TYPE_MEMORY_FD_PROPERTIES_KHR}; r = d->fdprops(d->dev, type, fd, &h); bits = h.memoryTypeBits; }
  int t = r ? -1 : memtype(d, bits & q.memoryTypeBits, 0);
  if (t < 0) { vkDestroyBuffer(d->dev, b.b, NULL); return r ? r : VK_ERROR_FEATURE_NOT_PRESENT; }
  VkImportMemoryHostPointerInfoEXT hi = {VK_STRUCTURE_TYPE_IMPORT_MEMORY_HOST_POINTER_INFO_EXT, .handleType = type, .pHostPointer = ptr};
  VkImportMemoryFdInfoKHR fi = {VK_STRUCTURE_TYPE_IMPORT_MEMORY_FD_INFO_KHR, .handleType = type, .fd = fd};
  stage = "vkAllocateMemory";
  VkMemoryAllocateInfo a = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, ptr ? (void *)&hi : (void *)&fi, size, (uint32_t)t};
  if ((r = vkAllocateMemory(d->dev, &a, NULL, &b.m))) { vkDestroyBuffer(d->dev, b.b, NULL); return r; }
  CK(vkBindBufferMemory(d->dev, b.b, b.m, 0)); *out = b; return VK_SUCCESS;
}

// The CPU writes the pages and the GPU reads them; the GPU writes the pages and the CPU reads them. No copy to or from `pages`
// is made by this process, so both can only hold where the GPU works on these pages (or a driver mirrors them, which it may not).
static void alias_check(Dev *d, Buf *b, uint32_t *pages, int dmafd, const char *what) {
  size_t n = b->size / 4, bad1 = 0, bad2 = 0; Buf s = staging(d, b->size);
  struct dma_buf_sync sy = {DMA_BUF_SYNC_START | DMA_BUF_SYNC_RW};
  if (dmafd >= 0) ioctl(dmafd, DMA_BUF_IOCTL_SYNC, &sy);
  for (size_t i = 0; i < n; i++) pages[i] = (uint32_t)(i * 2654435761u);
  sy.flags = DMA_BUF_SYNC_END | DMA_BUF_SYNC_RW; if (dmafd >= 0) ioctl(dmafd, DMA_BUF_IOCTL_SYNC, &sy);
  VkCommandBuffer c = begin(d); VkBufferCopy r = {0, 0, b->size};
  vkCmdCopyBuffer(c, b->b, s.b, 1, &r);
  VkMemoryBarrier m = {VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT, .dstAccessMask = VK_ACCESS_HOST_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT};
  vkCmdPipelineBarrier(c, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &m, 0, 0, 0, 0);
  run(d, c, 0, 0, 1);
  for (size_t i = 0; i < n; i++) bad1 += s.p[i] != (uint32_t)(i * 2654435761u);
  c = begin(d); vkCmdFillBuffer(c, b->b, 0, b->size, 0xD0BB0C03u);
  vkCmdPipelineBarrier(c, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &m, 0, 0, 0, 0);
  run(d, c, 0, 0, 1);
  sy.flags = DMA_BUF_SYNC_START | DMA_BUF_SYNC_READ; if (dmafd >= 0) ioctl(dmafd, DMA_BUF_IOCTL_SYNC, &sy);
  for (size_t i = 0; i < n; i++) bad2 += pages[i] != 0xD0BB0C03u;
  sy.flags = DMA_BUF_SYNC_END | DMA_BUF_SYNC_READ; if (dmafd >= 0) ioctl(dmafd, DMA_BUF_IOCTL_SYNC, &sy);
  result(bad1 || bad2 ? "FAIL" : "PASS", "%s: CPU write->GPU read %zu/%zu wrong, GPU write->CPU read %zu/%zu wrong", what, bad1, n, bad2, n);
  rmbuf(d, &s);
}

typedef struct { uint64_t mod; VkFormatFeatureFlags feat; uint32_t planes; VkExternalMemoryFeatureFlags ext; } Mod;
static uint32_t mods(Dev *d, Mod *out, uint32_t max) {
  VkDrmFormatModifierPropertiesListEXT l = {VK_STRUCTURE_TYPE_DRM_FORMAT_MODIFIER_PROPERTIES_LIST_EXT};
  VkFormatProperties2 f = {VK_STRUCTURE_TYPE_FORMAT_PROPERTIES_2, &l};
  if (!d->mod || !d->dma) return 0;
  vkGetPhysicalDeviceFormatProperties2(d->pd, FMT, &f);
  VkDrmFormatModifierPropertiesEXT *p = calloc(l.drmFormatModifierCount, sizeof *p); l.pDrmFormatModifierProperties = p;
  vkGetPhysicalDeviceFormatProperties2(d->pd, FMT, &f);
  uint32_t n = 0;
  for (uint32_t i = 0; i < l.drmFormatModifierCount && n < max; i++) {
    VkPhysicalDeviceImageDrmFormatModifierInfoEXT mi = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGE_DRM_FORMAT_MODIFIER_INFO_EXT, .drmFormatModifier = p[i].drmFormatModifier};
    VkPhysicalDeviceExternalImageFormatInfo ei = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_IMAGE_FORMAT_INFO, &mi, DMABIT};
    VkPhysicalDeviceImageFormatInfo2 ii = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGE_FORMAT_INFO_2, &ei, FMT, VK_IMAGE_TYPE_2D, VK_IMAGE_TILING_DRM_FORMAT_MODIFIER_EXT,
      VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, 0};
    VkExternalImageFormatProperties ep = {VK_STRUCTURE_TYPE_EXTERNAL_IMAGE_FORMAT_PROPERTIES};
    VkImageFormatProperties2 ip = {VK_STRUCTURE_TYPE_IMAGE_FORMAT_PROPERTIES_2, &ep};
    VkResult r = vkGetPhysicalDeviceImageFormatProperties2(d->pd, &ii, &ip);
    out[n++] = (Mod){p[i].drmFormatModifier, p[i].drmFormatModifierTilingFeatures, p[i].drmFormatModifierPlaneCount, r ? 0 : ep.externalMemoryProperties.externalMemoryFeatures};
  }
  free(p); return n;
}
static const char *ie(VkExternalMemoryFeatureFlags f) {
  int i = !!(f & VK_EXTERNAL_MEMORY_FEATURE_IMPORTABLE_BIT), e = !!(f & VK_EXTERNAL_MEMORY_FEATURE_EXPORTABLE_BIT);
  return i && e ? "import+export" : i ? "import only" : e ? "export only" : "none";
}

static void caps(Dev *d) {
  printf("\n[A] %s\n", d->name);
  printf("  ext: external_memory_host=%d(align %llu) dma_buf+fd=%d drm_format_modifier=%d external_semaphore_fd=%d queue_family_foreign=%d\n",
    d->host, (unsigned long long)d->hostalign, d->dma, d->mod, d->sem, d->foreign);
  VkExternalMemoryHandleTypeFlagBits t[2] = {HOSTBIT, DMABIT}; const char *tn[2] = {"HOST_ALLOCATION", "DMA_BUF"};
  for (int i = 0; i < 2; i++) {
    if (!(i ? d->dma : d->host)) { printf("  buffer %s: extension absent\n", tn[i]); continue; }
    VkPhysicalDeviceExternalBufferInfo bi = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_BUFFER_INFO, .usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, .handleType = t[i]};
    VkExternalBufferProperties bp = {VK_STRUCTURE_TYPE_EXTERNAL_BUFFER_PROPERTIES};
    vkGetPhysicalDeviceExternalBufferProperties(d->pd, &bi, &bp);
    printf("  buffer %s: %s; an import is re-exportable as DMA_BUF: %s (exportFromImportedHandleTypes %#x)\n", tn[i], ie(bp.externalMemoryProperties.externalMemoryFeatures),
      bp.externalMemoryProperties.exportFromImportedHandleTypes & DMABIT ? "yes" : "no", bp.externalMemoryProperties.exportFromImportedHandleTypes);
  }
  struct { VkImageUsageFlags u; const char *n; } us[] = {{VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, "transfer"},
    {VK_IMAGE_USAGE_SAMPLED_BIT, "sampled"}, {VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT, "color-attachment"}};
  for (int i = 0; d->host && i < 3; i++) {
    VkPhysicalDeviceExternalImageFormatInfo ei = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_IMAGE_FORMAT_INFO, NULL, HOSTBIT};
    VkPhysicalDeviceImageFormatInfo2 ii = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGE_FORMAT_INFO_2, &ei, FMT, VK_IMAGE_TYPE_2D, VK_IMAGE_TILING_LINEAR, us[i].u, 0};
    VkExternalImageFormatProperties ep = {VK_STRUCTURE_TYPE_EXTERNAL_IMAGE_FORMAT_PROPERTIES};
    VkImageFormatProperties2 ip = {VK_STRUCTURE_TYPE_IMAGE_FORMAT_PROPERTIES_2, &ep};
    VkResult r = vkGetPhysicalDeviceImageFormatProperties2(d->pd, &ii, &ip);
    printf("  linear BGRA8 image over HOST_ALLOCATION, %s: %s\n", us[i].n, r ? "not supported" : ie(ep.externalMemoryProperties.externalMemoryFeatures));
  }
  Mod m[64]; uint32_t n = mods(d, m, 64);
  for (uint32_t i = 0; i < n; i++) printf("  BGRA8 modifier %#018llx planes %u color-attachment %d: %s\n", (unsigned long long)m[i].mod, m[i].planes,
    !!(m[i].feat & VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT), ie(m[i].ext));
}

typedef struct { VkImage i; VkDeviceMemory m; uint64_t mod; VkSubresourceLayout l; } Img;
static VkResult mkimg(Dev *d, uint64_t mod, const Img *from, int fd, Img *out) {   // from/fd: import; else allocate for export
  VkImageUsageFlags u = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
  VkSubresourceLayout pl = {0}; if (from) { pl.offset = from->l.offset; pl.rowPitch = from->l.rowPitch; }
  VkImageDrmFormatModifierExplicitCreateInfoEXT ex = {VK_STRUCTURE_TYPE_IMAGE_DRM_FORMAT_MODIFIER_EXPLICIT_CREATE_INFO_EXT, NULL, mod, 1, &pl};
  VkImageDrmFormatModifierListCreateInfoEXT li = {VK_STRUCTURE_TYPE_IMAGE_DRM_FORMAT_MODIFIER_LIST_CREATE_INFO_EXT, NULL, 1, &mod};
  VkExternalMemoryImageCreateInfo e = {VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO, from ? (void *)&ex : (void *)&li, DMABIT};
  VkImageCreateInfo c = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, &e, .imageType = VK_IMAGE_TYPE_2D, .format = FMT, .extent = {W, H, 1}, .mipLevels = 1,
    .arrayLayers = 1, .samples = 1, .tiling = VK_IMAGE_TILING_DRM_FORMAT_MODIFIER_EXT, .usage = u};
  Img m = {.mod = mod}; VkResult r;
  if ((r = vkCreateImage(d->dev, &c, NULL, &m.i))) return r;
  VkMemoryRequirements q; vkGetImageMemoryRequirements(d->dev, m.i, &q);
  uint32_t bits = q.memoryTypeBits;
  if (from) { VkMemoryFdPropertiesKHR h = {VK_STRUCTURE_TYPE_MEMORY_FD_PROPERTIES_KHR}; if ((r = d->fdprops(d->dev, DMABIT, fd, &h))) goto no; bits &= h.memoryTypeBits; }
  int t = from ? memtype(d, bits, 0) : memtype(d, bits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
  if (t < 0) { r = VK_ERROR_FEATURE_NOT_PRESENT; goto no; }
  VkMemoryDedicatedAllocateInfo de = {VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO, .image = m.i};
  VkExportMemoryAllocateInfo xi = {VK_STRUCTURE_TYPE_EXPORT_MEMORY_ALLOCATE_INFO, &de, DMABIT};
  int dupd = from ? fcntl(fd, F_DUPFD_CLOEXEC, 3) : -1;
  VkImportMemoryFdInfoKHR im = {VK_STRUCTURE_TYPE_IMPORT_MEMORY_FD_INFO_KHR, &de, DMABIT, dupd};
  VkMemoryAllocateInfo a = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, from ? (void *)&im : (void *)&xi, q.size, (uint32_t)t};
  if ((r = vkAllocateMemory(d->dev, &a, NULL, &m.m))) { if (dupd >= 0) close(dupd); goto no; }
  if ((r = vkBindImageMemory(d->dev, m.i, m.m, 0))) { vkFreeMemory(d->dev, m.m, NULL); goto no; }
  VkImageSubresource s = {VK_IMAGE_ASPECT_MEMORY_PLANE_0_BIT_EXT, 0, 0}; vkGetImageSubresourceLayout(d->dev, m.i, &s, &m.l);
  *out = m; return VK_SUCCESS;
no: vkDestroyImage(d->dev, m.i, NULL); return r;
}
static void rmimg(Dev *d, Img *m) { vkDestroyImage(d->dev, m->i, NULL); vkFreeMemory(d->dev, m->m, NULL); }
static void bar(Dev *d, VkCommandBuffer c, VkImage i, int first, int acquire) {   // ownership to/from whatever is outside this device
  uint32_t out = d->foreign ? VK_QUEUE_FAMILY_FOREIGN_EXT : VK_QUEUE_FAMILY_EXTERNAL;
  VkImageMemoryBarrier b = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .srcAccessMask = acquire ? 0 : VK_ACCESS_MEMORY_WRITE_BIT,
    .dstAccessMask = acquire ? VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT : 0,
    .oldLayout = first ? VK_IMAGE_LAYOUT_UNDEFINED : VK_IMAGE_LAYOUT_GENERAL, .newLayout = VK_IMAGE_LAYOUT_GENERAL,
    .srcQueueFamilyIndex = first ? VK_QUEUE_FAMILY_IGNORED : acquire ? out : d->qf, .dstQueueFamilyIndex = first ? VK_QUEUE_FAMILY_IGNORED : acquire ? d->qf : out,
    .image = i, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
  vkCmdPipelineBarrier(c, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, 0, 0, 0, 1, &b);
}
static void draw(Dev *d, Img *m, Buf *s, int first, VkRect2D r) {   // the producer's "rendering": a pattern from its own staging memory
  VkCommandBuffer c = begin(d); bar(d, c, m->i, first, 1);
  VkBufferImageCopy k = {.bufferOffset = ((VkDeviceSize)r.offset.y * W + r.offset.x) * 4, .bufferRowLength = W, .bufferImageHeight = H,
    .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .imageOffset = {r.offset.x, r.offset.y, 0}, .imageExtent = {r.extent.width, r.extent.height, 1}};
  vkCmdCopyBufferToImage(c, s->b, m->i, VK_IMAGE_LAYOUT_GENERAL, 1, &k); bar(d, c, m->i, 0, 0); run(d, c, 0, 0, 1);
}
static VkResult readback(Dev *d, Img *m, Buf *s, VkSemaphore wait) {
  VkCommandBuffer c = begin(d); bar(d, c, m->i, 0, 1);
  VkBufferImageCopy k = {.bufferRowLength = W, .bufferImageHeight = H, .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .imageExtent = {W, H, 1}};
  vkCmdCopyImageToBuffer(c, m->i, VK_IMAGE_LAYOUT_GENERAL, s->b, 1, &k); bar(d, c, m->i, 0, 0); return try_run(d, c, wait, 0, 1);
}
static uint32_t pix(uint32_t x, uint32_t y) { return (x * 2654435761u) ^ (y * 40503u + 0x9e37u); }
#define FULL (VkRect2D){{0, 0}, {W, H}}
#define DAMAGE (VkRect2D){{601, 333}, {250, 123}}
static int inside(uint32_t x, uint32_t y) { VkRect2D r = DAMAGE; return x - r.offset.x < r.extent.width && y - r.offset.y < r.extent.height; }

// This process's amdgpu memory by placement: a cross-device attach that moves the buffer shows here.
static void amdmem(const char *when) {
  DIR *dir = opendir("/proc/self/fdinfo"); struct dirent *e; char seen[64][32]; int ns = 0; unsigned long long v = 0, g = 0; int any = 0;
  while (dir && (e = readdir(dir))) {
    char p[300], l[256], id[32] = ""; int amd = 0; unsigned long long a = 0, b = 0, x; snprintf(p, sizeof p, "/proc/self/fdinfo/%s", e->d_name);
    FILE *f = fopen(p, "r"); if (!f) continue;
    while (fgets(l, sizeof l, f)) { if (strstr(l, "drm-driver:\tamdgpu")) amd = 1; sscanf(l, "drm-client-id: %31s", id);
      if (sscanf(l, "drm-memory-vram: %llu", &x) == 1) a = x;
      if (sscanf(l, "drm-memory-gtt: %llu", &x) == 1) b = x; }
    fclose(f); int dup = 0; for (int i = 0; i < ns; i++) dup |= !strcmp(seen[i], id);
    if (amd && !dup && ns < 64) { snprintf(seen[ns++], 32, "%s", id); v += a; g += b; any = 1; }
  }
  if (dir) closedir(dir);
  if (any) printf("        amdgpu fdinfo %s: vram %llu KiB, gtt %llu KiB\n", when, v, g);
}
static int nfds(void) { int n = 0; DIR *d = opendir("/proc/self/fd"); while (d && readdir(d)) n++; if (d) closedir(d); return n; }

static int exportfd(Dev *d, VkDeviceMemory m) {
  VkMemoryGetFdInfoKHR g = {VK_STRUCTURE_TYPE_MEMORY_GET_FD_INFO_KHR, NULL, m, DMABIT}; int fd = -1;
  return d->getfd(d->dev, &g, &fd) ? -1 : fd;
}
static void share(Dev *a, VkPhysicalDevice bpd, uint64_t mod, int same) {
  Dev b = mkdev(bpd); Img ia, ib; VkResult r;
  printf("\n[D] %s -> %s%s, modifier %#llx\n", a->name, b.name, same ? " (second VkDevice)" : "", (unsigned long long)mod);
  if ((r = mkimg(a, mod, NULL, -1, &ia))) { result("UNSUP", "exportable image: VkResult %d", r); rmdev(&b); return; }
  int fd = exportfd(a, ia.m), fd2 = exportfd(a, ia.m); struct stat s1, s2;
  if (fd < 0) { result("FAIL", "vkGetMemoryFdKHR"); goto out; }
  fstat(fd, &s1); fstat(fd2, &s2); char ln[64] = ""; char pn[64]; snprintf(pn, sizeof pn, "/proc/self/fd/%d", fd); if (readlink(pn, ln, 63) < 0) ln[0] = 0;
  printf("        fd is %s, size %lld, offset %llu, stride %llu, inode %s across two exports\n", ln, (long long)lseek(fd, 0, SEEK_END),
    (unsigned long long)ia.l.offset, (unsigned long long)ia.l.rowPitch, s1.st_ino == s2.st_ino ? "equal" : "different");
  if (fd2 >= 0) close(fd2);
  Buf sa = staging(a, W * H * 4);
  for (uint32_t y = 0; y < H; y++) for (uint32_t x = 0; x < W; x++) sa.p[y * W + x] = pix(x, y);
  draw(a, &ia, &sa, 1, FULL);
  amdmem("before import");
  if ((r = mkimg(&b, mod, &ia, fd, &ib))) { result("UNSUP", "import on %s: VkResult %d", b.name, r); goto out1; }
  Buf sb = staging(&b, W * H * 4); size_t bad = 0;
  if ((r = readback(&b, &ib, &sb, 0))) { result("UNSUP", "import succeeded, but the importer's first GPU use of it failed: VkResult %d", r); rmbuf(&b, &sb); rmimg(&b, &ib); goto out1; }
  amdmem("after importer use");
  for (uint32_t y = 0; y < H; y++) for (uint32_t x = 0; x < W; x++) bad += sb.p[y * W + x] != pix(x, y);
  result(bad ? "FAIL" : "PASS", "importer reads the exporter's frame: %zu/%u pixels wrong", bad, W * H);
  for (uint32_t i = 0; i < W * H; i++) sb.p[i] = 0xff00aa55u;
  draw(&b, &ib, &sb, 0, DAMAGE); memset(sa.p, 0, W * H * 4); CK(readback(a, &ia, &sa, 0)); bad = 0;
  for (uint32_t y = 0; y < H; y++) for (uint32_t x = 0; x < W; x++) bad += sa.p[y * W + x] != (inside(x, y) ? 0xff00aa55u : pix(x, y));
  result(bad ? "FAIL" : "PASS", "importer writes a 250x123 rectangle, exporter sees it and nothing else: %zu wrong", bad);
  // F: the exporter goes, the importer keeps the memory
  rmbuf(a, &sa); rmimg(a, &ia); close(fd); memset(sb.p, 0, W * H * 4); CK(readback(&b, &ib, &sb, 0)); bad = 0;
  for (uint32_t y = 0; y < H; y++) for (uint32_t x = 0; x < W; x++) bad += sb.p[y * W + x] != (inside(x, y) ? 0xff00aa55u : pix(x, y));
  result(bad ? "FAIL" : "PASS", "exporter image, memory and fd freed; importer still reads the frame: %zu wrong", bad);
  rmbuf(&b, &sb); rmimg(&b, &ib); rmdev(&b); return;
out1: rmbuf(a, &sa);
out: if (fd >= 0) close(fd); rmimg(a, &ia); rmdev(&b);
}

static void syncs(Dev *a) {
  printf("\n[E] explicit sync on %s\n", a->name);
  if (!a->sem) { result("UNSUP", "no VK_KHR_external_semaphore_fd"); return; }
  VkPhysicalDeviceExternalSemaphoreInfo si = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_SEMAPHORE_INFO, NULL, VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_SYNC_FD_BIT};
  VkExternalSemaphoreProperties sp = {VK_STRUCTURE_TYPE_EXTERNAL_SEMAPHORE_PROPERTIES};
  vkGetPhysicalDeviceExternalSemaphoreProperties(a->pd, &si, &sp);
  if ((sp.externalSemaphoreFeatures & 3) != 3) { result("UNSUP", "SYNC_FD semaphore features %#x", sp.externalSemaphoreFeatures); return; }
  Dev b = mkdev(a->pd); Img ia, ib; VkResult r = mkimg(a, 0, NULL, -1, &ia);
  if (r) { result("UNSUP", "exportable linear image: %d", r); rmdev(&b); return; }
  int fd = exportfd(a, ia.m); if (fd < 0 || (r = mkimg(&b, 0, &ia, fd, &ib))) { result("UNSUP", "import: %d", r); rmdev(&b); return; }
  VkExportSemaphoreCreateInfo xe = {VK_STRUCTURE_TYPE_EXPORT_SEMAPHORE_CREATE_INFO, NULL, VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_SYNC_FD_BIT};
  VkSemaphoreCreateInfo sc = {VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO, &xe}; VkSemaphore sa, sb; CK(vkCreateSemaphore(a->dev, &sc, NULL, &sa));
  sc.pNext = NULL; CK(vkCreateSemaphore(b.dev, &sc, NULL, &sb));
  VkCommandBuffer c = begin(a); bar(a, c, ia.i, 1, 1); VkImageSubresourceRange all = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
  VkMemoryBarrier mb = {VK_STRUCTURE_TYPE_MEMORY_BARRIER, NULL, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_TRANSFER_WRITE_BIT};
  for (int i = 0; i < 400; i++) { VkClearColorValue v = {.float32 = {i == 399 ? 1 : 0, 0, i == 399 ? 1 : 0, 1}};   // long enough to be caught pending
    vkCmdClearColorImage(c, ia.i, VK_IMAGE_LAYOUT_GENERAL, &v, 1, &all);
    vkCmdPipelineBarrier(c, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &mb, 0, 0, 0, 0); }
  bar(a, c, ia.i, 0, 0); run(a, c, 0, sa, 0);
  VkSemaphoreGetFdInfoKHR gi = {VK_STRUCTURE_TYPE_SEMAPHORE_GET_FD_INFO_KHR, NULL, sa, VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_SYNC_FD_BIT}; int sf = -1;
  CK(a->semget(a->dev, &gi, &sf));
  struct pollfd p = {sf, POLLIN, 0}; int pending = sf >= 0 && poll(&p, 1, 0) == 0;
  printf("        sync_file fd %s, %s right after submit\n", sf >= 0 ? "exported" : "-1 (already signalled)", pending ? "pending" : "signalled");
  struct dma_buf_import_sync_file in = {DMA_BUF_SYNC_WRITE, sf}; int ri = ioctl(fd, DMA_BUF_IOCTL_IMPORT_SYNC_FILE, &in), ei = errno;
  struct dma_buf_export_sync_file ex = {DMA_BUF_SYNC_READ, -1}; int rx = ioctl(fd, DMA_BUF_IOCTL_EXPORT_SYNC_FILE, &ex), ee = errno;
  result(ri ? "UNSUP" : "PASS", "DMA_BUF_IOCTL_IMPORT_SYNC_FILE: %s", ri ? strerror(ei) : "producer's fence attached to the dma-buf");
  result(rx ? "UNSUP" : "PASS", "DMA_BUF_IOCTL_EXPORT_SYNC_FILE: %s", rx ? strerror(ee) : "consumer's fence taken from the dma-buf");
  int wf = !ri && !rx ? ex.fd : fcntl(sf, F_DUPFD_CLOEXEC, 3);
  VkImportSemaphoreFdInfoKHR im = {VK_STRUCTURE_TYPE_IMPORT_SEMAPHORE_FD_INFO_KHR, NULL, sb, VK_SEMAPHORE_IMPORT_TEMPORARY_BIT, VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_SYNC_FD_BIT, wf};
  CK(b.semimp(b.dev, &im)); Buf s = staging(&b, W * H * 4); CK(readback(&b, &ib, &s, sb)); size_t bad = 0;
  for (uint32_t i = 0; i < W * H; i++) bad += s.p[i] != 0xffff00ffu;
  result(bad ? "FAIL" : "PASS", "consumer waits on that fence on its GPU queue and reads the last of 400 clears: %zu wrong", bad);
  vkQueueWaitIdle(a->q); if (sf >= 0) close(sf); close(fd); rmbuf(&b, &s); vkDestroySemaphore(b.dev, sb, NULL); vkDestroySemaphore(a->dev, sa, NULL);
  rmimg(&b, &ib); rmimg(a, &ia); rmdev(&b);
}

static int udmabuf(size_t size, uint32_t **map) {
  int u = open("/dev/udmabuf", O_RDWR | O_CLOEXEC); if (u < 0) return -1;
  int m = memfd_create("r03", MFD_ALLOW_SEALING | MFD_CLOEXEC); if (m < 0 || ftruncate(m, size) || fcntl(m, F_ADD_SEALS, F_SEAL_SHRINK)) DIE("memfd");
  struct udmabuf_create c = {.memfd = m, .flags = UDMABUF_FLAGS_CLOEXEC, .offset = 0, .size = size};
  int fd = ioctl(u, UDMABUF_CREATE, &c), e = errno; *map = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, m, 0);
  close(u); close(m); errno = e; return fd;
}

// ---- Wayland
static struct zwp_linux_dmabuf_v1 *dm; static uint32_t dmver; static struct wl_compositor *comp; static struct xdg_wm_base *wm;
static dev_t maindev; static int nformats, ntranche; static struct { uint32_t f, pad; uint64_t m; } *tab; static uint32_t tabn; static int linear_ok;
static void g_add(void *u, struct wl_registry *r, uint32_t n, const char *i, uint32_t v) {
  static const char *want[] = {"zwp_linux_dmabuf_v1", "wp_linux_drm_syncobj_manager_v1", "wp_viewporter", "wp_fractional_scale_manager_v1", "wp_presentation",
    "wp_color_manager_v1", "wp_alpha_modifier_v1", "xdg_wm_base", "wl_subcompositor"};
  for (size_t k = 0; k < sizeof want / sizeof *want; k++) if (!strcmp(i, want[k])) printf("  global %s v%u\n", i, v);
  if (!strcmp(i, "zwp_linux_dmabuf_v1")) dm = wl_registry_bind(r, n, &zwp_linux_dmabuf_v1_interface, dmver = v < 4 ? v : 4);
  if (!strcmp(i, "wl_compositor")) comp = wl_registry_bind(r, n, &wl_compositor_interface, 4);
  if (!strcmp(i, "xdg_wm_base")) wm = wl_registry_bind(r, n, &xdg_wm_base_interface, 1);
}
static void g_rm(void *u, struct wl_registry *r, uint32_t n) {}
static const struct wl_registry_listener rl = {g_add, g_rm};
static void fb_done(void *u, struct zwp_linux_dmabuf_feedback_v1 *f) {}
static void fb_table(void *u, struct zwp_linux_dmabuf_feedback_v1 *f, int32_t fd, uint32_t size) { tab = mmap(NULL, size, PROT_READ, MAP_PRIVATE, fd, 0); tabn = tab == MAP_FAILED ? 0 : size / 16; close(fd); }
static void fb_main(void *u, struct zwp_linux_dmabuf_feedback_v1 *f, struct wl_array *a) { memcpy(&maindev, a->data, sizeof maindev); }
static void fb_tdone(void *u, struct zwp_linux_dmabuf_feedback_v1 *f) { ntranche++; }
static void fb_tdev(void *u, struct zwp_linux_dmabuf_feedback_v1 *f, struct wl_array *a) {}
static void fb_tfmt(void *u, struct zwp_linux_dmabuf_feedback_v1 *f, struct wl_array *a) {
  uint16_t *i; wl_array_for_each(i, a) if (*i < tabn) { nformats++; if (tab[*i].f == DRM_XRGB8888 && tab[*i].m == 0) linear_ok = 1; } }
static void fb_flags(void *u, struct zwp_linux_dmabuf_feedback_v1 *f, uint32_t x) {}
static const struct zwp_linux_dmabuf_feedback_v1_listener fl = {fb_done, fb_table, fb_main, fb_tdone, fb_tdev, fb_tfmt, fb_flags};
static int pstate; static struct wl_buffer *pbuf;
static void p_ok(void *u, struct zwp_linux_buffer_params_v1 *p, struct wl_buffer *b) { pstate = 1; pbuf = b; }
static void p_no(void *u, struct zwp_linux_buffer_params_v1 *p) { pstate = 2; pbuf = NULL; }
static const struct zwp_linux_buffer_params_v1_listener pl = {p_ok, p_no};
static struct wl_buffer *offer(struct wl_display *dpy, int fd, uint32_t off, uint32_t stride, uint64_t mod, const char *what) {
  struct zwp_linux_buffer_params_v1 *p = zwp_linux_dmabuf_v1_create_params(dm); pstate = 0;
  zwp_linux_buffer_params_v1_add_listener(p, &pl, NULL); zwp_linux_buffer_params_v1_add(p, fd, 0, off, stride, mod >> 32, (uint32_t)mod);
  zwp_linux_buffer_params_v1_create(p, W, H, DRM_XRGB8888, 0);
  while (!pstate) if (wl_display_dispatch(dpy) < 0) DIE("wayland: %s", strerror(wl_display_get_error(dpy)));
  zwp_linux_buffer_params_v1_destroy(p);
  result(pstate == 1 ? "PASS" : "UNSUP", "%s, stride %u, modifier %#llx: compositor %s", what, stride, (unsigned long long)mod, pstate == 1 ? "made a wl_buffer" : "refused");
  return pbuf;
}
static int released, configured;
static void b_rel(void *u, struct wl_buffer *b) { released++; }
static const struct wl_buffer_listener bl = {b_rel};
static void x_conf(void *u, struct xdg_surface *s, uint32_t n) { xdg_surface_ack_configure(s, n); configured++; }
static const struct xdg_surface_listener xl = {x_conf};
static void t_conf(void *u, struct xdg_toplevel *t, int32_t w, int32_t h, struct wl_array *a) {}
static void t_close(void *u, struct xdg_toplevel *t) {}
static const struct xdg_toplevel_listener tl = {t_conf, t_close};
static void w_ping(void *u, struct xdg_wm_base *w, uint32_t n) { xdg_wm_base_pong(w, n); }
static const struct xdg_wm_base_listener wl_ = {w_ping};
static int frames; static void f_done(void *u, struct wl_callback *c, uint32_t t) { frames++; wl_callback_destroy(c); }
static const struct wl_callback_listener cl = {f_done};

static int wait_for(struct wl_display *dpy, int *what, int until) {   // events until *what reaches `until`; 0 after 5 s without
  struct timespec a, b; clock_gettime(CLOCK_MONOTONIC, &a);
  while (*what < until) {
    while (wl_display_prepare_read(dpy)) wl_display_dispatch_pending(dpy);
    wl_display_flush(dpy); struct pollfd p = {wl_display_get_fd(dpy), POLLIN, 0};
    if (poll(&p, 1, 100) > 0) wl_display_read_events(dpy); else wl_display_cancel_read(dpy);
    if (wl_display_dispatch_pending(dpy) < 0) DIE("wayland: %s, protocol error %d", strerror(errno), wl_display_get_error(dpy));
    clock_gettime(CLOCK_MONOTONIC, &b); if (b.tv_sec - a.tv_sec > 5) return 0;
  }
  return 1;
}

static void wayland(Dev *d, uint32_t n, int commit) {
  printf("\n[G] Wayland\n"); struct wl_display *dpy = wl_display_connect(NULL);
  if (!dpy) { result("UNSUP", "no compositor"); return; }
  struct wl_registry *r = wl_display_get_registry(dpy); wl_registry_add_listener(r, &rl, NULL); wl_display_roundtrip(dpy);
  if (!dm) { result("UNSUP", "no zwp_linux_dmabuf_v1"); return; }
  if (dmver >= 4) { struct zwp_linux_dmabuf_feedback_v1 *f = zwp_linux_dmabuf_v1_get_default_feedback(dm);
    zwp_linux_dmabuf_feedback_v1_add_listener(f, &fl, NULL); wl_display_roundtrip(dpy);
    printf("  default feedback: main device %u:%u, %d tranches, %d format/modifier pairs, XRGB8888+LINEAR listed: %d\n", major(maindev), minor(maindev), ntranche, nformats, linear_ok); }
  struct wl_buffer *keep[8]; int nk = 0; Img im[8]; Dev *own[8];
  for (uint32_t i = 0; i < n; i++) {
    Mod m[64]; uint32_t nm = mods(&d[i], m, 64); int tiled = 0;
    for (uint32_t k = 0; k < nm; k++) {
      if (m[k].planes != 1 || !(m[k].ext & VK_EXTERNAL_MEMORY_FEATURE_EXPORTABLE_BIT) || (m[k].mod && tiled) || nk == 8) continue;
      if (mkimg(&d[i], m[k].mod, NULL, -1, &im[nk])) continue;
      if (m[k].mod) tiled = 1;
      int fd = exportfd(&d[i], im[nk].m); char w[120]; snprintf(w, sizeof w, "image of %.40s", d[i].name);
      struct wl_buffer *b = offer(dpy, fd, im[nk].l.offset, im[nk].l.rowPitch, m[k].mod, w); close(fd);
      if (b) { own[nk] = &d[i]; keep[nk++] = b; } else rmimg(&d[i], &im[nk]);
    }
  }
  uint32_t *map; int u = udmabuf(((size_t)W * H * 4 + 4095) & ~4095ul, &map);
  if (u >= 0) { struct wl_buffer *b = offer(dpy, u, 0, W * 4, 0, "udmabuf over memfd pages"); if (b) wl_buffer_destroy(b); close(u); }
  if (commit && nk && comp && wm) {
    xdg_wm_base_add_listener(wm, &wl_, NULL); struct wl_surface *s[2]; struct xdg_surface *x[2]; struct xdg_toplevel *t[2];
    for (int i = 0; i < 2; i++) { s[i] = wl_compositor_create_surface(comp); x[i] = xdg_wm_base_get_xdg_surface(wm, s[i]); xdg_surface_add_listener(x[i], &xl, NULL);
      t[i] = xdg_surface_get_toplevel(x[i]); xdg_toplevel_add_listener(t[i], &tl, NULL); xdg_toplevel_set_title(t[i], i ? "r03 window B" : "r03 window A"); wl_surface_commit(s[i]); }
    if (!wait_for(dpy, &configured, 2)) { result("FAIL", "%d of 2 toplevels configured in 5 s", configured); commit = 0; }
    for (int i = 0; i < nk; i++) wl_buffer_add_listener(keep[i], &bl, NULL);
    int commits = 0;
    for (int f = 0; commit && f < 12; f++) { int before = frames;
      for (int i = 0; i < 2; i++) { wl_callback_add_listener(wl_surface_frame(s[i]), &cl, NULL); wl_surface_attach(s[i], keep[(f + i) % nk], 0, 0);
        VkRect2D dr = DAMAGE; wl_surface_damage_buffer(s[i], f ? dr.offset.x : 0, f ? dr.offset.y : 0, f ? dr.extent.width : W, f ? dr.extent.height : H); wl_surface_commit(s[i]); commits++; }
      if (!wait_for(dpy, &frames, before + 2)) { result("FAIL", "commit round %d: %d of 2 frame callbacks in 5 s", f, frames - before); break; } }
    for (int i = 0; i < 2; i++) { wl_surface_attach(s[i], NULL, 0, 0); wl_surface_commit(s[i]); }
    wl_display_roundtrip(dpy); wl_display_roundtrip(dpy);
    result(released ? "PASS" : "FAIL", "two toplevels, %d dma-buf commits, %d frame callbacks, %d wl_buffer.release events, no protocol error", commits, frames, released);
  }
  for (int i = 0; i < nk; i++) { wl_buffer_destroy(keep[i]); rmimg(own[i], &im[i]); }
  wl_display_roundtrip(dpy); wl_display_disconnect(dpy);
}

// Pages a driver put into a shared file mapping (VM_MIXEDMAP, anon inode): the nearest a process gets without a module to the
// mapping of fki's "xnu-foreign" descriptor. The ring's submission entries, never submitted. NULL: not available.
static uint32_t *driver_pages(size_t size, int *fd) {
  struct io_uring_params p = {.flags = IORING_SETUP_CQSIZE, .cq_entries = 32768};
  *fd = (int)syscall(SYS_io_uring_setup, (unsigned)(size / sizeof(struct io_uring_sqe)), &p); if (*fd < 0) return NULL;
  void *m = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, *fd, IORING_OFF_SQES);
  if (m == MAP_FAILED) { close(*fd); return NULL; }
  return m;
}
static void vmflags(const void *p, char *out, size_t n) {   // VmFlags of p's mapping: "mm" VM_MIXEDMAP, "pf" VM_PFNMAP, "io" VM_IO
  char l[512]; int in = 0; FILE *f = fopen("/proc/self/smaps", "r"); snprintf(out, n, "?");
  while (f && fgets(l, sizeof l, f)) { unsigned long a, b; if (sscanf(l, "%lx-%lx ", &a, &b) == 2) in = (unsigned long)p >= a && (unsigned long)p < b;
    else if (in && !strncmp(l, "VmFlags: ", 9)) { l[strcspn(l, "\n")] = 0; snprintf(out, n, "%s", l + 9); break; } }
  if (f) fclose(f);
}

int main(int argc, char **argv) {
  int commit = argc > 1 && !strcmp(argv[1], "--commit"); setvbuf(stdout, NULL, _IOLBF, 0);
  VkApplicationInfo app = {VK_STRUCTURE_TYPE_APPLICATION_INFO, .pApplicationName = "r03", .apiVersion = VK_API_VERSION_1_2};
  VkInstanceCreateInfo ic = {VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo = &app}; CK(vkCreateInstance(&ic, NULL, &inst));
  VkPhysicalDevice pd[8]; uint32_t n = 8; vkEnumeratePhysicalDevices(inst, &n, pd); Dev d[8];
  for (uint32_t i = 0; i < n; i++) { d[i] = mkdev(pd[i]); caps(&d[i]); }
  if (!commit) {
    const size_t size = 1u << 20;
    for (uint32_t i = 0; i < n; i++) {
      printf("\n[B] host-pointer import on %s\n", d[i].name); Buf b; VkResult r;
      for (int k = 0; k < 3 && d[i].host; k++) {
        int mf = k == 1 ? memfd_create("r03", MFD_CLOEXEC) : -1; if (k == 1 && ftruncate(mf, size)) DIE("ftruncate");
        uint32_t *p = k == 2 ? driver_pages(size, &mf) : mmap(NULL, size, PROT_READ | PROT_WRITE, k ? MAP_SHARED : MAP_PRIVATE | MAP_ANONYMOUS, mf, 0);
        if (!p) { result("UNSUP", "no driver-made file mapping to try: %s", strerror(errno)); continue; }
        memset(p, 0, size); char vf[128], what[220]; vmflags(p, vf, sizeof vf);
        snprintf(what, sizeof what, "%s [%s]", k == 2 ? "driver-inserted pages of an anon-inode file" : k ? "shared memfd pages" : "private anonymous pages", vf);
        if ((r = import_buf(&d[i], p, -1, size, &b))) result("UNSUP", "%s: %s = %d", what, stage, r);
        else { alias_check(&d[i], &b, p, -1, what); rmbuf(&d[i], &b); }
        munmap(p, size); if (k) close(mf);
      }
      printf("[C] udmabuf import on %s\n", d[i].name); uint32_t *p; int u = d[i].dma ? udmabuf(size, &p) : -1;
      if (u < 0) { result("UNSUP", "%s", d[i].dma ? strerror(errno) : "no dma-buf import"); continue; }
      int u2 = fcntl(u, F_DUPFD_CLOEXEC, 3);
      if ((r = import_buf(&d[i], NULL, u2, size, &b))) { result("UNSUP", "udmabuf: %s = %d", stage, r); close(u2); }
      else { alias_check(&d[i], &b, p, u, "udmabuf over memfd pages"); rmbuf(&d[i], &b); }
      munmap(p, size); close(u);
    }
    int warm = 0, base = 0;
    for (uint32_t i = 0; i < n; i++) {
      Mod m[64]; uint32_t nm = mods(&d[i], m, 64); int tiled = 0;
      for (uint32_t k = 0; k < nm; k++) {
        if (m[k].planes != 1 || !(m[k].ext & VK_EXTERNAL_MEMORY_FEATURE_EXPORTABLE_BIT) || (m[k].mod && tiled)) continue;
        if (m[k].mod) tiled = 1;
        share(&d[i], pd[i], m[k].mod, 1);
        if (!m[k].mod) for (uint32_t j = 0; j < n; j++) if (j != i) { Mod o[64]; uint32_t no = mods(&d[j], o, 64);
          for (uint32_t z = 0; z < no; z++) if (o[z].mod == 0 && (o[z].ext & VK_EXTERNAL_MEMORY_FEATURE_IMPORTABLE_BIT)) share(&d[i], pd[j], 0, 0); }
      }
    }
    for (uint32_t i = 0; i < n; i++) if (d[i].dma && d[i].mod) syncs(&d[i]);
    printf("\n[F] descriptors after repeated share cycles\n");
    for (uint32_t i = 0; i < n; i++) if (d[i].dma && d[i].mod) {
      fflush(stdout); int so = dup(1), nul = open("/dev/null", O_WRONLY); dup2(nul, 1); close(nul);
      share(&d[i], pd[i], 0, 1); warm = nfds(); for (int k = 0; k < 10; k++) share(&d[i], pd[i], 0, 1); base = nfds();
      fflush(stdout); dup2(so, 1); close(so);
      result(base == warm ? "PASS" : "FAIL", "%s: %d open after 1 cycle, %d after 11", d[i].name, warm, base);
    }
  }
  wayland(d, n, commit);
  for (uint32_t i = 0; i < n; i++) rmdev(&d[i]);
  vkDestroyInstance(inst, NULL); printf("\n%s (%d failed)\n", fails ? "FAIL" : "DONE", fails); return !!fails;
}
