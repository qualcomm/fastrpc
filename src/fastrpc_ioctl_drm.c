// Copyright (c) Qualcomm Technologies, Inc. and/or its subsidiaries.
// SPDX-License-Identifier: BSD-3-Clause-Clear

#include "AEEStdErr.h"
#include "HAP_farf.h"
#include "fastrpc_internal.h"
#include "fastrpc_notif.h"
#include "remote.h"
#include "fastrpc_ioctl_drm.h"
#include "fastrpc_mem.h"
#include "rpcmem_internal.h"
#include <sys/ioctl.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/mman.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>

/*
 * Alignment used for individual scratch-buffer slices (see
 * scratch_gem_alloc()). This intentionally matches FASTRPC_ALIGN
 * (128 bytes), identical to the upstream fastrpc path (fastrpc_ioctl.c),
 * which packs multiple small buffer arguments tightly within a single
 * physical page. The kernel computes each argument's physical page
 * descriptor purely from its own GEM offset + length, so
 * slices are free to share a physical page with other slices; there is no
 * requirement for each slice to start on its own page. Using 128-byte
 * alignment instead of a full page per slice avoids wasting up to
 * (PAGE_SIZE - 1) bytes of scratch-buffer space for every small/scalar
 * argument (e.g. a 4-byte length or an 8-byte result), which matters since
 * the vast majority of "direct" buffer arguments are only a few bytes long.
 */
#define QDA_SCRATCH_ALIGN 128
#define QDA_SCRATCH_ALIGN_UP(x) (((x) + (QDA_SCRATCH_ALIGN - 1)) & ~(QDA_SCRATCH_ALIGN - 1))

/* Page granularity used for the scratch GEM's tail padding (see below). */
#define QDA_SCRATCH_PAGE_SIZE 4096

/*
 * fastrpc_scratch_wc_drain() - Drain userspace write-combine buffers before
 * handing the scratch buffer to the DSP.
 *
 * scratch_gem_alloc() backs the scratch buffer with a QDA GEM object, i.e.
 * dma_alloc_coherent() memory, which dma_mmap_coherent() maps into user space
 * as write-combine (Normal Non-Cacheable) on ARM.  The IN-data memcpy() into a
 * scratch slice
 * may therefore leave bytes sitting in a CPU write-combine buffer.  The QDA
 * driver's dma_wmb() runs in a different context/CPU and does not guarantee
 * that this userspace WC buffer has drained, so the DSP can observe stale
 * data on the first invoke (a subsequent rpmsg retry appears to work only
 * because the WC buffer has drained by then).
 *
 * A Data Synchronization Barrier forces all prior memory writes to complete
 * (drain the WC buffer to memory) before the DRM_IOCTL_QDA_REMOTE_INVOKE ioctl makes
 * the buffer visible to the DSP.
 */
static inline void fastrpc_scratch_wc_drain(void) {
#if defined(__aarch64__)
  __asm__ __volatile__("dsb sy" ::: "memory");
#elif defined(__arm__)
  __asm__ __volatile__("dsb" ::: "memory");
#else
  __sync_synchronize();
#endif
}

static int import_fd_to_gem_handle(int dev, int fd, uint32_t *handle_out);
static int close_gem_handle(int dev, uint32_t handle);
static int alloc_gem_handle(int dev, size_t size, uint32_t *handle_out);
static int scratch_gem_alloc(int dev, size_t size, uint32_t *handle_out,
                             void **virt_out);
static void scratch_gem_free(int dev, uint32_t handle, void *virt, size_t size);

/*
 * The kernel names a DSP mapping by the map_handle DRM_IOCTL_QDA_REMOTE_MMAP
 * returns, and DRM_IOCTL_QDA_REMOTE_MUNMAP takes only that handle. The
 * callers of ioctl_munmap() still describe a mapping the legacy way, by fd
 * and/or the address the DSP returned, so this table translates between the
 * two. An entry is added only once the kernel has made the mapping, and is
 * removed only once the kernel has dropped it.
 */
struct qda_map_entry {
  struct qda_map_entry *next;
  int dev;
  uint32_t request;
  int fd;
  uint64_t vaddrout;
  uint32_t map_handle;
};

static struct qda_map_entry *qda_map_list;
static pthread_mutex_t qda_map_mut = PTHREAD_MUTEX_INITIALIZER;

