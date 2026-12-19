# GPU stack: joint design with Quasar (draft for review)

Status: AGREED, 2026-12-19. Drafted 2026-12-13 (relay M-10 item 4), answered by Quasar 2026-12-14
(`RENGA-REQUESTS.md`, "Quasar's answers to `docs/design/gpu-stack.md`"), recorded below and started under
relay M-35 (interfaces first, then the render node, then presentation). Quasar's review is requested in [docs/partners/QUASAR.md](../partners/QUASAR.md). Roadmap: `F-35`,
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

## Decisions as agreed (2026-12-19)

Quasar agreed to decisions 1-6 with the answers below, and Renga accepts them; Quasar's five "design
differently" points are settled here.

1. **Presentation.** The client owns its buffers; app_server and the driver each hold a reference while they
   use one, and a scanned-out buffer stays until the flip replacing it on that head has completed. Each
   present reports *shown* (output, vblank count, time; `VK_KHR_present_wait`/`present_id`) or *discarded*,
   and later *released* (the buffer may be written again), as events on a per-surface descriptor and, when
   given, as a release point on a sync object. A window over a scanout buffer moves it to an overlay plane
   when one is free, else to composition.
2. **Vulkan surface.** A Renga platform in Mesa's common WSI (`src/vulkan/wsi`), used by every Vulkan
   driver; no implicit layer. One extension name, agreed with X547, then registered with Khronos. RengaWsi
   stays until the Mesa surface works on NVK. Quasar writes the Mesa side against `GpuSurface.h`.
