# Building and releasing Renga

Load this when a task configures, builds, makes an image, delivers a build or builds packages. Sources:
[ReadMe.Compiling.md](../../ReadMe.Compiling.md) (upstream), [3rdparty/ce/README.md](../../3rdparty/ce/README.md)
("Renga images"), the roadmap's [F-18](../../RENGA_MASTER_ROADMAP.md#f-18-build-profiles-and-images) and
[F-45](../../RENGA_MASTER_ROADMAP.md#f-45-rengaports-separate-ports-and-package-repository-for-renga).

## Configure and build

Layout: the Haiku build tools checkout (`buildtools`) sits next to this tree, as in ReadMe.Compiling.md;
the output directory is `generated.x86_64` inside the tree. `tools/renga/renga-build` wraps these steps:

```sh
# jam, once, if it is not installed (ReadMe.Compiling.md, "Building Jam"):
cd ../buildtools/jam && make && ./jam0 -sBINDIR=$HOME/bin install
# configure, once (builds the cross-tools; 1-2 hours the first time):
mkdir -p generated.x86_64 && cd generated.x86_64
../configure --cross-tools-source ../../buildtools --build-cross-tools x86_64 -j$(nproc)
# build, from generated.x86_64; HAIKU_INCLUDE_3RDPARTY=1 picks up 3rdparty/ce:
jam -q -j$(nproc) -sHAIKU_INCLUDE_3RDPARTY=1 @renga-raw      # an image
jam -q -j$(nproc) -sHAIKU_INCLUDE_3RDPARTY=1 HaikuDepot      # one target
```

`configure` needs to run again only when it or the cross-tools change. Builds are incremental.

## Build profiles

Defined in [3rdparty/ce/build/RengaBuildProfiles](../../3rdparty/ce/build/RengaBuildProfiles):

| Profile | Image | Use |
| --- | --- | --- |
| `renga-raw` | `generated.x86_64/renga.image` | Full desktop disk image; the harness's Renga profile |
| `renga-anyboot` | `generated.x86_64/renga-anyboot.iso` | CD, USB and UEFI; handed to the maintainer |
| `renga-vmware` | `generated.x86_64/renga.vmdk` | VMware |
| `minimum-raw`, `minimum-anyboot` | upstream | Harness defaults (no desktop extras) |

A Renga image adds the volume label "Renga", the Techniix (Renga) package repository with priority over
HaikuPorts, and `HAIKU_RENGA_EXTRA_PACKAGES`.

## Images for the maintainer

1. Run the four-way sweep on the final tree (`tools/renga/renga-gate`); record its numbers.
2. `tools/renga/renga-image <name> --sweep "<gate summary line>"`. It:
   - runs `3rdparty/ce/build/build-handover-image renga-anyboot`, which **refuses a tree that is not
     clean** (the image must name exactly one commit) and determines the revision afresh;
   - in the renga-builds clone (default `../renga-builds`): updates `main` and cuts `build/<name>` from it
     (main carries `tools/join.sh` and the Publish workflow);
   - splits the ISO with `split -b 95M -d -a 3` into `parts/<iso>.partNNN` (GitHub's 100 MB file limit),
     writes `<iso>.sha256` and `build.txt`;
   - commits with explicit paths, pushes only with `--push`, and switches back to `main`.
3. `build.txt`'s **first line must be `iso: <iso>`**, with `<iso>` = `renga-<name>-anyboot.iso` (for
   example `iso: renga-2026.11.21-batch11-anyboot.iso`). The Publish workflow fails with "build.txt names no
   iso" without it. Names are `<YYYY.MM.DD>-<topic>`; the script adds the date if it is missing.
4. The maintainer publishes it: renga-builds → Actions → **"Publish build"** → the build name. The workflow
   joins the parts, checks the sha256, creates a pre-release `renga-<name>` and by default deletes the
   branch.
5. Report the delivery with its name, sha256, the Publish step and a hardware test list (hand-over).

Locally, an image can be built and tested without delivering it: `renga-build --image renga-anyboot`.

## Packages: RengaPorts and HaikuPorter on Renga

- `Techniix/RengaPorts` holds HaikuPorter recipes for software built for Renga (programs that use Renga's
  own APIs) and the Renga package repository. Its README and `docs/PORTING-TO-RENGA.md` are the reference.
- Packages are built **natively on Renga** (dual boot, or the build VM below) with HaikuPorter, for example
  `haikuporter -S mesa`, `haikuporter -S haikuwebkit`. They are not built on the Linux host.
- `tools/update-repo.sh <package>.hpkg ...` (in RengaPorts) adds them, rebuilds the repository index and
  publishes it as a single commit on the `packages` branch, which GitHub Pages serves. What it refuses is
  listed under "Safe procedure" below.
- Renga builds of packages HaikuPorts also has keep HaikuPorts' version with a revision from 100 up;
  every RengaPorts package requires `renga >= 1`.
- The build takes packages from RengaPorts and from HaikuPorts' current repository through
  `CurrentLayoutPackageRepository` (`build/jam/RepositoryRules`, the `<base>/x86_64/current/packages/` layout),
  each pinned by version and SHA-256 in `build/jam/repositories/RengaPorts/x86_64` and
  `build/jam/repositories/HaikuPortsCurrent/x86_64`; a pinned package wins over upstream's list
  (`build/jam/repositories/HaikuPorts`, which stays upstream's). Batch 15 pins libglvnd and Mesa 26.3 there, with
  gcc_syslibs 15, LLVM 21, the Vulkan loader, expat, gcc and mpfr. HaikuPorts' `current` keeps only the newest
  build of a package; when one is replaced, the build takes the pinned file from the mirror, the release
  `pinned-packages-mirror` on `Techniix/RengaPorts` (unmodified files, still checked by SHA-256). After changing
  a pin (version and checksum from `package_repo list -v <base>/x86_64/current/repo`), run
  `tools/renga/mirror-pins` to upload the new file; `--check` only checks the mirror.
- Outstanding maintainer builds (hand-over batch 8): `mesa-26.3.0` revision 100 and `haikuwebkit-1.10.0`
  revision 101; then `media_html5_test` (renga-raw) with the new haikuwebkit.

## Native builds in a Renga VM (KVM)

The standard way to build a package that must be built on Renga (maintainer, 2026-11-27): HaikuPorter
inside a Renga VM under QEMU+KVM on the Linux host, driven headless over SSH with
[`tools/renga/renga-buildvm`](../../tools/renga/renga-buildvm) (`--help` lists every command).

Host prerequisites: read-write access to `/dev/kvm` without sudo (membership of the `kvm` group; check
with `test -r /dev/kvm -a -w /dev/kvm`), `qemu-system-x86_64` and `qemu-img`, `python3` (the QEMU
monitor), the OpenSSH client tools (`ssh`, `scp`, `ssh-keygen`, `ssh-keyscan`), and `bfs_shell` built
first (`jam -q '<build>bfs_shell'`, in this tree or the main worktree), which `prepare` uses to edit the
image.

Sizes: 8 vCPUs and 12 GB RAM by default (`CPUS`, `MEMORY`; leave room for the harness on the same host).
The system disk is a copy of a `renga-raw` image: its 1.4 GB BFS volume had about 650 MB free, and about
150 MB after HaikuPorter, git, the haikuwebkit build dependencies and ffmpeg's tools were installed. A
sparse 120 GB qcow2 data disk (`DATA_SIZE`) holds the BFS volume "Ports" at `/Ports`: the ports trees
(`~/ports` links to `/Ports/ports`), HaikuPorter's work directories, `TMPDIR` and a 16 GB swap file (6 GB
allocated after the haikuwebkit build). Networking is QEMU's user mode; only SSH is forwarded
(`127.0.0.1:2222`). Every drive is a file in the VM directory, `RENGA_BUILDVM_DIR`. Its default is
`buildvm/vm` next to the main worktree, `$(dirname <main worktree>)/buildvm/vm`, which is the same from every
linked worktree; on the maintainer's host that is `/home/Techniix/renga/buildvm/vm`, so no setting is needed
there. `buildvm/` itself holds the other build-VM files (packages, test trees).

```sh
# once (any recent renga-raw build; a harness image is fine)
tools/renga/renga-build --image renga-raw
tools/renga/renga-buildvm prepare generated.x86_64/renga.image
tools/renga/renga-buildvm start      # boots, waits for SSH
tools/renga/renga-buildvm setup      # "Ports" volume, swap settings, /Ports/build.sh
tools/renga/renga-buildvm ssh 'echo n | pkgman install haikuporter git'   # read the plan first
tools/renga/renga-buildvm ssh 'pkgman install -y haikuporter git'
tools/renga/renga-buildvm ssh 'cd ~/ports && git clone -q --depth 1 https://github.com/haikuports/haikuports.git &&
  git clone -q https://github.com/Techniix/RengaPorts.git'
tools/renga/renga-buildvm ssh 'cat > ~/config/settings/haikuports.conf' <<'EOF'
TREE_PATH="/boot/home/ports/haikuports"
PACKAGER="Techniix <Techniix@users.noreply.github.com>"
VENDOR="Techniix"
ALLOW_UNTESTED="yes"
TARGET_ARCHITECTURE="x86_64"
EOF
tools/renga/renga-buildvm stop && tools/renga/renga-buildvm start   # swap moves to /Ports
tools/renga/buildvm-ports sync      # RengaPorts main into the haikuports tree (see "Safe procedure")
```

`prepare` removes the harness job of a harness image (it would run the suites and power off), puts the
VM's SSH key (`ssh/id_ed25519` in the VM directory) and SSH host keys into the image (the openssh
package's post-install script does not finish on a first boot without a user session, so sshd would
never start), and adds a boot job that mounts "Ports" and writes `BUILDVM-READY`, the network setup and
the volumes to `serial.log`. It then lists the image's files with `bfs_shell` and fails (removing the
half-made `system.image`) unless the boot job, `authorized_keys` and the host keys (private keys mode 600)
are there and the harness job is gone. It looks up `bfs_shell` before copying anything, so a missing one
leaves no `system.image`. `prepare` refuses while `system.image` exists; it creates
`data.qcow2` only when there is none, so preparing again after removing `system.image` keeps the "Ports"
volume and everything on it. To start the data disk over as well, remove `data.qcow2` by hand.