static int qda_map_add(int dev, uint32_t request, int fd, uint64_t vaddrout,
                       uint32_t map_handle)
{
  struct qda_map_entry *e = calloc(1, sizeof(*e));

  if (!e)
    return -1;

  e->dev = dev;
  e->request = request;
  e->fd = fd;
  e->vaddrout = vaddrout;
  e->map_handle = map_handle;

  pthread_mutex_lock(&qda_map_mut);
  e->next = qda_map_list;
  qda_map_list = e;
  pthread_mutex_unlock(&qda_map_mut);

  return 0;
}

/*
 * Take the entry matching @request on @dev off the list. A MEM_MAP mapping is
 * matched by fd and, when @match_vaddr is set, by address; a plain MMAP
 * mapping by address alone. The caller owns the entry afterwards and either
 * frees it or puts it back with qda_map_put_back().
 */
static struct qda_map_entry *qda_map_take(int dev, uint32_t request, int fd,
                                          uint64_t vaddr, int match_vaddr)
{
  struct qda_map_entry **pp, *e = NULL;

  pthread_mutex_lock(&qda_map_mut);
  for (pp = &qda_map_list; *pp; pp = &(*pp)->next) {
    struct qda_map_entry *cur = *pp;

    if (cur->dev != dev || cur->request != request)
      continue;
    if (request == QDA_REQUEST_MEM_MAP &&
        (cur->fd != fd || (match_vaddr && cur->vaddrout != vaddr)))
      continue;
    if (request == QDA_REQUEST_MMAP && cur->vaddrout != vaddr)
      continue;

    *pp = cur->next;
    e = cur;
    break;
  }
  pthread_mutex_unlock(&qda_map_mut);

  return e;
}

static void qda_map_put_back(struct qda_map_entry *e)
{
  pthread_mutex_lock(&qda_map_mut);
  e->next = qda_map_list;
  qda_map_list = e;
  pthread_mutex_unlock(&qda_map_mut);
}

static int qda_unmap_handle(int dev, uint32_t map_handle)
{
  struct drm_qda_mem_unmap unmap;

  memset(&unmap, 0, sizeof(unmap));
  unmap.map_handle = map_handle;

  return ioctl(dev, DRM_IOCTL_QDA_REMOTE_MUNMAP, &unmap);
}

/*
 * import_fd_to_gem_handle() - Import a DMA-BUF fd into the QDA device as a GEM handle
 *
 * The driver only accepts GEM handles in ioctl structures.  This helper
 * performs the fd→handle import (DRM_IOCTL_PRIME_FD_TO_HANDLE) so that
 * any DMA-BUF fd obtained from fdlist can be translated before an ioctl call.
 * The caller must release the handle with close_gem_handle() after the ioctl.
 *
 * Returns 0 on success, -errno on failure.
 */
static int import_fd_to_gem_handle(int dev, int fd, uint32_t *handle_out)
{
  struct drm_prime_handle ph;

  memset(&ph, 0, sizeof(ph));
  ph.fd = fd;
  ph.handle = 0;

  if (ioctl(dev, DRM_IOCTL_PRIME_FD_TO_HANDLE, &ph) != 0)
    return -1;

  *handle_out = ph.handle;
  return 0;
}

/*
 * close_gem_handle() - Release a GEM handle imported for a single ioctl call
 *
 * Imported handles (from import_fd_to_gem_handle) must be closed after use
 * to avoid leaking handle table entries in the driver.
 */
static int close_gem_handle(int dev, uint32_t handle)
{
  struct drm_gem_close gc;

  memset(&gc, 0, sizeof(gc));
  gc.handle = handle;
  return ioctl(dev, DRM_IOCTL_GEM_CLOSE, &gc);
}

