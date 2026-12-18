# GPU stack: joint design with Quasar (draft for review)

Status: DRAFT, 2026-12-13 (relay M-10 item 4). It must be agreed with Quasar before any batch 20 code is
written. Quasar's review is requested in [docs/partners/QUASAR.md](../partners/QUASAR.md). Roadmap: `F-35`,
`F-47`, and the batch 20 item "GPU for Linux programs"
([renguin-completion.md](renguin-completion.md), section (b)).

## Who owns what (M-10, rule (d))

| Piece | Owner | Notes |
| --- | --- | --- |
| NVIDIA kernel driver (open GPU kernel modules port) | Quasar | `Techniix/nvidia-haiku` |
| NVK (Mesa's NVIDIA Vulkan driver) on Quasar's RM back end | Quasar | Shipped as an add-on package beside Renga's Mesa, never a replacement (M-4 package guard) |
| Quasar's WSI (RengaWsi implicit layer) | Quasar | Until a native Haiku surface exists (below) |
| Vendor-neutral accelerant interfaces (`GpuPresent.h`, `MultiHead.h`) | Renga | Quasar implements them for NVIDIA |
| app_server (presentation, flip queue, scanout, composition) | Renga | |
| Wayland compositor (`linux-dmabuf` v4, `drm_syncobj`) | Renga | |
| Mesa packaging (26.3.0-102, libglvnd, Zink, llvmpipe, lavapipe) | Renga | RengaPorts, pinned in the renga-* images (`d1ebd2e0`) |
| `/dev/syncobj` (DRM sync objects, `sync_file`) | Renga | `generic/syncobj/v1`; drivers use `<syncobj_module.h>` |
| Renguin (Linux programs' view of the GPU: `/dev/dri`) | Renga | Batch 20 |
| Intel and AMD (LinuxKPI DRM, as FreeBSD's drm-kmod) | Renga | `F-35` driver strategy, 2026-11-11 |

## What exists (searched first: PORTING.md, register, docs/design, THIRD-PARTY-IMPORTS.md)

- `<add-ons/graphics/GpuPresent.h>`: Quasar's proposed table, version 1. It is provisional, and app_server
  does not call it yet (`744fa9b4`; PORTING.md "Passing a file descriptor to app_server").
- `BPrivate::app_server_send_fd()`: descriptor passing to app_server (`744fa9b4`, `appserver_fd_test`).
- `<add-ons/graphics/MultiHead.h>` version 2 (`a55e2329`). The reference implementation is the virtio-gpu
  accelerant, and app_server already drives several screens through it.
- `/dev/syncobj` and `<syncobj_module.h>` (PORTING.md "GPU sync objects and sync_file"). The image
  `2026.11.20-batch4` was the first to carry them.
- The compositor supports `zwp_linux_dmabuf_v1` v4 and `wp_linux_drm_syncobj_manager_v1` v1. No GPU-backed
  buffers reach it yet.
- `F-47` design (2026-11-09): extend Haiku's existing no-copy paths. Windowed presentation uses overlay
  bitmaps with imported GPU buffers and a flip queue. Fullscreen uses direct scanout, with composition as
  the fallback.

## Decisions to make together

1. **Presentation path.** app_server calls `GpuPresent` (import, flip, vblank events) for overlay bitmaps and
   fullscreen scanout. Open:
   - who owns a buffer's lifetime across a flip;
   - how a completion event reaches the client (`epoll` on a descriptor, per Quasar's R-1);
   - what happens when a window overlaps a scanout buffer.

   Proposal: events on a descriptor; app_server falls back to composition, never to a CPU copy, when the
   driver can.
2. **Vulkan surface.** There are two candidates:
   - Quasar's RengaWsi (exists, an implicit layer);
   - a Haiku surface decided with X547 (VideoStreamsWsi's author).

   RenkuOS offers none: neither the first scan (`25d5ad3271`) nor the comparison below (`1bc93cc89c`) found a
   `VK_RENKU_surface` or a WSI of any kind.

   Extension names must be registered with Khronos. Proposal: compare the three in this document before
   batch 20, then pick one name, with RengaWsi as the interim path.
3. **Render nodes for Linux programs.** `/dev/dri/renderD128` through Renguin. Open:
   - whether Quasar exposes a DRM-compatible render node, or Renguin translates to Quasar's RM interface
     (Mesa's NVK on Linux expects nouveau's uapi or NVIDIA's open-module interface);
   - the security review, because no render node has been reviewed (renguin-security-model.md).

   Proposal: Linux programs use their own Mesa from the Linux root on a render node Quasar provides. Renguin
   only passes it through.
4. **Synchronisation.** Use `syncobj` timelines end to end: driver, compositor and app_server, plus
   `VK_KHR_timeline_semaphore` export. Open: whether Quasar backs a syncobj with its own fence, or with a
   timeline Renga's module keeps.
5. **Multi-head.** `MultiHead.h` v2 is in place. Open: per-head flip queues and vblank under `GpuPresent`.
6. **Video.** Vulkan Video on NVK as the Media Kit's hardware decode and encode back end (OBS and the media
   codec tests). Open: the order relative to 1-5.

## RenkuOS's GPU interface compared (M-22 item 3, 2026-12-18)

Compared against RenkuOS `1bc93cc89c`. The sources were `headers/private/graphics/radeon_hd/radeon_gpu.h`,
`src/add-ons/kernel/drivers/graphics/radeon_hd/render_node.cpp` (2,651 lines, Renku commits `8ff4a75fea` to
`c26e106e99`, merged in #1025), `headers/private/drivers/powervr_jh7110.h`, and the tests
`src/tests/add-ons/accelerants/radeon_hd/gpunode`.

**What RenkuOS has.** RenkuOS has no vendor-neutral interface. It has two render nodes, each with its own
private header and its own ioctl numbers:
- `/dev/gpu/radeon_hd/<n>`: GFX8, AMD Stoney only;
- `/dev/gpu/powervr_jh7110`: a RISC-V board, modelled on Linux's `drm_pvr` uapi.

Neither is under `headers/os`. RenkuOS's tree contains no Mesa winsys, no buffer export between processes
(no dma-buf or PRIME equivalent), no sync objects and no presentation path. The radeon node's
`RADEON_GPU_QUERY_INFO` is shaped for Mesa's `ac_query_gpu_info()`, but nothing in the tree uses it.

**The conventions the two nodes share, which are worth adopting:**

| Area | RenkuOS (radeon node) | This design |
| --- | --- | --- |
| Client | One open descriptor is one client. Everything the client holds is freed on close or team death. It must be opened with `O_CLOEXEC`, and only the opening team may use it. | Adopt for Renga's render nodes (decision 3) and for what Quasar's RM interface exposes. |
| ioctl form | Four-argument `ioctl()`; the length must equal the structure's size; a version field in `GET_INFO`. | Adopt; this is the convention of `GpuPresent.h` and `MultiHead.h` too. |
| Buffer objects | Handles per client. `BO_CREATE` (VRAM or GTT domain, size, alignment), `BO_FREE`, `BO_MAP_CPU` (an area owned by the driver). There are per-client GTT limits. | The same shape is DRM GEM's. Renguin's `/dev/dri` keeps DRM's own uapi (decision 3), so this matters only for native clients. |
| Address spaces | One GPU address space per client (a VMID), created on the first `VA_MAP`; `VA_MAP` and `VA_UNMAP` with read, write and execute flags. | Adopt as a requirement: every Renga GPU driver isolates clients. Quasar's RM already has per-client channels. |
| Command submission | `CS_SUBMIT` runs up to 4 IBs in the client's VMID and returns a device-wide 64-bit sequence; there is an optional user fence; `WAIT` takes a sequence and a timeout. | Renga uses `syncobj` timelines instead (decision 4). A driver may keep sequences internally, but what clients and the compositor see is a syncobj point. |
| Freeing | `BO_FREE` and `VA_UNMAP` return at once. Memory and PTEs stay until the client's earlier work has finished. | Adopt: this is the lifetime rule decision 1 needs across flips. |
| Hangs | A hang timeout (5 s). The guilty client gets `B_NOT_ALLOWED`; other clients see a `RESET` state; a stopped engine stays stopped until the next boot. | Adopt the guilty and reset reporting, as `VK_ERROR_DEVICE_LOST` needs. Renga wants an engine reset rather than "until the next boot"; that is a driver matter. |

**Missing from RenkuOS:**
- export and import between processes and to app_server (Renga: `app_server_send_fd()`, `GpuPresent` import);
- sync objects (Renga: `/dev/syncobj`);
- several heads and presentation (Renga: `MultiHead.h` v2, `GpuPresent`);
- a node for Linux programs (Renga: Renguin `/dev/dri`).

These are the parts Renga's design already has, so RenkuOS's interface adds nothing to their shape.

**Result.** Nothing here changes decisions 1-6 or Quasar's interfaces. The table's "Adopt" rows become rules
for any native Renga render node (the LinuxKPI AMD and Intel drivers expose DRM's own uapi and already meet
them): one client per descriptor, per-client address spaces, deferred freeing, guilty and reset reporting, and
exact-size four-argument ioctls. The radeon GFX8 driver itself is not taken (M-22 item 3). AMD and Intel go
through LinuxKPI DRM (`F-35`).

## Sequence (proposal for batch 20)

1. Quasar answers 1-6 in its `RENGA-REQUESTS.md`, and this document records the result.
2. Compare RenkuOS's radeon GFX8 render node (M-9) with this design: done 2026-12-18 (section above). It
   changes nothing in decisions 1-6.
3. Land `GpuPresent` v2 in app_server, tested on virtio-gpu in QEMU and then on the maintainer's RTX 5070
   (Hardware Tested only there).
4. `/dev/dri` for Renguin, after its security review.

Results stay "QEMU Tested" until the maintainer's hardware confirms them.
