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

   RenkuOS offers none: the first RenkuOS scan found no `VK_RENKU_surface` and no vendor-neutral GPU interface
   in RenkuOS `25d5ad3271`, only a radeon GFX8 render node (`docs/design/renku-imports.md`).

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

## Sequence (proposal for batch 20)

1. Quasar answers 1-6 in its `RENGA-REQUESTS.md`, and this document records the result.
2. Compare RenkuOS's radeon GFX8 render node (M-9; `docs/design/renku-imports.md`) with this design, and add
   the comparison here.
3. Land `GpuPresent` v2 in app_server, tested on virtio-gpu in QEMU and then on the maintainer's RTX 5070
   (Hardware Tested only there).
4. `/dev/dri` for Renguin, after its security review.

Results stay "QEMU Tested" until the maintainer's hardware confirms them.