/*
 * scratch_gem_alloc() - Allocate and mmap a scratch GEM on the invoke device fd
 *
 * The scratch buffer MUST be created on the very same DRM file (@dev) that
 * issues DRM_IOCTL_QDA_REMOTE_INVOKE.
 *
 * The QDA driver assigns one SMMU context bank per drm_file (see
 * qda_open()/qda_memory_manager_assign_device()), and a buffer's DSP-visible
 * address carries the stream ID of the bank it was allocated from -- the
 * driver folds that stream ID in when it packs an address into a message.
 * Consequently, a scratch buffer allocated from any *other* fd -- e.g.
 * rpcmem's global qdafd, which is opened on a different device node and/or a
 * different thread than the invoke fd -- belongs to a different context bank
 * than the invoke session, so the address handed to the DSP names that other
 * bank and the DSP translates those pages in the wrong context.
 *
 * Allocating here on @dev places the scratch buffer in exactly the same IOMMU
 * context as ctx->msg (the message GEM, which the driver creates with the
 * invoke file_priv).  That is precisely why the process_direct_buffer() path --
 * which carries data inside the message GEM -- has always worked, while the
 * fd/handle path did not.  It also removes the PRIME export/import round-trip
 * entirely.
 *
 * One extra page is added to the allocation so that the page-aligned range
 * calculate_page_aligned_size() derives for the final slice can never extend
 * past the end of the GEM object.  Only @size bytes are mmapped.
 *
 * Returns 0 on success, -1 on failure.
 */
static int scratch_gem_alloc(int dev, size_t size, uint32_t *handle_out,
                             void **virt_out)
{
  struct drm_qda_gem_create gem_create;
  struct drm_qda_gem_mmap_offset mmap_offset;
  void *virt;

  memset(&gem_create, 0, sizeof(gem_create));
  gem_create.size = size + QDA_SCRATCH_PAGE_SIZE;
  if (ioctl(dev, DRM_IOCTL_QDA_GEM_CREATE, &gem_create) != 0) {
    FARF(ERROR, "%s: DRM_IOCTL_QDA_GEM_CREATE failed for size %zu (errno %d)",
         __func__, size, errno);
    return -1;
  }

  memset(&mmap_offset, 0, sizeof(mmap_offset));
  mmap_offset.handle = gem_create.handle;
  if (ioctl(dev, DRM_IOCTL_QDA_GEM_MMAP_OFFSET, &mmap_offset) != 0) {
    FARF(ERROR,
         "%s: DRM_IOCTL_QDA_GEM_MMAP_OFFSET failed for handle %u (errno %d)",
         __func__, gem_create.handle, errno);
    close_gem_handle(dev, gem_create.handle);
    return -1;
  }

  virt = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, dev,
              (off_t)mmap_offset.offset);
  if (virt == MAP_FAILED) {
    FARF(ERROR, "%s: mmap failed for handle %u, size %zu (errno %d)",
         __func__, gem_create.handle, size, errno);
    close_gem_handle(dev, gem_create.handle);
    return -1;
  }

  *handle_out = gem_create.handle;
  *virt_out = virt;
  return 0;
}

/*
 * alloc_gem_handle() - Allocate a GEM object on @dev without mapping it
 *
 * For a mapping the DSP backs with memory the caller never touches from the
 * CPU, so there is nothing to mmap: only the handle is needed, to name the
 * buffer in the mapping request.  The allocation lands in @dev's context
 * bank, which is the one the mapping request is issued from.
 *
 * Returns 0 on success, -1 on failure.
 */
static int alloc_gem_handle(int dev, size_t size, uint32_t *handle_out)
{
  struct drm_qda_gem_create gem_create;

  memset(&gem_create, 0, sizeof(gem_create));
  gem_create.size = size;
  if (ioctl(dev, DRM_IOCTL_QDA_GEM_CREATE, &gem_create) != 0) {
    FARF(ERROR, "%s: DRM_IOCTL_QDA_GEM_CREATE failed for size %zu (errno %d)",
         __func__, size, errno);
    return -1;
  }

  *handle_out = gem_create.handle;
  return 0;
}

/*
 * scratch_gem_free() - Unmap and release a scratch GEM allocated on @dev
 */
static void scratch_gem_free(int dev, uint32_t handle, void *virt, size_t size)
{
  if (virt)
    munmap(virt, size);
  if (handle)
    close_gem_handle(dev, handle);
}

/* Returns the name of the domain based on the following
 ADSP/CDSP - Return accel device node
 */
const char *get_secure_domain_name(int domain_id) {
  const char *name;
  int domain = GET_DOMAIN_FROM_EFFEC_DOMAIN_ID(domain_id);

  switch (domain) {
  case ADSP_DOMAIN_ID:
    name = ADSPRPC_DEVICE;  /* /dev/accel/accel0 */
    break;
  case CDSP_DOMAIN_ID:
    name = CDSPRPC_DEVICE;  /* /dev/accel/accel1 */
    break;
  default:
    /* For unsupported domains, fallback to ADSP */
    name = ADSPRPC_DEVICE;
    break;
  }
  return name;
}