SSH checks the guest's host key: `prepare` keeps the public host keys in `ssh/ssh_host_*_key.pub`, and
every command writes `ssh/known_hosts` from them as `[localhost]:<SSH_PORT>` and `[127.0.0.1]:<SSH_PORT>`
and connects with `StrictHostKeyChecking=yes`. A VM directory prepared before this has no host keys on
the host: the tool then still works, without the check and with a warning on each command, until
`renga-buildvm trust-host` (once, while the VM runs) records the guest's keys with `ssh-keyscan` on
127.0.0.1 (trust on first use over loopback). It then connects with them; if that fails (for example a
wrong `SSH_PORT` reached another server), it removes the keys it wrote and says so: fix `SSH_PORT` and run
it again. `setup` initialises the data disk only when it is not
the boot device and its first 4 MiB compare equal to zeros (`cmp`); any error counts as "not empty". The root user is `baron`, home `/boot/home`. An SSH session has no
`LIBRARY_PATH`: set the whole list when overriding it (see the test below). Check `pkgman`'s plan before
applying it: the image also lists upstream Haiku's repository, and a plan that replaces the `haiku`
package must be refused.

A build (the maintainer's form, relay M-1, with the M-3 sync), started detached in the guest so that a
dropped SSH connection does not stop it; wait on the host for the status file:

```sh
tools/renga/buildvm-ports sync <port>      # RengaPorts main into the tree, verified; clears <port>'s work dirs
tools/renga/renga-buildvm ssh 'nohup /Ports/build.sh <port> -j8 --get-dependencies <port>-<version> >/dev/null 2>&1 &'
until tools/renga/renga-buildvm ssh 'test -e /Ports/<port>.status'; do sleep 300; done
tools/renga/renga-buildvm ssh 'cat /Ports/<port>.status; tail -n 30 /Ports/<port>.log'
tools/renga/renga-buildvm get /boot/home/ports/haikuports/packages/<package>.hpkg <host dir>
```

`/Ports/build.sh <name> <haikuporter args>` first runs the ports check (below) and refuses the build with
status 65 on any mismatch, or while a real work directory exists for a RengaPorts port named in its
arguments, or for any RengaPorts port when an option could let HaikuPorter build other ports: every
option except a known harmless set (`-h -q -v -y -j -S -n -e -G -B -b -p -C -f -F` and their long forms,
`--version`, `--debug`, `--test`, `--no-source-packages`), so `--get-dependencies`, its abbreviations such as
`--get-dep` (optparse accepts unambiguous prefixes), `-g` and `-P` all count; `RENGA_KEEP_WORK=1
/Ports/build.sh ...` resumes one. It then sets `TMPDIR=/Ports/tmp`, runs
HaikuPorter in `~/ports/haikuports`, logs to `/Ports/<name>.log` (start and end times in seconds, the
check's result) and writes the exit status to `/Ports/<name>.status`. A recipe from a branch other than
RengaPorts main is not built in the VM: merge it first (or test it outside `build.sh`, and never publish
that package). If HaikuPorter dies after "cleaning chroot folder" (see below), the
finished packages are in `<category>/<port>/work-<version>/hpkgs/`; check them with `package list` and
copy them to `packages/`.

### Safe procedure: HaikuPorter never replaces Renga's work (maintainer direction M-3)

- **Where recipes live.** Renga's recipes and patches live only in `Techniix/RengaPorts` (`main`), at
  `<category>/<port>/`, the HaikuPorts layout. The build VM's `~/ports/haikuports` is a HaikuPorts clone;
  HaikuPorter 1.5.3 reads exactly one `TREE_PATH` (not extendable, no overlay tree; `PACKAGES_PATH`,
  `REPOSITORY_PATH` and input source packages do not add recipes), so RengaPorts' ports are copied into it.
  For one port name HaikuPorter takes the highest version from the whole tree, and for a duplicate
  name-version the first category, so a stock recipe left beside Renga's can win.
- **Sync and verify before every build-VM build.** `tools/renga/buildvm-ports sync [port...]` brings the
  VM's RengaPorts checkout to `origin/main` (it refuses local changes, or a local `main` with commits
  `origin/main` lacks); takes out of the tree the files of earlier syncs that main no longer has (recorded
  in `/Ports/renga-ports.manifest`; a HaikuPorts file Renga had overwritten is restored from the clone);
  copies every RengaPorts port directory (recipes, patches, additional files); removes every other recipe of
  those port names in the tree (any version, any category; for example HaikuPorts' `libsdl2-2.32.10`,
  `mesa-25.3.6` and `haikuwebkit-1.9.19`); moves packages in `packages/` that have a RengaPorts package name
  but another vendor or a version-revision no RengaPorts recipe makes to `/Ports/quarantine` (HaikuPorter
  would take them to satisfy a dependency); verifies; and clears the real work directories of the given
  ports (default every RengaPorts port). Only `work-<version>` of the port's own recipes counts, so stock
  ffmpeg's work directory beside Renga's ffmpeg6 is left alone. HaikuPorter 1.5.3 creates `work-<version>/`
  holding only `port.recipe` (a prepared copy of the recipe) whenever it validates one; that index stub is
  kept. `buildvm-ports check` verifies only, and lists every problem: checkout, missing or differing files,
  stale recipes, leftovers of earlier syncs, foreign packages of RengaPorts names. `/Ports/build.sh` runs the same
  check, so a build from a stale tree is refused even when started by hand. `renga-buildvm setup` installs
  the check (`/Ports/renga-ports`) and `build.sh`; `buildvm-ports install` updates them in an existing VM.
- **Never in the build VM without the check afterwards:** `haikuporter -g`/`--get` (updates the HaikuPorts
  tree), `git pull` in `~/ports/haikuports`, `pkgman full-sync` or `pkgman update` (they can replace Renga
  packages, or the `haiku` package, with upstream's; read the plan and refuse that). Run
  `buildvm-ports sync` after any of them. `haikuporter --get-dependencies` only through `/Ports/build.sh`.
- **Never use HaikuPorts' recipe for a Renga port**, not even an older or newer version of it: a package of
  a RengaPorts port name comes only from RengaPorts main's recipe, with Renga's revision (100 and up).
- **Publishing** (RengaPorts `tools/update-repo.sh <package>.hpkg ...`). It reads name, version, revision
  and vendor from each package and refuses, before changing anything: a vendor other than `Techniix`; a
  version-revision not newer than the published one (`--force` publishes it anyway, with a warning); a
  package with no recipe on `origin/main` or with a revision other than that recipe's `REVISION`; packages
  made outside RengaPorts (`haiku*` and `renga_wayland` from the Renga build, `opence` from its import
  workflow) unless `--allow-non-recipe` is given, and no other names even then. It stops if the `packages`
  branch cannot be fetched (`--init` only for a first publish), prints `replaces: old -> new` and
  `removes:` for every change, and pushes with a lease on the commit it fetched: a concurrent publish (the
  OpenCE import workflow, another run) makes it fail, never get overwritten; run it again. Its tests:
  `tools/tests/test-update-repo.sh` in RengaPorts.
- **How the image pins Renga packages.** The Renga image does not take whatever the repository serves: each
  package is pinned by version and SHA-256 in `build/jam/repositories/RengaPorts/x86_64` (and HaikuPorts'
  in `HaikuPortsCurrent/x86_64`), and a pin wins over upstream's list (see "Packages" above). A newly
  published package reaches an image only through a pin change; check the pinned file with
  `package_repo list -v` before changing a pin, and mirror it with `tools/renga/mirror-pins`.

Testing in the VM: extract the package (the directory must exist), quit the program, and start it with
the extracted libraries first; `listimage <team>` shows which libraries it loaded:

```sh
mkdir -p ~/<name>test && package extract -C ~/<name>test <hpkg>
hey WebPositive quit
LIBRARY_PATH=/boot/home/<name>test/lib:%A/lib:/boot/home/config/non-packaged/lib:/boot/home/config/lib:/boot/system/non-packaged/lib:/boot/system/lib \
  /boot/system/apps/WebPositive http://127.0.0.1:8000/index.html &
```
Serve pages in the guest with `python3 -m http.server -b 127.0.0.1 8000` (run in the pages' directory): the
`-b 127.0.0.1` is needed in the guest.
`renga-buildvm screendump shot.png` takes a screenshot (QEMU monitor); the guest's sound is recorded to
`audio.wav` in the VM directory (virtio-sound, written only while a stream plays). The screen saver
blanks the display after a long build: run `/boot/system/non-packaged/bin/ce_screensaver_off` (harness
images) or move the pointer (`renga-buildvm monitor "mouse_move 20 20"`).

Timings (QEMU, Ryzen 5 7600X host, 8 vCPUs, 12 GB): boot to SSH about 10 s, shutdown about 3 s;
`pkgman install haikuporter git` 25 s; HaikuPorter's first run re-indexes the haikuports tree in about
2 minutes; haikuwebkit 1.10.0 (7207 ninja steps, `-j8`) 4 h 55 min from start to packages.

Known problems (2026-11-27):
- The system volume cannot be grown: `resizefs /boot` reports that the disk system does not support
  resizing, and BFS's `BFS_IOCTL_RESIZE` back door panics the kernel (`ASSERT FAILED Journal.h:31`, the
  journal lock is not held). With about 150 MB free, larger builds (Mesa) need a larger image.
- `pkgman`, while installing HaikuPorter and the build dependencies, also upgraded libraries of the
  guest (sqlite, expat, ffmpeg6 6.1.6 and others; the exact list was not kept). Packages built afterwards
  require the newer versions, `sqlite >= 3.53.4` and `haiku >= hrev60381_519`: install them on a Renga
  system that has these, or build in a VM whose image already matches the target.
- HaikuPorter (python3.14 3.14.10) crashed with a segment violation in `_Py_type_getattro` right after
  "cleaning chroot folder" of the haikuwebkit build (exit status 149; the harness image's debug_server
  setting kills crashing programs), before moving the packages; both packages were complete.

### The Renga package boundary (maintainer direction M-4)

Since batch 17 the package tools themselves keep Renga's packages from being replaced by a build
from another source (docs/design/renga-package-boundary.md):

- **What counts as Renga's.** A package that provides `renga_package` (every system package the
  image builds, and every RengaPorts recipe). During the transition, a package also counts when its
  vendor is Techniix and it is a system package, was built by the Haiku build system, or requires
  `renga`. New RengaPorts recipes must carry the marker; `update-repo.sh` refuses packages without it.
- **What happens.** pkgman, Renga Depot, SoftwareUpdater and HaikuPorter's `--get-dependencies`
  keep the Renga package. A foreign build that would replace or shadow it is hidden, and the tools
  name it ("kept … (Renga); HaikuPorts offers …, not taken"). package_daemon refuses any
  transaction that replaces one without the exact confirmation.
- **On purpose:**
  - pkgman: `--allow-non-renga=<renga package>[,…]` with `install`, `update` or `full-sync`. It is
    asked once, and with `-y` it goes ahead. `-y` alone never implies it, so HaikuPorter and
    scripts stay refused.
  - Renga Depot: "Install anyway" or "Replace anyway". Cancel is the default.
- **The switch.** "Protect Renga's packages from replacement by other sources" in the Repositories
  preference or in Renga Depot's Settings window. It writes
  `/boot/system/settings/package-boundary` (`guard on|off`, `keep_restore_points <n>`) and is on by
  default. Off, nothing is refused, but the warnings and the labelled restore point stay. In the
  build VM it stays on.
- **Restore points.** A replacement first saves the old state. Its label is "Before replacing Renga
  packages, <date>": in the boot menu, Control Panel's "Boot and recovery" and `bootstate list`.
  The pairs are in the state directory's `renga-replaced` file.
  - The clean-up keeps the newest N such states (default 3; Control Panel sets N).
  - "Remove…" in "Boot and recovery", or `bootstate remove [--home] <state>`, removes one. It
    refuses the running and last working state, and needs `--force` without a readable boot state
    file.
  - For home, pkgman prints only the old state's path.

## Revision and hrev tags

The "Renga hrev tag" workflow (`.github/workflows/ce-hrev-tag.yml`) pushes the nearest upstream `hrev` tag
on every push to `ce/main` (roadmap [F-21](../../RENGA_MASTER_ROADMAP.md#f-21-hrev-tag-workflow-and-branch-model)).
Images carry a revision such as `hrev60381+427` that names the Renga commit.
