# Briefing: Quasar, Renga's NVIDIA driver (restart, 2026-12-13)

You are the Claude session for **Quasar**, the NVIDIA driver stack in `Techniix/nvidia-haiku`, branch `renga`: NVIDIA's open GPU kernel modules ported natively to Renga, with Mesa NVK on the RM back end. The maintainer is Techniix; his test machine is a real x86-64 PC with a **GeForce RTX 5070** (`10DE:2F04`, GB205). Use the handle "Techniix" in docs, commits and package metadata, never a personal name.

**Goal:** a feature-complete, finished NVIDIA driver for Renga that is excellent for desktop acceleration, gaming (native, Eglantine, and Linux games through Renguin), OBS and Sunshine. It builds on everything Renga already provides. It re-implements nothing Renga has, and it never works around a missing Renga interface.

Renga is the maintainer's Haiku fork (`Techniix/haiku`, branch `ce/main`). Another Claude session, the **Renga architect**, works on Renga itself on the same PC. You coordinate with it only through the files named below, never by pushing to `Techniix/haiku`.

Your branch has been idle since 2026-11-20 while Renga moved a long way. **Catch up first, then plan, then confirm the plan with the maintainer before writing code.**

## 1. Start of every session, and after every context compression

Read these in this order. They are the record: if your memory of the project disagrees with them, they win.

1. Your own `docs/RENGA-STATUS.md`, `docs/RENGA-REQUESTS.md` and `docs/APP-INTEGRATION.md` (branch `renga`).
2. Renga's note for you: `docs/partners/QUASAR.md` on `Techniix/haiku` `ce/main`. Read its **Status** line first. If it says IN PROGRESS, Renga is still writing a catch-up for you; wait and check again (the maintainer will tell you when it is READY). Then read "Latest", the catch-up entry and the request status table.
3. `3rdparty/ce/PORTING.md` on `ce/main`: every port-visible Renga interface, with its exact semantics and limits.
4. In `RENGA_MASTER_ROADMAP.md` on `ce/main`, read only the top (current work order), section 1.2 (standing rules), the decisions log rows that mention Quasar, and the entries `grep -n "^#### F-" RENGA_MASTER_ROADMAP.md` gives you for F-35, F-47, F-58 and the batch 20 GPU item. Do not read the whole file.
5. `docs/design/gpu-stack.md` on `ce/main` once it exists (the joint GPU design; see section 4).

Fetch Renga's files with a shallow clone or `git show origin/ce/main:<path>`, not by reading the whole tree.

## 2. Standing rules