/*
 * ioctl_invoke() - Issue a FastRPC invoke ioctl to the QDA DRM driver.
 *
 * Scratch buffer for "direct"/inline FastRPC buffer arguments
 * ============================================================
 * Buffer arguments that do not carry a caller-supplied dma-buf fd
 * (fastrpc_invoke_args[i].fd <= 0) need to be backed by DMA-capable memory
 * so the driver can map them to the DSP.  A single contiguous scratch GEM is
 * allocated on this invoke fd for every ioctl_invoke() call that needs one.
 * Each such argument gets a 128-byte-aligned slice of this buffer:
 *
 *   - IN  buffers: caller data is copied into the slice before the ioctl.
 *   - OUT buffers: driver-written data is copied back to the caller after
 *                  the ioctl completes.
 *
 * Unlike the upstream fastrpc driver (which accepts a dma-buf fd directly
 * on each invoke arg), the QDA driver only accepts GEM handles.  The scratch
 * buffer is therefore allocated directly as a GEM object on this same @dev fd
 * (see scratch_gem_alloc()), giving a single GEM handle shared by every
 * scratch-backed argument in this call and guaranteeing it lives in the invoke
 * session's IOMMU context.  Caller-supplied fds are imported individually per
 * argument.  All handles are released again before returning.
 *
 * A fresh scratch buffer is allocated per call and freed before returning,
 * keeping its lifetime strictly bounded to a single invoke.
 */