3. **Render nodes for Linux programs.** Quasar provides the nodes and Renguin passes them through:
   `/dev/nvidiactl`, `/dev/nvidia<N>` and a minimal `/dev/dri/renderD128` (DRM version query, syncobj ioctls
   through Renga's module, PRIME). A driver may supply its Linux user space as a Renguin GPU extension
   matched to its kernel driver (Quasar's NVK-on-RM; Zink from the Linux root on top); Intel and AMD use the
   Linux root's own Mesa on LinuxKPI DRM. Needs the security review before it is on by default.
4. **Synchronisation.** `syncobj` timelines end to end, kept by Renga's module; Quasar attaches its GPU
   fences to the module's points. Same-device waits stay on the GPU: a driver makes its fences with
   `create_driver_fence()` and recognises them with `get_driver_fence_data()` (`generic/syncobj/v2`).
5. **Multi-head.** Per-output flip queues and vblank events, each event naming its output; heads are
   `MultiHead.h` outputs.
6. **Video.** Last: Vulkan Video decode on NVK (H.264 first) through ffmpeg6 for `VideoAcceleration.h`
   (R-14). Encode stays open; Quasar reports back first.

Quasar's other points:
- **Composition without a CPU copy.** app_server composites on the CPU (Kasen phase 2's compositor too), so
  `GpuPresent` v2 adds `copy_buffer()`: the GPU's copy engine detiles a buffer into a linear system-memory
  buffer that app_server composites. A GPU compositor is not part of this item; it is Kasen phase 5's
  question, after presentation works.
- **Release events:** in v2 (`B_GPU_EVENT_BUFFER_RELEASED`, `B_GPU_SURFACE_RELEASED`, release points).
- **Hang recovery first.** NVK presentation is not called ready until Quasar recovers a hung channel without
  taking app_server down; app_server handles `B_GPU_EVENT_DEVICE_LOST` by falling back to its frame buffer.

## Interfaces, version 2 (step 1, 2026-12-19)

Branch `batch/21-gpu-interfaces`. Add-only: every version 1 field and hook keeps its offset
(`gpu_interfaces_test` checks it at compile time against a copy of version 1).

| Interface | What is new |
| --- | --- |
| `<add-ons/graphics/GpuPresent.h>` v2 | Sync object acquire and release points per flip (`B_GPU_PRESENT_SYNCOBJ`); `B_GPU_EVENT_BUFFER_RELEASED`, `_DISCARDED` (`B_GPU_FLIP_MAILBOX`), `_COPY_COMPLETE`, `_DEVICE_LOST`; `copy_buffer()` into `B_GPU_BUFFER_AREA` buffers (`B_GPU_PRESENT_COPY`) |
| `<add-ons/graphics/GpuSurface.h>` v1 (new, provisional) | The client half: `gpu_surface_create()` for a `BView`, import, present with present id, damage and sync points, an event descriptor with shown, discarded, released, resized and lost events. libbe has it; `gpu_surface_create()` answers `B_NOT_SUPPORTED` until step 3 |
| `<drivers/syncobj_module.h>`, `generic/syncobj/v2` | `create_driver_fence()` and `get_driver_fence_data()`, which looks through a timeline point to its own fence once earlier points have signalled |

## Render nodes for Linux programs (step 2, design 2026-12-19)

Decision 3 in practice. Searched first: Renguin's `path.cpp` (every `/dev` path comes from Haiku's devfs),
`tty.cpp` (sync object, sync_file and evdev requests pass through by request type, on any descriptor),
`sysfs.cpp` (input, sound, net; no `drm` class), the security model (section 6.2: the device-class allowlist
for later mount tables is designed, not built; the Manager marks `dri` "not confined"), and Quasar's node
names (`/dev/nvidiactl`, `/dev/graphics/nvidia<N>`).

- **Names.** A GPU driver publishes its render node as devfs `dri/renderD<128+N>`, FreeBSD's drm-kmod
  convention, so the Linux path is the Haiku path and Renguin needs no mapping. Quasar's
  `/dev/graphics/nvidia<N>` appears to Linux programs as `/dev/nvidia<N>`; `/dev/nvidiactl` and
  `/dev/nvidia-modeset` are the same on both sides.
- **Device numbers.** libdrm tells node types by the minor number (`minor >> 6`: 2 is a render node) and
  finds the device through `/sys/dev/char/<major>:<minor>`. Renguin's `stat()` reports major 226, minor
  `128+N` for `/dev/dri/renderD<128+N>`, and major 195 (minors 0-254, 255 for `nvidiactl`, 254 for
  `nvidia-modeset`) for NVIDIA's nodes, as on Linux.
- **sysfs.** `class/drm/renderD<N>` linked to `devices/pci0000:00/<slot>/drm/renderD<N>`, with `dev`,
  `uevent` (`MAJOR`, `MINOR`, `DEVNAME=dri/renderD<N>`), `subsystem` and a `device` link to the PCI
  function's directory (`vendor`, `device`, `subsystem_vendor`, `subsystem_device`, `revision`, `class`,
  `uevent` with `PCI_SLOT_NAME`); `dev/char/226:<minor>`. That is what `drmGetDevices2()` and Mesa's loader
  read.
- **Requests, tied to the driver.** DRM requests (type `'d'`, all numbers) pass through only on a
  descriptor of a `/dev/dri` node, and NVIDIA's (type `'F'`) only on Quasar's nodes; the existing
  sync-object pass-through stays as it is. The check asks devfs which node a descriptor is (a new
  kernel-internal `devfs_get_device_name()`), so a request number alone never reaches another driver
  (security model 6.2).
- **Test node.** Harness images carry `renga_drm_test`, a render node at `dri/renderD191` with
  `DRM_IOCTL_VERSION`, `DRM_IOCTL_GET_CAP` (sync objects and timelines) and the sync object requests
  through `generic/syncobj/v2`, like Linux's vgem without buffers. A Linux program under Renguin finds it with
  libdrm and uses sync objects on it, in QEMU.
- **Sandboxes.** Unconfined Linux programs see `/dev/dri` as they see the rest of `/dev`. Confined ones
  (later mount tables) get it only through the device-class allowlist of the security model, which is
  built with this step and reviewed before the Manager's `dri` permission stops being marked "not
  confined".

## Presentation (step 3, design 2026-12-19)

Branch `batch/21-gpu-present`. Three parts, each tested before the next:

- **3a, composited presentation, any display.** `GpuSurface` works end to end without a GPU, so Mesa's
  Renga WSI (decision 2) and a software Vulkan driver can use it in QEMU.
  - **Buffers:** `B_GPU_BUFFER_AREA`, linear `B_RGB32`/`B_RGBA32`, in a cloneable area of the client's own
    team. app_server clones it read-only, after checking the owner team and that `offset + bytes_per_row *
    height` fits, and wraps it in a `ServerBitmap` subclass (no copy). `B_GPU_BUFFER_FD` answers
    `B_NOT_SUPPORTED` until 3b (it needs the accelerant's `copy_buffer()`).
  - **Showing:** a present makes the buffer the view's bitmap (scaled to the view) and invalidates the
    view, from the window's own thread (an internal message to its `ServerWindow`). The buffer is on
    screen when that update ends (`Window::EndUpdate()`), which sends `B_GPU_SURFACE_PRESENTED` (mode
    `COMPOSITED`, time, a per-surface count) and `RELEASED` for the buffer it replaced. A present that is
    replaced before its update gets `DISCARDED` and `RELEASED`. The view should not draw itself: its
    content is the surface's.
  - **Messages:** every call goes over the application's thread-safe link (`AppServerLink`), so a render
    thread presents without the window's lock. Events come back over a `SOCK_SEQPACKET` socket pair: libbe
    keeps one end as the event descriptor and hands the other to app_server with `app_server_send_fd()`;
    one event per message.
  - **Sync:** libbe waits for `wait_fd` and the acquire point before sending a present (correct, not yet
    pipelined); app_server signals the release point with the `RELEASED` event.
  - **Lifetime:** a surface ends with the view, the window or the application (`LOST`, every buffer
    released).
- **3b, scanout.** The virtio-gpu accelerant implements `GpuPresent` v2 for area buffers (a host resource
  backed by the area's pages, `SET_SCANOUT`), so a full-screen view flips without a copy (mode `FLIPPED`).
  Built 2026-12-19:
  - **Driver:** `VIRTIO_GPU_IMPORT_BUFFER` (an area of the caller's team: its pages locked and attached
    as the backing of a new 2D resource), `VIRTIO_GPU_FLIP` (`SET_SCANOUT` to it, or back to the frame
    buffer; the frame buffer's 50 Hz transfer skips a flipped scanout), `VIRTIO_GPU_RELEASE_BUFFER`.
    Imports end with the presenting team's close. Only the team of the first open (app_server) may import
    and flip (`B_NOT_ALLOWED` otherwise), with at most 512 MiB locked. The driver now counts opens: only
    the first sets the device up and only the last takes it down (before, a second open such as an
    accelerant clone's failed, and a close stopped the frame buffer's updates).
  - **Accelerant:** `GpuPresent` v2 for app_server only (not for clones). Flips are synchronous, so
    `FLIP_COMPLETE` and `BUFFER_RELEASED` are queued at once; events through a pipe as `event_fd()`.
    `copy_buffer()` is a CPU copy, right only because both buffers are system memory here. No vblank
    events, no `export_scanout()`, no `B_GPU_PRESENT_SYNCOBJ` (app_server keeps signalling release points).
  - **app_server:** one surface at a time is scanned out while nothing else can be seen: one output, the
    view exactly the screen and its visible clipping the whole screen, the buffer the screen's size, no
    cursor drawn into the frame buffer. Its presents become flips (the buffer is still made the view's
    bitmap, not drawn); `FLIP_COMPLETE` (forwarded by a scanout thread to the window's port, with a
    cookie) makes the present shown, `PRESENTED` mode `FLIPPED`. A present, a clipping change (end of
    `Desktop::_RebuildClippingForAllWindows()`) or the cursor shown again that breaks a condition
    disables the plane and redraws the view from its bitmap; presents are composited until the
    conditions hold again. `gpu_surface_info` has `B_GPU_SURFACE_FLIP` while they hold.
  - **Not yet:** a cursor shown again by a mouse move after `ObscureCursor()`, or a drag, does not end a
    scanout until the next present; the first frame after the end shows the frame buffer as it was
    until the view is redrawn.
- **3c, scanout per output.** With several outputs (`<MultiHead.h>`), each head has its own owner: a
  surface whose view covers exactly one output (its frame in screen coordinates, the visible clipping that
  frame, the buffer and the view the output's mode size) is flipped on that head (`screen_output_info::
  index`), with nothing required of the other outputs. An output that mirrors another, or is mirrored,
  is not flipped (the mirror would go on showing the frame buffer). A clipping change checks every head;
  a view moved to another output stops the old head's scanout, and its next present flips on the new one.
  One output, or none listed (VGA), keeps 3b's rule (head 0, the whole screen). The cursor drawn into the
  frame buffer still ends every scanout, wherever it is. Built 2026-12-19, QEMU Tested with
  `--displays 2` (`gpu_surface.scanout_head_*`).
- **3b, driver buffers** (with Quasar): `B_GPU_BUFFER_FD` composited through the accelerant's
  `copy_buffer()` into an area buffer, and flipped directly where the display can. No QEMU device has GPU
  memory, so this is tested with Quasar's driver.
- **Later (Quasar hardware):** overlay planes, vblank events per output and `B_GPU_EVENT_DEVICE_LOST`
  tested on a real device (app_server already falls back to composition on it; virtio-gpu never sends
  it).

Reused: Haiku's view bitmap drawing (`View::Draw()`), its update sessions and `ServerBitmap`; F-58's descriptor
passing. Nothing outside fit: Wayland's `wl_surface` model (attach, commit, release) is what the events
mirror, but app_server has no Wayland server inside.

## Sequence (proposal for batch 20)

1. Quasar answers 1-6 in its `RENGA-REQUESTS.md`, and this document records the result.
2. Compare RenkuOS's radeon GFX8 render node (M-9) with this design: done 2026-12-18 (section above). It
   changes nothing in decisions 1-6.
3. Interfaces (M-35 step 1): `GpuPresent` v2, `GpuSurface.h`, `generic/syncobj/v2`. Built and QEMU Tested
   2026-12-19 (`gpu_interfaces_test`, `syncobj.driver_fence`).
4. Render nodes (M-35 step 2): 2a names, device numbers, request pass-through tied to the driver and the
   test node, Built and QEMU Tested 2026-12-19 (`renguin.libc-drm`); 2b `/sys/class/drm` and the PCI device, Built and
   QEMU Tested 2026-12-19; 2c the device-class allowlist for confined sandboxes (security model 6.2) with
   its review, Built 2026-12-19.
5. Presentation (M-35 step 3; section above): 3a composited, Built and QEMU Tested 2026-12-19
   (`gpu_surface_test`); then `GpuPresent` v2 in app_server and `GpuSurface` behind it, tested on
   virtio-gpu in QEMU and then on the maintainer's RTX 5070 (Hardware Tested only there).

Results stay "QEMU Tested" until the maintainer's hardware confirms them.