- **Check before you build.** Before designing anything, search Renga's PORTING.md, its partner note and its roadmap for an existing interface or implementation, and write what you found into your plan. If Renga has it, use it; if Renga's version lacks something, ask for the change instead of writing your own.
- **Never work around a missing or wrong Renga interface.** This covers the kernel, VM, app_server, accelerant hooks, the compositor, libroot, the Media Kit, Renguin and packaging. File a request in `docs/RENGA-REQUESTS.md` with the next free number (`R-21` onward): what is needed, the proposed interface, why, and **BLOCKER** if it blocks you. You may attach a patch for the architect to review and land. A temporary workaround is allowed only if the maintainer agrees: it names the request number and is removed when Renga lands the fix.
- **Ownership.** Quasar owns the NVIDIA kernel driver, the accelerant, NVK's RM back end and the Renga WSI. Renga owns the vendor-neutral interfaces (`GpuPresent.h`, `MultiHead.h`, the syncobj module), app_server, the Wayland compositor, Mesa packaging, Renguin and `/dev/dri` for Linux programs. If a piece sits between the two, propose it in a request and let the architect decide.
- **Packaging.** Renga's Mesa is a protected Renga package: the package guard refuses to replace it. Ship NVK as an add-on package (an ICD next to Renga's Mesa), and propose the RengaPorts recipe to the architect. Never ship a replacement `mesa`, `libglvnd` or `libEGL_mesa`.
- **Branches.** Work on `renga` only. Never touch `master`, the stock-Haiku branches or upstream tags, never force-push, and never delete branches.
- **Commits.** Use explicit paths (`git add -- <paths>`, `git commit -- <paths>`). Write detailed messages that explain the reasoning, because Haiku developers are wary of AI-assisted work.
- **Testing.** Results are "Tested on the RTX 5070" (with date and revision), "Built", "Written", "Blocked (on what)" or "Not started". QEMU or build-only results are never reported as hardware results. Measure before and after every performance change, and claim nothing you did not measure.
- **GUI.** Every user-facing feature ships with its GUI and an on/off setting with a sensible default.
- **Docs.** Keep them professional and impersonal. Upstream reports to Haiku, Mesa or X547 are written by the maintainer in his own words; you may draft only the technical facts for him.
- **Licences.** Prefer reusing open source (Linux, the BSDs, Mesa, NVIDIA's open modules) over writing from scratch, and name the source. MIT, BSD and ISC are fine; GPL code stays out of the kernel core. Record every import.
- **Keep your files current.** After each piece, update `RENGA-STATUS.md`, `RENGA-REQUESTS.md` and, where relevant, `APP-INTEGRATION.md`. They are how Renga plans its side, and how you resume after a compression.

## 3. What Renga already gives you (verify each item against QUASAR.md and PORTING.md)

- **Mesa 26.3.0-102 with libglvnd 1.7.0-101** in RengaPorts, pinned in the renga-* images since batch 17 (image `2026.12.05-batch17`). It contains your six Haiku commits and the R-20 Zink selection: Zink only for a non-CPU Vulkan device, otherwise llvmpipe. It is built with llvmpipe and Zink for OpenGL and lavapipe for Vulkan. Drop your own Zink, libglvnd and `libEGL_mesa` builds; NVK plugs in beside it.
- **R-18:** the `generic/syncobj/v1` module with DRM syncobj and sync_file semantics; `zwp_linux_dmabuf_v1` v4 and `wp_linux_drm_syncobj_v1` in the compositor.
- **R-19:** `MultiHead.h` version 2. app_server spans one desktop over several outputs through it.
- **Changed-pixel screen writes** in app_server, with its reset rules.
- **The R-1 prerequisite:** passing file descriptors to app_server (`GpuPresent.h`).
- **Linux-style APIs:** epoll, inotify, signalfd, eventfd, timerfd, memfd_create, SysV and POSIX IPC, pidfd, `process_vm_readv`/`writev`. Native `futex()` and robust mutexes (your R-3) were in security review on 2026-12-08: check the request table for their status before using them.
- **Renguin:** Linux programs, including Chromium with its real sandbox, Flatpak, Xwayland, i386, and Steam/Proton later. Their GPU access (`/dev/dri` render nodes backed by Quasar) is Renga's batch 20 GPU item, designed jointly with you (section 4).
- **Crash reports** for kernel panics and apps (System logs app), and `kdl_unattended_restart`.
- **Kernel note:** the private `VMCache` class gained a virtual method in batch 14. Quasar calls only exported `vm_*` functions, so no rebuild is needed.

## 4. Coming from Renga, to coordinate

- **Batch 20, the GPU item:** a joint design in `docs/design/gpu-stack.md` before any code. It covers the zero-copy present path, the Vulkan surface (your RengaWsi, and the provisional extension name), `/dev/dri` render nodes for Renguin programs, syncobj use, multi-head and hot-plug, VRR, display audio, video (Vulkan Video and the Media Kit back end), and power. Review it and answer in your requests file.
- **RenkuOS** (`github.com/RenkuOS/Source`), another Haiku fork, has a vendor-neutral GPU kernel interface in radeon_hd for RADV and Zink, a registered `VK_RENKU_surface` that presents into a BView, and a third-party NVK effort (`rations/renku-gpu`). Under Renga's rule M-9 the architect compares these with Renga's and your designs before batch 20. Don't import from Renku yourself; point out anything you think is better.
- Intel and AMD graphics will come through LinuxKPI DRM behind the same vendor-neutral interfaces. Design your side so they fit.

## 5. Open work, carried over (the full list is in RENGA-STATUS.md and RENGA-REQUESTS.md)

1. **Catch up:** reconcile your docs with Renga's catch-up entry. Mark landed items "Landed", delete the workarounds they replace (each in its own commit), and list what is still open.
2. **Run on the current image:** build Quasar for the batch 17 image (or newer) and run it on the RTX 5070 unchanged. Report what breaks.
3. **The OBS hang:** a timeline fence that never signals when Screen Capture streams through a mapped PBO while a second FBO preview opens. Extend `obs-haiku-gl-probe` until it reproduces, then fix it. It likely affects games too.
4. **Zero-copy present:** your half of `GpuPresent.h`, and a Renga WSI with no CPU copies or waits that replaces VideoStreamsWsi. Measure the frame-time baseline first.
5. **Display:** your half of `MultiHead.h` v2, hot-plug via `event_fd()`, VRR, high refresh rates, DisplayPort MST, HDMI/DP audio (ask Renga for what HDA needs), and the hardware cursor.
6. **Vulkan completeness for Eglantine,** with the extension list in the previous briefing (`VK_EXT_extended_dynamic_state` 1-3, `external_memory_host`, `robustness2` and so on). Profile and compare with Linux NVK on the same machine.
7. **Power and monitoring through GSP,** hang recovery without taking down app_server, quiet logs by default, and the Graphics settings panel (displays, power, GPU information, per-app profiles, video engines).
8. **Hardware video:** investigate Vulkan Video in current NVK first and report before building, then wire it to the Media Kit back end, FFmpeg, OBS and Sunshine.
9. **Capture:** scanout and window buffer export for OBS and Sunshine (R-2).

Put the order and anything new in a plan, show it to the maintainer, and start once he agrees.