int ioctl_invoke(int dev, int req, remote_handle handle, uint32_t sc, void *pra,
                 int *fds, unsigned int *attrs, unsigned int *crc,
                 uint64_t *perf_kernel, uint64_t *perf_dsp) {
  int ioErr = AEE_SUCCESS;
  struct drm_qda_invoke_args invoke = {0};
  struct fastrpc_invoke_args *fastrpc_args = (struct fastrpc_invoke_args *)pra;
  struct drm_qda_fastrpc_invoke_args *qda_args = NULL;
  uint8_t *scratch_used = NULL;
  void *scratch_buf = NULL;
  uint32_t scratch_gem_handle = 0;
  int num_bufs = 0;
  int num_inbufs = 0;
  int i;
  size_t scratch_needed = 0;
  size_t scratch_off = 0;

  /* Calculate number of buffer arguments from scalars (in + out) */
  num_inbufs = (sc >> 16) & 0xff;
  num_bufs = num_inbufs + ((sc >> 8) & 0xff);

  if (num_bufs > 0 && fastrpc_args) {
    qda_args = (struct drm_qda_fastrpc_invoke_args *)calloc(num_bufs, sizeof(struct drm_qda_fastrpc_invoke_args));
    if (!qda_args)
      return AEE_ENOMEMORY;

    scratch_used = (uint8_t *)calloc(num_bufs, sizeof(uint8_t));
    if (!scratch_used) {
      free(qda_args);
      return AEE_ENOMEMORY;
    }

    /*
     * First pass: calculate total scratch space needed for buffer
     * arguments that have no caller-supplied fd.  Each slice is rounded
     * up to QDA_SCRATCH_ALIGN so that adjacent slices remain properly
     * aligned.
     */
    for (i = 0; i < num_bufs; i++) {
      if (fastrpc_args[i].fd <= 0 && fastrpc_args[i].length > 0) {
        scratch_needed += QDA_SCRATCH_ALIGN_UP(fastrpc_args[i].length);
      }
    }

    if (scratch_needed > 0) {
      /*
       * Allocate a single contiguous scratch GEM on this invoke fd.  This
       * keeps the buffer in the invoke session's context bank, the same one
       * the driver's message GEM comes from, which is required because the
       * address the DSP is given carries that bank's stream ID.
       */
      if (scratch_gem_alloc(dev, scratch_needed, &scratch_gem_handle,
                            &scratch_buf) != 0) {
        FARF(ERROR, "%s: Failed to allocate scratch GEM of size %zu",
             __func__, scratch_needed);
        ioErr = AEE_ENOMEMORY;
        goto bail;
      }
    }

    /*
     * Second pass: populate qda_args with GEM handle + byte offset.  For
     * args with a valid caller fd, import that fd to its own GEM handle and
     * derive the offset from the buffer's registered base address.  For args
     * without fd, use the corresponding scratch slice's offset in the shared
     * scratch GEM, and copy IN data if needed.
     */
    for (i = 0; i < num_bufs; i++) {
      qda_args[i].offset = 0;
      qda_args[i].length = fastrpc_args[i].length;
      qda_args[i].attr   = fastrpc_args[i].attr;
      qda_args[i].handle = 0;

      if (fastrpc_args[i].fd <= 0 && fastrpc_args[i].length > 0) {
        void *slice = (uint8_t *)scratch_buf + scratch_off;

        qda_args[i].handle = scratch_gem_handle;
        qda_args[i].offset = scratch_off;

        /* IN buffer: copy caller data into the scratch slice before the ioctl */
        if (i < num_inbufs && fastrpc_args[i].ptr) {
          memcpy(slice, (void *)(uintptr_t)fastrpc_args[i].ptr,
                 (size_t)fastrpc_args[i].length);
        }

        scratch_used[i] = 1;
        scratch_off += QDA_SCRATCH_ALIGN_UP(fastrpc_args[i].length);
      } else if (fastrpc_args[i].fd > 0) {
        void *base = NULL;
        int nova = 0, battr = 0, bfd = -1;

        if (fdlist_fd_from_buf((void *)(uintptr_t)fastrpc_args[i].ptr,
                               (int)fastrpc_args[i].length, &nova, &base,
                               &battr, &bfd) != 0 ||
            bfd != fastrpc_args[i].fd || !base) {
          FARF(ERROR, "%s: buffer %p (fd %d) is not a registered buffer",
               __func__, (void *)(uintptr_t)fastrpc_args[i].ptr,
               fastrpc_args[i].fd);
          ioErr = AEE_EBADPARM;
          goto bail;
        }
        qda_args[i].offset = fastrpc_args[i].ptr - (uint64_t)(uintptr_t)base;

        if (import_fd_to_gem_handle(dev, fastrpc_args[i].fd, &qda_args[i].handle) != 0) {
          FARF(ERROR, "%s: Failed to import fd %d to GEM handle", __func__,
               fastrpc_args[i].fd);
          ioErr = AEE_EFAILED;
          goto bail;
        }
      }
    }
  }

  invoke.handle = handle;
  invoke.sc = sc;
  invoke.args = (uint64_t)(uintptr_t)qda_args;

  /*
   * Ensure all IN-data written into the write-combine scratch mapping above
   * has drained to memory before the DSP reads it via DRM_IOCTL_QDA_REMOTE_INVOKE.
   * Only required when a scratch buffer was actually used for this call.
   */
  if (scratch_buf)
    fastrpc_scratch_wc_drain();

  if (req >= INVOKE && req <= INVOKE_FD)
    ioErr = ioctl(dev, DRM_IOCTL_QDA_REMOTE_INVOKE, &invoke);
  else
    ioErr = AEE_EUNSUPPORTED;

  if (ioErr != 0) {
    FARF(ERROR, "%s: DRM_IOCTL_QDA_REMOTE_INVOKE failed ioErr=%d errno=%d",
         __func__, ioErr, errno);
  }

  /* Copy OUT buffers backed by the scratch pool back to the caller */
  if (ioErr == 0 && scratch_used) {
    for (i = num_inbufs; i < num_bufs; i++) {
      if (scratch_used[i] && fastrpc_args[i].ptr && fastrpc_args[i].length > 0) {
        memcpy((void *)(uintptr_t)fastrpc_args[i].ptr,
               (uint8_t *)scratch_buf + qda_args[i].offset,
               (size_t)fastrpc_args[i].length);
      }
    }
  }

bail:
  if (scratch_gem_handle || scratch_buf)
    scratch_gem_free(dev, scratch_gem_handle, scratch_buf, scratch_needed);
  if (scratch_used)
    free(scratch_used);

  /* Close per-argument GEM handles imported for caller-supplied fds */
  if (qda_args) {
    for (i = 0; i < num_bufs; i++) {
      if (fastrpc_args[i].fd > 0 && qda_args[i].handle)
        close_gem_handle(dev, qda_args[i].handle);
    }
    free(qda_args);
  }

  return ioErr;
}

int ioctl_init(int dev, uint32_t flags, int attr, unsigned char *shell, int shelllen,
               int shellfd, char *mem, int memlen, int memfd, int tessiglen) {
  int ioErr = 0;
  struct drm_qda_init_create init = {0};
  struct drm_qda_remote_attach attach = {0};
  uint32_t filehandle = 0;
  void *elf_virt = NULL;
  size_t elf_len = 0;

  switch (flags) {
  case FASTRPC_INIT_ATTACH:
    attach.pd_type = QDA_ATTACH_ROOT_PD;
    ioErr = ioctl(dev, DRM_IOCTL_QDA_REMOTE_SESSION_ATTACH, &attach);
    break;
  case FASTRPC_INIT_ATTACH_SENSORS:
    attach.pd_type = QDA_ATTACH_SENSORS_PD;
    ioErr = ioctl(dev, DRM_IOCTL_QDA_REMOTE_SESSION_ATTACH, &attach);
    break;
  case FASTRPC_INIT_CREATE_STATIC:
    /*
     * memlen is unused: the kernel takes the Audio PD heap from the DT.
     * The name is carried inline; @attach is zeroed, so the bytes past
     * @namelen are already zero as the kernel requires.
     */
    if (!shell || shelllen <= 0 || (size_t)shelllen > sizeof(attach.name)) {
      FARF(ERROR, "ERROR: %s Invalid static PD name length %d", __func__, shelllen);
      return AEE_EBADPARM;
    }
    attach.pd_type = QDA_ATTACH_AUDIO_PD;
    memcpy(attach.name, shell, (size_t)shelllen);
    attach.namelen = shelllen;
    ioErr = ioctl(dev, DRM_IOCTL_QDA_REMOTE_SESSION_ATTACH, &attach);
    break;
  case FASTRPC_INIT_CREATE:
    /*
     * The ELF must live in a buffer of this session: a buffer from rpcmem
     * belongs to another fd (and IOMMU context bank) and is refused by the
     * driver.  Stage the image in a scratch GEM allocated on @dev.
     */
    if (!shell || shelllen <= 0 ||
        scratch_gem_alloc(dev, (size_t)shelllen, &filehandle, &elf_virt) != 0) {
      FARF(ERROR, "ERROR: %s Failed to stage ELF (len %d) in a GEM buffer",
           __func__, shelllen);
      return AEE_EFAILED;
    }
    elf_len = (size_t)shelllen;
    memcpy(elf_virt, shell, elf_len);
    fastrpc_scratch_wc_drain();
    init.filelen = shelllen;
    init.filehandle = filehandle;
    init.attrs = attr;
    init.siglen = tessiglen;
    ioErr = ioctl(dev, DRM_IOCTL_QDA_REMOTE_SESSION_CREATE, &init);
    {
      int saved_errno = errno;

      scratch_gem_free(dev, filehandle, elf_virt, elf_len);
      errno = saved_errno;
    }
    break;
  default:
    FARF(ERROR, "ERROR: %s Invalid init flags passed %d", __func__, flags);
    ioErr = AEE_EBADPARM;
    break;
  }

  return ioErr;
}

int ioctl_invoke2_response(int dev, fastrpc_async_jobid *jobid,
                           remote_handle *handle, uint32_t *sc, int *result,
                           uint64_t *perf_kernel, uint64_t *perf_dsp) {
  return AEE_EUNSUPPORTED;
}

int ioctl_invoke2_notif(int dev, int *domain, int *session, int *status) {
  return AEE_EUNSUPPORTED;
}

int ioctl_mmap(int dev, int req, uint32_t flags, int attr, int fd, int offset,
               size_t len, uintptr_t vaddrin, uint64_t *vaddrout) {
  int ioErr = AEE_SUCCESS;
  struct drm_qda_mem_map qda_map = {0};
  uint32_t gem_handle = 0;

  if (req != MEM_MAP && req != MMAP && req != MMAP_64) {
    FARF(ERROR, "ERROR: %s Invalid request passed %d", __func__, req);
    return AEE_EBADPARM;
  }

  /*
   * @offset is signed here but reaches the kernel in a __u64, so a negative
   * value would sign-extend into a huge offset that the kernel rejects with
   * a confusing -EINVAL.  Catch it at the call site instead.
   */
  if (offset < 0) {
    FARF(ERROR, "ERROR: %s Negative offset %d passed", __func__, offset);
    return AEE_EBADPARM;
  }

  /* Import DMA-BUF fd to GEM handle; driver only accepts GEM handles */
  if (fd > 0) {
    if (import_fd_to_gem_handle(dev, fd, &gem_handle) != 0) {
      FARF(ERROR, "ERROR: %s Failed to import fd %d to GEM handle", __func__, fd);
      return AEE_EFAILED;
    }
  } else {
    /*
     * ADSP_MMAP_ADD_PAGES asks the DSP for a region backed by memory the
     * caller does not supply, so there is no fd to import.  The driver this
     * replaces allocated that buffer inside the kernel
     * (fastrpc_req_mmap(), drivers/misc/fastrpc.c), and its
     * ioctl takes no handle at all.  The accel UAPI names every buffer by
     * GEM handle instead, so the allocation happens here and the mapping
     * then holds its own reference on it.
     */
    if (len == 0) {
      FARF(ERROR, "ERROR: %s Zero-length mapping with no fd", __func__);
      return AEE_EBADPARM;
    }

    if (alloc_gem_handle(dev, len, &gem_handle) != 0) {
      FARF(ERROR, "ERROR: %s Failed to allocate %zu bytes for an fd-less mapping",
           __func__, len);
      return AEE_ENOMEMORY;
    }
  }

  qda_map.flags = flags;
  qda_map.handle = gem_handle;
  qda_map.vaddrin = (uint64_t)vaddrin;
  qda_map.size = len;

  if (req == MEM_MAP) {
    /* Handle-based mapping with attributes */
    qda_map.request = QDA_REQUEST_MEM_MAP;
    qda_map.dsp_handle = fd;
    qda_map.attrs = attr;
    qda_map.offset = (uint64_t)(uint32_t)offset;
  } else {
    /* Plain mapping: the kernel rejects attrs, offset and dsp_handle */
    qda_map.request = QDA_REQUEST_MMAP;
  }

  ioErr = ioctl(dev, DRM_IOCTL_QDA_REMOTE_MMAP, &qda_map);
  {
    int saved_errno = errno;

    /* The mapping holds its own reference on the buffer */
    if (gem_handle)
      close_gem_handle(dev, gem_handle);
    errno = saved_errno;
  }
  if (ioErr != 0) {
    FARF(ERROR, "%s: FAILED DRM_IOCTL_QDA_REMOTE_MMAP (req %d), ioErr=%d errno=%d",
         __func__, req, ioErr, errno);
    return ioErr;
  }

  if (qda_map_add(dev, qda_map.request, fd, qda_map.vaddrout, qda_map.map_handle) != 0) {
    /* The mapping could never be unmapped by address, so take it down now */
    FARF(ERROR, "%s: Failed to record map handle %u", __func__, qda_map.map_handle);
    qda_unmap_handle(dev, qda_map.map_handle);
    return AEE_ENOMEMORY;
  }

  FARF(ALWAYS, "%s: map successful (req %d), vaddrout=0x%llx, map_handle=%u",
       __func__, req, qda_map.vaddrout, qda_map.map_handle);
  *vaddrout = qda_map.vaddrout;

  return ioErr;
}

/*
 * The kernel recorded the address, length and request type when it made the
 * mapping, so only the map_handle is passed back; @attr, @buf and @len are
 * not needed. MUNMAP_FD names the mapping by fd alone.
 */
int ioctl_munmap(int dev, int req, int attr, void *buf, int fd, int len,
                 uint64_t vaddr) {
  struct qda_map_entry *e;
  int ioErr;

  switch (req) {
  case MEM_UNMAP:
    e = qda_map_take(dev, QDA_REQUEST_MEM_MAP, fd, vaddr, 1);
    break;
  case MUNMAP_FD:
    e = qda_map_take(dev, QDA_REQUEST_MEM_MAP, fd, 0, 0);
    break;
  case MUNMAP:
  case MUNMAP_64:
    e = qda_map_take(dev, QDA_REQUEST_MMAP, -1, vaddr, 1);
    break;
  default:
    FARF(ERROR, "ERROR: %s Invalid request passed %d", __func__, req);
    return AEE_EBADPARM;
  }

  if (!e) {
    FARF(ERROR, "%s: No mapping recorded for req %d, fd %d, vaddr 0x%llx",
         __func__, req, fd, (unsigned long long)vaddr);
    return AEE_EBADPARM;
  }

  ioErr = qda_unmap_handle(dev, e->map_handle);
  if (ioErr != 0) {
    /* The DSP still has the mapping, so keep it recorded for a retry */
    FARF(ERROR, "%s: FAILED DRM_IOCTL_QDA_REMOTE_MUNMAP (req %d, map_handle %u), ioErr=%d errno=%d",
         __func__, req, e->map_handle, ioErr, errno);
    qda_map_put_back(e);
    return ioErr;
  }

  FARF(ALWAYS, "%s: unmap successful (req %d, map_handle %u)", __func__, req, e->map_handle);
  free(e);

  return AEE_SUCCESS;
}

int ioctl_getinfo(int dev, uint32_t *info) {
  *info = 1;
  return AEE_SUCCESS;
}

int ioctl_getdspinfo(int dev, int domain, uint32_t attr, uint32_t *capability) {
  int ioErr = AEE_SUCCESS;
  struct drm_qda_query info = {0};

  *capability = 0;

  if (attr == USERSPACE_ALLOCATION_SUPPORT) {
    *capability = 1;
    return ioErr;
  }

  /* Synthetic kernel/userspace-only attributes have no DSP-side query */
  if (attr >= PERF_V2_DRIVER_SUPPORT && attr < FASTRPC_MAX_ATTRIBUTES) {
    return ioErr;
  }

  info.query_type = QDA_QUERY_DSP_CAPABILITIES;
  info.payload.cap.attribute_id = attr;

  ioErr = ioctl(dev, DRM_IOCTL_QDA_QUERY, &info);
  if (ioErr != 0) {
    FARF(ERROR, "%s: FAILED DRM_IOCTL_QDA_QUERY (DSP_CAPABILITIES, attr=%u), ioErr=%d", __func__, attr, ioErr);
    return ioErr;
  }

  *capability = info.payload.cap.capability;
  return ioErr;
}

int ioctl_setmode(int dev, int mode) {
  if (mode == FASTRPC_SESSION_ID1)
    return AEE_SUCCESS;

  return AEE_EUNSUPPORTED;
}

int ioctl_control(int dev, int req, void *c) {
  struct fastrpc_ioctl_set_option *opt = (struct fastrpc_ioctl_set_option *)c;
  struct drm_qda_set_option option = {0};

  if (req != FASTRPC_POLL_MODE || !opt)
    return AEE_EUNSUPPORTED;

  /* @option is zeroed, so the reserved payload is zero as the kernel requires */
  option.request_id = QDA_SET_OPTION_POLL_MODE;
  option.payload.value = (opt->value) ? QDA_POLL_MODE_ENABLE : QDA_POLL_MODE_DISABLE;

  return ioctl(dev, DRM_IOCTL_QDA_SET_OPTION, &option);
}


int ioctl_getperf(int dev, int key, void *data, int *datalen) {
  return AEE_EUNSUPPORTED;
}

int ioctl_signal_create(int dev, uint32_t signal, uint32_t flags) {
  return AEE_EUNSUPPORTED;
}

int ioctl_signal_destroy(int dev, uint32_t signal) {
  return AEE_EUNSUPPORTED;
}

int ioctl_signal_signal(int dev, uint32_t signal) {
  return AEE_EUNSUPPORTED;
}

int ioctl_signal_wait(int dev, uint32_t signal, uint32_t timeout_usec) {
  return AEE_EUNSUPPORTED;
}

int ioctl_signal_cancel_wait(int dev, uint32_t signal) {
  return AEE_EUNSUPPORTED;
}

int ioctl_sharedbuf(int dev,
                    struct fastrpc_proc_sharedbuf_info *sharedbuf_info) {
  return AEE_EUNSUPPORTED;
}

int ioctl_session_info(int dev, struct fastrpc_proc_sess_info *sess_info) {
  return AEE_EUNSUPPORTED;
}

int ioctl_optimization(int dev, uint32_t max_concurrency) {
  return AEE_EUNSUPPORTED;
}

int ioctl_mdctx_manage(int dev, int req, void *user_ctx,
	unsigned int *domain_ids, unsigned int num_domain_ids, uint64_t *ctx)
{
	/* Multi-domain context not implemented for QDA yet */
	return AEE_EUNSUPPORTED;
}
