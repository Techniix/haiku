# The Renga package boundary: no accidental swap of Renga packages

**Status: complete** (M-4 PR 6, 2026-12-04).
- **Merged:**
  - PRs 1-5: #81, #91, #93, #94, #95;
  - PR 6: the deferred items, SoftwareUpdater and drop-in tests, docs.
- **Done: the build-VM HaikuPorter check (section 7, "Real HaikuPorter"),** 2026-12-05, QEMU Tested
  (build VM). The VM was prepared with image 2026.12.05-batch17 (Renga 4ff4f4dd32, hrev60381+1072),
  with the old system disk kept. HaikuPorter 1.5.3 ran `--get-dependencies` for a temporary recipe:
  - **Method: an equivalent crossing.** No HaikuPorts binary is newer than a Renga build (Renga
    revisions start at 100), so the literal "higher version" case cannot occur. The recipe instead
    needed a build only HaikuPorts' package satisfies: `BUILD_REQUIRES` `libsdl2 < 2.32.74`, against
    Renga's 2.32.74-101 and HaikuPorts' 2.32.10-3.
  - **Result:** HaikuPorter exited 1 with "kept libsdl2-2.32.74-101 (Renga); HaikuPorts (HaikuPorts)
    offers libsdl2-2.32.10-3, not taken: --allow-non-renga=libsdl2". libsdl2 stayed 2.32.74-101, and
    no activation state was made.
- Originally a design note for batch 17, written before any code.

- **Sources:** maintainer direction M-4 (2026-11-29); decision A-7 (system packages are updated only by
  a new image; the Renga repository carries no system packages); M-3 and PR #75, merged at ea91c7b501 (package-integrity
  check, Renga images without Haiku's repository, the repository migration job).
- **What each PR does with it:** every PR in section 8 names the section it implements and the
  regression test that holds it.
- **Line numbers** refer to `origin/ce/main` at 61a4264bbd.

## 0. The problem, in the code

- The solver puts Renga's and Haiku's vendors into one vendor class
  (`src/kits/package/solver/libsolv/LibsolvSolver.cpp:608-618`, `kSystemVendors = { "Techniix",
  "Haiku Project" }`). It was added so that a Renga build in the Renga repository can replace a
  HaikuPorts build on update. Vendor classes are symmetric, though. The same rule lets a HaikuPorts
  package with a higher version replace a Renga package on `pkgman update` or `full-sync`. On ce/main
  this replaced `haiku_loader`, `haiku_datatranslators` and `webpositive` with upstream's hrev builds
  (PR #75, run 20261129-102412).
- PR #75 (merged at ea91c7b501) closes the main path: Renga images ship without Haiku's repository. Nothing in the package
  tools themselves knows what a Renga package is, though. Any of these can still bring back the swap:
  a re-added repository, a HaikuPorts package with a higher version, or a local `.hpkg`.
- PR #75's check recognises "protected" packages by an `hrev` in the version or by vendor Techniix.
  M-4 asks for a marker that the package carries, not a version rule.

Every client goes through the same libpackage code, and every change goes through one daemon:

| Client | Path to a change |
| --- | --- |
| pkgman | `src/bin/pkgman/PackageManager.cpp` subclasses `BPackageManager`. Its plan is printed by `_PrintResult` (`:356-415`) and confirmed in `ConfirmChanges` (`:139-155`). |
| HaikuPorter `--get-dependencies` | Runs `pkgman install -y <requires>` (haikuporter 1.5.3, `HaikuPorter/DependencyResolver.py:239`). It reads stderr on failure (`:246-253`). |
| Renga Depot (HaikuDepot, shown as "Renga Depot", `src/apps/haikudepot/HaikuDepotConstants.h:37-42`) | `packagemanagement/PackageManager.h:45` subclasses `BPackageManager`. Installs go through `InstallPackageProcess.cpp:128-143` and are confirmed in `ResultWindow` (`PackageManager.cpp:299-326`). |
| SoftwareUpdater | `BPackageManager` update (`src/apps/softwareupdater/CheckAction.cpp:53`) |
| package_daemon, for files the user drops into `packages/` | `src/servers/package/PackageManager.cpp:58-131` (`HandleUserChanges`, a `BPackageManager` with its own windows) |
| Everything | `BPackageManager::_AnalyzeResult` (`src/kits/package/manager/PackageManager.cpp:458-509`) → `_CommitPackageChanges` (`:688-717`) → `BDaemonClient::CommitTransaction` (`src/kits/package/DaemonClient.cpp:124`) → `PackageDaemon::MessageReceived` (`src/servers/package/PackageDaemon.cpp:87-104`) → `Volume::_CommitTransaction` (`Volume.cpp:1470-1510`) → `CommitTransactionHandler::HandleRequest` (`CommitTransactionHandler.cpp:204-244`) |

## 1. Identity: what makes a package a Renga package

**Decision: a Renga package is one that provides the resolvable `renga_package` (version 1, the
marker's scheme version).** The tools never look at the version or revision.

| Candidate | Verdict |
| --- | --- |
| Vendor `Techniix` | Not chosen as the marker. The vendor is a per-builder setting, not a per-recipe one (`haikuports.conf` `VENDOR`, `docs/claude/build-and-release.md:121`). Every recipe built in the build VM gets it, including a stock HaikuPorts recipe built there by mistake, which is exactly the M-3 accident. It is also what the solver's vendor class reads. It stays a publishing rule (`update-repo.sh` refuses other vendors) and a transition rule (below). |
| The `renga >= 1` requirement | Not chosen. It means "needs Renga to run", not "is Renga's". System packages *provide* `renga` (`src/data/package_infos/generic/haiku`, the `renga=%HAIKU_VERSION%` line), they do not require it. A partner port can need Renga's APIs without being Renga's package. It stays what it is: stock Haiku refuses RengaPorts packages because of it. |
| Provides `renga_package` | **Chosen.** It is set deliberately per package: by the Renga build for system packages and by each RengaPorts recipe. It survives vendor settings. `package list -i` shows it, and a test can check it. It is versioned, so the scheme can change later. Nothing may require it, so it never affects solving. |
| A new hpkg attribute | Rejected. It changes the hpkg format (`headers/os/package/hpkg/`, protected), the `package` tool and HaikuPorter, which cannot set unknown attributes. |

**What it protects against: accidents, not malice.** A HaikuPorts or third-party package can declare
any vendor or provides. A forged `renga_package` makes a package count as Renga's. That is a supply-chain
attack, and repository trust and signing are what answer it, not this guard. The guard stops the cases
that have actually happened: a higher version elsewhere, a re-added repository, a stray local file, a
build tool that installs dependencies on its own.

**How it is added.**
- **System packages built by the image.** `build/jam/PackageRules:104-118` already substitutes
  `%HAIKU_DISTRO_VENDOR%` (Techniix on Renga builds, "Haiku Project" on `official`). A second
  placeholder, `%RENGA_PACKAGE_PROVIDES%`, becomes `renga_package = 1` on Renga builds and an empty
  line on `official`. It goes into the `provides` block of every template in `src/data/package_infos/`
  (`haiku`, `haiku_loader`, `haiku_devel`, `haiku_datatranslators`, `webpositive`, `renga_wayland`, the
  secondary-architecture ones, and the others). A missing template fails the marker-coverage check
  (section 7).
- **RengaPorts recipes.** Every package and sub-package (`PROVIDES`, `PROVIDES_devel`, …) adds
  `renga_package = 1` (Techniix/RengaPorts PR #6, with a revision bump per recipe).
  `docs/PORTING-TO-RENGA.md` in RengaPorts documents it.
  - Correction (PR 1): not every recipe requires `renga`. Only the main packages of libsdl2, libsdl3,
    ffmpeg6 and mesa do. haikuwebkit, libglvnd and cubeb do not, and no sub-package does (`_devel`,
    `_avdevice`, `_tools`, `mesa_eglvnd`, `mesa_lavapipe`). opence (imported from OpenCE's releases,
    no recipe) does not either.
- **`update-repo.sh` (M-3 publishing check, `docs/claude/build-and-release.md:208-217`).** It also
  refuses a package that does not provide `renga_package`, and any package that *requires* it. Its test
  gets one case per refusal. `buildvm-ports` quarantines a package with a RengaPorts name that lacks
  the marker, in the same way it quarantines a foreign vendor today.
- **Transition (legacy rule).** Until every published RengaPorts package and every pin carries the
  marker, a package without it also counts as Renga's if its vendor is exactly `Techniix` and at least
  one of these holds:
  - it has the `system_package` flag;
  - its packager is "The Haiku build system", which covers Renga's system packages from older images;
  - it requires `renga`, which covers RengaPorts packages from before M-4.

  Vendor alone is not enough, because a stock recipe built with the build VM's `haikuports.conf` has
  it too.

  Until the rebuilds, the rule covers only 3 of the 13 packages published on 2026-11-29:
  libsdl2-100, libsdl3-106 and mesa-101. ffmpeg6 is not published. The other 10 are unprotected until
  they are rebuilt with the marker: haikuwebkit and haikuwebkit_devel, libglvnd and libglvnd_devel,
  libsdl2_devel, libsdl3_devel, mesa_devel, mesa_eglvnd, mesa_lavapipe and opence. The rule is not
  widened for them.

  Of the 9 RengaPorts packages the renga image ships since PR #75 (which added haikuwebkit-102), the
  rule covers 3 (libsdl2, libsdl3, mesa). The other 6 are haikuwebkit, libglvnd, libglvnd_devel,
  mesa_devel, mesa_eglvnd and mesa_lavapipe. `marker.coverage`
  therefore fails on renga-raw until the image pins move to rebuilt, marked packages (section 7). `Origin()` labels these packages "Renga (unmarked)", so the check output shows what still
  relies on the rule. The rule is removed in a later PR, with a decisions-log entry, once the
  marker-coverage check shows no such package.

One function decides, compiled once into libpackage and used by every layer:
`BPackageKit::BPrivate::RengaBoundary::IsRengaPackage(const BPackageInfo&)`, in
`headers/private/package/manager/RengaBoundary.h` and `src/kits/package/manager/RengaBoundary.cpp`.

## 2. Where the guard sits

**Decision: two layers that share one rule.** libpackage gives the clear message and the
choice. package_daemon is the backstop that no client can skip. libsolv itself is not changed.

**The rule ("a crossing").** Let D be the packages a transaction deactivates and A the packages it
activates. R is the set of Renga packages active in the system and home locations. The rule has two
parts.

*Replacement.* A Renga package r in D is crossed if:
1. A has a package with r's name that is not a Renga package; or
2. A has a non-Renga package f where f `replaces` r, f conflicts with r, or r conflicts with f
   (replacement under another name); or
3. A has any non-Renga package at all, and nothing in A takes r's place (a removal caused by a
   foreign install). "Takes r's place" means a Renga package in A that has r's name or lists r in its
   `replaces`. For rule 3 the pairs name r and each non-Renga package in A, one pair per foreign
   package.

*Shadowing.* Nothing in R has to be deactivated for a foreign package to take over:
4. A non-Renga package f in A is a **shadow** if it provides a resolvable that a package r in R also
   provides (`lib:`, `cmd:`, `devel:` or a package name), and f's location is r's location or one
   searched before it. Home is searched before system:
   - `data/system/boot/SetupEnvironment:31-32` puts `$HOME/config/lib` and `bin` first;
   - within one location, packagefs gives a file of a non-system package to the newer package
     (`PackageNode.cpp:131-148`).

   Two cases are not shadows:
   - **Same location, system package.** In the same location, r is shadowed only if r is not a
     `system_package`: packagefs always gives the file to a system package over a non-system one
     (`PackageNode.cpp:138-145`), so a HaikuPorts package that also provides, say, one of the
     `cmd:` resolvables of Renga's `haiku` package (`src/data/package_infos/generic/haiku:19-55`) is
     no shadow there. Home over system counts whatever the flag, because the search paths, not
     packagefs, decide there.
   - **An existing neighbour.** f is not a shadow if a package of f's name is in D and provided the
     same resolvable: an update of a foreign package that already coexists with r adds nothing new.

   A shadow is refused like a crossing. The pair named in messages and confirmations is f and the
   shadowed r.

**Three behaviours left open above, as decided in the PR 1 review and implemented by
`RengaBoundary::FindCrossings`:**
- Rule 3 applies to r only when rules 1 and 2 did not already name r, so a same-name replacement
  gives one pair, not one per foreign package.
  - It counts only foreign packages in A that are tied to r (r's name, `replaces` r, or a conflict
    either way), that provide something r requires (added in PR 2, below), or whose name is new:
    no package of that name is active in its location.
  - An update between two foreign builds of an unrelated package that is already active is
    therefore no "foreign install".
  - The caller passes all active packages, not only R.
- Rule 4 compares against the Renga set *after* the transaction: R minus the packages in D, plus
  the Renga packages in A. A Renga package being replaced is not shadowed, and a Renga package
  being activated is.
- A foreign package refused only because its name is on the image's system package list (below)
  has no Renga package to pair with. It is reported as rule 5 (`RULE_LISTED_SYSTEM_NAME`) with no
  Renga side, unless rule 1 already names it.
  - It is confirmable like any crossing: the override (section 3) applies to it.
  - Its confirmation pair is `system:<name> -> <foreign file>`. `RengaBoundary::ConfirmationPair`
    and `IsConfirmed` accept that form.
  - PR 3 implements the daemon side.

**Decided in PR 2 (implemented in `BPackageManager` and pkgman):**
- **Rule 3 and foreign dependencies (the PR 1 review's open point).** A foreign package in A that
  only updates an active one counts for rule 3 when it provides a resolvable that r requires (by
  name). Recommended and implemented: a solver that drops r because a foreign dependency changed
  under it is exactly the accident M-4 is about, and only the update of r's own dependency can
  cause that. If r stays, or a Renga package takes its place, nothing is flagged. Unit cases
  `unit.rule3.foreign_dependency_update` and `unit.allowed.foreign_dependency_update_kept`.
- **R for hiding.** `Init()` copies the installed packages of each installed repository as it is
  added: the system repository always, home when home is the installation location. A system
  package can neither cross nor shadow one in home (home is searched first), so home packages
  matter only for a home transaction; the daemon's own `PackageManager` thus never has to ask the
  roster (and through it the daemon) for them.
- **Override names (architect decision, PR 2 review, reversing the PR's first draft).** A name
  covers a crossing or a hidden candidate only when it is the Renga side of the pair: the Renga
  package's name, or for rule 5 the listed system package name (which equals the foreign name).
  The foreign package's name never unlocks anything. The bare flag covers the packages named on the
  command line by their Renga names, so a same-name file works (its name is the Renga name). For a
  shadow under another name the user names the shadowed Renga package, as the refusal message and
  the hidden-candidate lines suggest. Bare `--allow-non-renga` on `update` without names, or on
  `full-sync` (which takes none), is refused with a message asking for the names. Harness check
  `override.foreign_name_does_not_unlock`.
- **Reports.** Hidden candidates reach the client through a new `UserInteractionHandler` virtual,
  `ReportHiddenForeignCandidates()`, appended at the end (default: nothing). pkgman prints them on
  stderr, also before "Nothing to do" and before a "Failed to find a match" error. The pairs an
  override confirms are kept (`BPackageManager::RengaConfirmations()`) and printed as
  `confirmed replacement: <pair>`; PR 3 sends them with the transaction. A refused plan also
  reports the hidden candidates that matter, before the refusal.
- **For PR 5.** Renga Depot and SoftwareUpdater keep the default (no-op)
  `ReportHiddenForeignCandidates()` until PR 5 shows them. `Init()` reads the switch once per
  `BPackageManager`, so PR 5 must make Depot read it for each transaction (a new manager per job,
  or a re-read), never only once per Depot session.
- **`pkgman full-sync -R`** (`BPackageManager::FullSync(bool refresh)`), so the harness can run a
  full-sync on its test repositories only.

**Decided in PR 3 (package_daemon's backstop):**
- **The confirmations** travel in `BActivationTransaction` as the string field `renga confirmed
  replacements`. It is archived only when there are pairs, so a transaction without confirmations
  archives exactly as an old client's; a missing field reads as an empty list.
  `BPackageManager::_PreparePackageChanges()` adds, per transaction, the pairs of the crossings the
  override allowed in that transaction's location (switch on), the same pairs pkgman prints as
  `confirmed replacement:`.
- **R in the daemon** is the set `BPackageManager` uses: the packages active in the transaction's
  volume, and for home also the system volume's (the root's job thread serializes all commits, so
  that state is stable). A plan pkgman accepted without an override therefore has no crossing in
  the daemon either. `RengaBoundary::CountUnconfirmed()` does the pair matching (unit checks
  `unit.daemon.*`).
- **The error.** `B_TRANSACTION_RENGA_PACKAGE_REPLACEMENT_REFUSED = 1000`. Error package: the first
  unconfirmed crossing's Renga file, or the listed system name for rule 5; `String1`: the foreign
  file and its origin (`Origin()` for an installed package, since the daemon knows no repository);
  `String2`: the number of unconfirmed crossings. `FullErrorMessage()` gives the text every client
  prints (pkgman: `*** failed to commit transaction: Refused to replace …`).
- **The switch off.** The daemon still computes the crossings and keeps their pairs
  (`CommitTransactionHandler::RengaReplacementPairs()`) for PR 4's restore-point label.
- **First-boot processing is skipped safely.** In that mode `_ApplyChanges()` moves no file and
  changes no activation (it only runs `_PrepareFirstBootPackages()`), and `_ReadPackagesToActivate()`
  accepts only packages already in the volume's state. A client that sets the flag gains nothing.
- **The drop-in path.** The daemon's `Root` catches `BPackageBoundaryException` and asks with the
  crossing list, "Replace anyway" and Cancel (the default). "Replace anyway" reruns the change with
  the override, so the confirmations go with the commit. A refused file stays in `packages/`,
  inactive. A system without an activation file (no transaction since installation) would load it
  at the next boot, because packagefs then loads the whole directory, so `Volume::
  KeepPendingPackagesInactive()` writes the activation file in that case (temporary file, then
  rename). Not harness-covered (a modal window, section 7).

These are not crossings:
- a removal with nothing foreign activated (`pkgman uninstall`);
- Renga replacing Renga;
- a Renga package replacing a foreign one. The vendor class at `LibsolvSolver.cpp:608-618` stays
  for this case.

**Two deliberate transactions, one after the other** (uninstall the Renga package, then install a
foreign one with its name) are not an accident and are not refused. There is one exception, which
I recommend because of A-7: the image writes the list of Renga system package names into the `haiku`
package (read-only under packagefs, `data/package-boundary/system-packages`). The list holds the
system packages the image ships that are built from this tree's templates. It does not hold
HaikuPorts' or RengaPorts' packages in the image, and it does not hold every template in
`src/data/package_infos`. Optional packages the image does not ship (`haiku_extras`,
`haiku_unittests` outside test builds, `netfs`, `userland_fs`, the cross-devel packages) are not
affected by it.
- Names come from the packages' preprocessed package infos, so a hybrid's `webpositive_x86` is
  named correctly.
- The list is written after the whole image definition, including `common-tail` and
  `OptionalPackages`, has run.

Which builds get what:
- every non-official build gets the marker;
- every non-official, non-bootstrap build also gets the list (the bootstrap build's `haiku`
  package comes from `HaikuBootstrap`, which has no list);
- official builds get neither. A
foreign package with one of the listed names stays hidden and refused even when no Renga package of
that name is active, so a system package changes only with a new image; a system package the user
removed comes back only with a new image or by booting an old state. The list is generated at build
time, which touches `build/jam/` (PR 1).

**Layer 1: libpackage (`BPackageManager`). It covers pkgman, HaikuPorter, Depot, SoftwareUpdater and
the daemon's own user-change handling.**
- **Before solving: hide foreign candidates.** While `Init()` adds remote repositories
  (`PackageManager.cpp:131-146`, `_AddRemoteRepository` `:804-840`), it drops the solver package of
  each non-Renga remote package that rules 1, 2 or 4 would flag against R, or whose name is on the
  system package list. R covers both locations. That matters for `pkgman install -H`: there the system
  repository is added as a regular repository, not as the installed one (`:111-127`), so "installed
  Renga packages" alone would miss the system's. Both installed repositories are added before the
  remote ones (`:109-129`), so R is known by then. Hiding calls
  `BSolverRepository::RemovePackage`/`DeletePackage` before `builder.AddToSolver` and records each
  hidden candidate with its repository. Effects:
  - `pkgman update` and `full-sync` keep the Renga package and still update everything else.
    Refusing the whole update would block every update for as long as HaikuPorts has a higher
    version of one package.
  - `pkgman install -y 'libsdl2>=2.34'` (HaikuPorter) fails with the solver's normal "nothing
    provides" problem.
  - In both cases a hidden candidate is reported (section 4), for example: "kept
    libsdl2-2.32.74-100 (Renga); HaikuPorts offers 2.34.0-1, not taken: --allow-non-renga=libsdl2".
  - A hidden candidate is reported only if it matters here, so plans don't fill up with noise:
    - it is newer than the Renga package it would replace (update and full-sync); or
    - it matches a specifier the user gave; or
    - it provides a dependency named in a solver problem.

    pkgman prints the report, Depot's problem window and result window list it, and SoftwareUpdater
    lists it in its update list.
- **After solving: check the plan.** `_AnalyzeResult` (`:458-509`) computes crossings and shadows
  from `PackagesToDeactivate`/`PackagesToActivate` and R. It does this whatever the solver mode
  (install, update, full-sync, verify) and whatever the package source, including local files in
  `MiscLocalRepository`, which are never hidden. With a crossing and no override, it throws a new
  `BPackageBoundaryException` (`headers/private/package/manager/Exceptions.h`).
  - The exception **derives from `BFatalErrorException`**. Its message lists each crossing: the Renga
    package, its version and origin; the foreign package, its version, repository and origin.
    Today's catch blocks handle only `BNothingToDoException`, `bad_alloc`, `BFatalErrorException` and
    `BAbortedByUserException` (`pkgman.cpp:90-106`, `Root.cpp:460-475`). Any other type would call
    `std::terminate` in pkgman, and on the user-change path it would kill package_daemon.
  - Old catch sites therefore print the message and stop. pkgman exits 1 with the list on stderr, and
    HaikuPorter propagates it.
  - Depot and the daemon catch the subclass first and ask (section 3).
- **Why not in libsolv.**
  - Vendor classes cannot say "one way only".
  - A `SOLVER_LOCK` job, or any new solving mode, needs a new virtual in `BSolver`
    (`headers/os/package/solver/Solver.h`). That is a public, protected header, and the change alters
    a vtable.
  - A check after solving sees the final plan, whichever job produced it.

**Layer 2: package_daemon. It covers every client, including custom tools and old binaries.**
- `CommitTransactionHandler::HandleRequest(const BActivationTransaction&)` reads both sides: the
  packages to deactivate (`_GetPackagesToDeactivate`, `:290-311`) and the packages to activate, read
  from the transaction directory (`_ReadPackagesToActivate`, `:314-414`). Between those calls and
  `_ApplyChanges()` (`:226`), the new `_CheckPackageBoundary()` runs the same rules on
  `Package::Info()` (`Package.h:35`). For shadows in home, R also takes in the system volume's active
  packages.
- Every crossing and shadow must appear as an exact pair, `<renga file> -> <foreign file>`, in the
  transaction's confirmations (section 3). If one is missing, the commit is refused with the new
  error `B_TRANSACTION_RENGA_PACKAGE_REPLACEMENT_REFUSED`. The error package is set to the Renga
  package; `String1` is "the foreign package (its origin)" and `String2` is the count. Nothing on disk
  has changed at that point.
- **What the backstop is.** It is accident protection, not a security boundary.
  - Any client can set the confirmations field.
  - A confirmation cannot be replayed: the change-count check (`:208`) ties a transaction to one state
    of the volume.
  - pkgman's `-y` never sets the field.
- **Skipped for first-boot processing** (`fFirstBootProcessing`, `:210`). That transaction is built by
  the daemon itself from the packages already active in the image (`Volume.cpp:375-388`), so it
  activates nothing new and deactivates nothing.
- **Skipped for non-system roots'** no-transaction path (`HandleRequest()`, `:248`;
  `Root.cpp:448-451`): files a user moved by hand on another volume.
- **With the switch off** (section 5), the daemon still computes crossings, but only to label the
  restore point. It refuses nothing.
- The daemon only answers messages and cannot hold a dialog for a client. The one exception is its
  own user-change path (`Root.cpp:455-459`), which has windows: there, the daemon's `PackageManager`
  catches the exception and asks with the same dialog as Depot.

## 3. Override, ABI and restore point

**Override.**
- **pkgman.** `--allow-non-renga[=name,...]` on `install`, `update` and `full-sync` (`command_*.cpp`
  getopt tables, for example `command_update.cpp:73-79`).
  - With names, only those Renga packages' foreign candidates are unhidden and may be crossed.
  - Without names, it covers the packages named on the command line. An `update` or `full-sync`
    without package names needs the list, so one flag cannot open the whole system.
  - Without the flag, a crossing is refused (exit 1, and the message gives the exact flag to use),
    interactive or not.
  - With the flag, interactively, pkgman prints the crossings and asks "Replace these Renga packages?
    A restore point is made first." The default answer is no.
  - With the flag and `-y` it proceeds. `-y` alone never implies the flag, so HaikuPorter and scripts
    stay refused.
- **Renga Depot.** It catches the exception and shows a dialog with one line per crossing, both
  versions and both sources, and the restore-point sentence. The buttons are Cancel (the default) and
  "Replace anyway", which reruns the job with the override.
- Installing a foreign package whose name matches an installed Renga package is a special case. Depot
  installs by name only (`InstallPackageProcess.cpp:143`), so hiding would turn that into "nothing to
  do". Depot's preflight (`MainWindow::_QuickPreflightForPkgInstall`, `MainWindow.cpp:1607`) asks first
  instead.

**ABI (add-only).** No public class changes layout or vtable.
- `BPackageManager` (private: `headers/private/package/manager/PackageManager.h`, namespace
  `BManager::BPrivate`) gains:
  - `SetRengaBoundaryOverride(const BStringList& names)`;
  - `HiddenForeignCandidates()`;
  - the crossing list of the last plan;
  - private members.
- New `UserInteractionHandler` virtuals, if the Depot and SoftwareUpdater reporting needs any, are
  appended at the end of the class. All of its subclasses are in this tree: pkgman, Depot,
  package_daemon and SoftwareUpdater.
- `BActivationTransaction` (private: `headers/private/package/ActivationTransaction.h:21-73`) gains
  `ConfirmedReplacements()`/`AddConfirmedReplacement()`. Each entry is a pair,
  `<renga file> -> <foreign file>`. They are archived as a new string field (`Archive`,
  `ActivationTransaction.cpp:209-221`). An archive without the field means an empty list, so old
  clients are refused for crossings and accepted otherwise.
- With the override, `BPackageManager` fills the list with exactly the pairs it showed, so a
  confirmation covers exactly the plan the user saw.
- These private classes change size. Every user is built in this tree and ships in the `haiku`
  package. An out-of-tree program built against these private headers must be rebuilt.
- `headers/os/package/CommitTransactionResult.h:44` gets one enum value appended to
  `BTransactionError`: `B_TRANSACTION_RENGA_PACKAGE_REPLACEMENT_REFUSED = 1000`.
  - The explicit number sits well apart from upstream's values, so upstream can add more without a
    collision.
  - Its text goes in `CommitTransactionResult.cpp` (`:479-497` lists the others).
  - This is a protected public header, so the PR needs `Architect-Approved: yes`. `renga-abi-check`
    sees only additions.

**Restore point. What exists today:**
- Every commit already creates the old state directory, before any package moves
  (`_CreateOldStateDirectory`, `CommitTransactionHandler.cpp:422`, `:459-540`).
- The replaced packages are moved into it (`_RemovePackagesToDeactivate`, `:425`).
- After activation, the commit writes the note `restore-point` (`_RecordRestorePoint`, `:554-597`;
  `headers/private/shared/boot_state.h:66-70`).
- The boot menu (`src/system/boot/loader/package_support.cpp:325-344`) and Control Panel's "Boot and
  recovery" page (`src/apps/controlpanel/ControlPanel.cpp:376-480`) list it as "Before the update of
  …" (`format_state_label`, `boot_state.h:339-355`).
- pkgman prints "Old activation state backed up in …" (`src/bin/pkgman/PackageManager.cpp:325`).
- There is no API for a named restore point outside a transaction, and none is needed: the old state
  *is* the system as it was just before the override.

**What M-4 adds:**
- **Before anything moves.** For a transaction with confirmations, or, with the switch off, with
  crossings (section 5), the daemon writes the note right
  after `_CreateOldStateDirectory`. It has three lines: `replaced <time>`, `changes <count>` and
  `reason renga-replacement <count>`. If the note cannot be written, the transaction fails. Today's
  note failures are only logged (`:543-553`).
- **The pair names go in a separate file**, `renga-replaced` in the same directory, one pair per line,
  because the boot loader reads only 511 bytes of the note (`package_support.cpp:335-340`, a 512-byte buffer).
- **The reason line survives activation.** `_RecordRestorePoint` rewrites the note with
  `B_ERASE_FILE` after activation (`:569-570`), so it keeps an existing `reason` line.
- `format_state_label` reads the reason and gives "Before replacing Renga packages, <date>".
- **Cleanup** keeps 10 states (`CleanUpAdminDirectoryRequest`; `kCleanUpKeepStates`, `pkgman.h:46`).
  It also keeps the newest restore point with that reason.
- **What the user is told.** For the system location, pkgman prints the label and where to start the
  restore point from: "Boot and recovery" in Control Panel, or the boot menu. Depot shows the same
  line in its result. The boot menu starts only system states, so for a home-location transaction
  pkgman prints only the old state's path, not "restore point".
- `boot_state.h` is also compiled into the boot loader, so this PR counts as a boot-path change: an
  Opus review and one quick default-profile boot run.

**Decided in PR 4:**
- **When.** The daemon labels a state when its crossing pairs (`RengaReplacementPairs()`) are not
  empty. With the switch on, a transaction with an unconfirmed crossing never gets that far, so this
  means "confirmed"; with it off, "accepted". The count in the reason line is the number of pairs.
- **The early note** is written and synced right after `_CreateOldStateDirectory`, then
  `renga-replaced`. If either fails, the transaction fails with `B_TRANSACTION_FAILED_TO_ACCESS_ENTRY`
  (path and system error set). `Revert()` removes the state directory with both files: it is the
  `FSTransaction` create operation, removed recursively. No package has moved yet.
- **Fault injection** for the harness: while `administrative/renga-test-fail-restore-point-note`
  exists, the early note fails, and the error names that file. Only transactions that would be
  labelled look for it. (No compile-time harness define exists for daemon code; `CE_HARNESS` only
  selects image contents.)
- **The rewrite** after activation reads the first 511 bytes of the note and keeps its `reason` line.
  It writes `restore-point.new`, syncs it and renames it over the note, so a full disk or a power cut
  leaves the early note in place. The note stays about 80 bytes, so the boot loader reads it whole.
- **Cleanup (architect brief, 2026-12-03, wider than "the newest" above).** `CleanUpAdminDirectoryJob`
  never removes a labelled state, and such states do not count toward the states it keeps. A state
  counts as labelled if its note has the reason line or it holds `renga-replaced` (which survives a
  lost note). Only the
  user removes one, by deleting its directory. pkgman's `cleanup` and its "can be cleaned up" count,
  and SoftwareUpdater, all use that job. Depot runs no cleanup.
- **pkgman** prints `[system] Restore point: <label>` and a line naming "Boot and recovery" in
  Control Panel and the boot menu. For home it prints only
  `The replaced Renga packages are kept in "<path of the old state>".` It reads the note, so the
  switch-off case is covered too.
- **Moved to PR 5:** Depot's result line. Depot cannot override until PR 5's dialog, and its
  `ProgressTransactionCommitted` is still upstream's empty stub.
- **Hand-dropped packages:** packages moved into the directory by hand and applied without a
  transaction (`HandleRequest()` without one, non-system roots) get an unlabelled state, as PR 3's
  check skips that path.
- **Boot loader:** no source change. `format_state_label` (in `boot_state.h`) gives the label to the
  boot menu, Control Panel's "Boot and recovery", the Boot menu preferences, Deskbar and `bootstate
  list`.
- **M-6:** nothing is imported. The restore point is Haiku's own old-state directory, with the note
  Renga's boot loader batch A added.

**Decided in PR 5 (Renga Depot, SoftwareUpdater, the switch, restore point upkeep):**
- **Depot's preflight** (`MainWindow::_QuickPreflightForPkgInstall` → `_RengaBoundaryPreflight`)
  runs a `PackageManager` `Init()` without refreshing. If libpackage hid a candidate with the name
  being installed, it asks ("Install anyway", Cancel default) and lists the hidden candidates. The
  answer allows exactly those Renga names for that one install (`RengaBoundaryChoices`).
- **Depot's model** (`LocalPkgDataLoadProcess`) overrides the boundary for every Renga name. That
  manager only reads, so Depot lists the candidates libpackage would hide, with a badge, instead of
  leaving them out.
- **Depot's install** (`InstallPackageProcess`) creates a new `PackageManager` for every attempt, so
  `Init()` reads the switch for each transaction. A refused plan (`BPackageBoundaryException`) is
  asked about once ("Replace anyway", Cancel default). The rerun gets the override and the shown
  pairs, and its `ConfirmChanges` refuses any pair that was not shown, as the daemon's drop-in path
  does.
- **The result window** (shared `ResultWindow`, Depot and the daemon) marks each crossing:
  ` [<origin> -> <origin>] ⚠ replaces a Renga package: <name>`. A plan with crossings is always
  shown, with every package, also when the user chose all of it.
- **The restore point line** (moved from PR 4): `RengaBoundary::DescribeRestorePoint()` gives the
  label or the home path; pkgman prints it, and Depot shows it in an alert after the commit.
- **Labels:** the Source column says "Renga" for the Renga repository. A candidate from another
  source whose name is an installed Renga package or a listed system package gets the badge
  "⚠ replaces Renga's". The name is the only test there, since Depot's model has no provides, so a
  shadow under another name is caught by the preflight, not by the badge.
- **SoftwareUpdater** lists hidden candidates under "Renga packages kept", with both versions
  (`ReportHiddenForeignCandidates()`).
- **The switch's GUI:** a checkbox in Repositories and in Depot's Settings window, plus a Control
  Panel index entry under "software". Turning it off asks first. Both write through
  `RengaBoundary::WriteSettings()`: a temporary file, then a rename, which keeps the other key.
- **Restore point upkeep (PR #94 review, finding 2).** The settings file gets
  `keep_restore_points <N>` (default 3, 0 to 99). `CleanUpAdminDirectoryJob` keeps the newest N
  labelled states, whatever their age, and removes older ones. Control Panel's "Boot and recovery"
  lists the system and home states; home ones are prefixed "Your own packages:". It has a
  "Remove…" button with a confirmation, which runs `bootstate remove [--home] <state>`, and the N
  control. `bootstate remove` refuses anything that is not a state name, a missing state, and the
  running or last working system state. `bootstate list --home` lists the home states.
- **PR #95 review.**
  - The preflight allows every Renga package the candidate crosses, looking again until the
    candidate is no longer hidden.
  - A rerun keeps the preflight's names and confirms the shown pairs plus those allowed before.
  - A dependency of the allowed package that would replace another Renga package is hidden by
    `Init()`, so it ends in a solver problem, not in the question.
  - The model loader never lets a foreign build overwrite a Renga entry's source.
  - `bootstate remove` refuses:
    - without a readable boot state file, unless `--force`;
    - at or after the active state;
    - the running or last working state.
  - The clean-up never removes the running or last working state.
  - Settings writes use a unique temporary file and re-read the other key.
  - Control Panel runs `bootstate` without a shell and debounces the N control (500 ms).
- **Done in PR 6 (from the PR #95 review):**
  - the preflight confirming by version or pair instead of by name;
  - the preflight off the window thread;
  - the badge's names refreshed when the model reloads;
  - tests for the "plan changed" refusal and SoftwareUpdater's kept list.
- **Decided in PR 6:**
  - The preflight runs in the install process's thread
    (`InstallPackageProcess::_RengaPreflight()`), after the repository refresh, not in the window
    thread.
  - "Install anyway" allows the exact pairs it showed (`<renga file> -> <this build's file>`), and
    `ConfirmChanges` refuses a plan that would confirm any other pair, for example after the
    repository changed between the question and the install (`renga_depot.plan_changed`).
  - The badge's names come from each model load (`RengaBoundaryChoices::SetModelRengaNames()`).
  - SoftwareUpdater needs no network when every configured repository is local (`file://`). Its
    `-v` output lists the kept Renga packages as its window does (`softwareupdater.renga_kept`).
  - package_daemon's drop-in question takes a harness answer file on harness images, so
    `KeepPendingPackagesInactive()` is tested (`daemon.dropin.kept_inactive`).
- **PR #97 review.**
  - Once names are allowed, only the shown pairs are confirmed, even when no pair could be built. The
    Renga file of a pair comes from the installed packages, else from the roster, so it covers a
    Renga package outside the target location.
  - A failed preflight leaves the repository refresh to the install.
  - System-name pairs use the foreign package's name, as `ConfirmationPair()` does.
  - The drop-in answer file can only refuse.
  - `test_dropin` restores what it moved at the start of the next run.
- **Follow-up (after M-4):** the badge lookup keeps the names in a list, and every row checks it under
  a lock; a set or a per-load cache would be cheaper with large repositories.
- **Harness hook:** Depot's `'Trdb'`, on harness images only, answers the question, confirms the
  result window without showing it, and records the question, the lines and the restore point for
  `renga_depot_test`. The dialogs' text and buttons are therefore not harness-tested as windows.

## 4. Origin labels

**Decision: four labels, Renga / Haiku / HaikuPorts / other (`<vendor>`), plus "Renga (unmarked)" during the transition, all from one function,
`RengaBoundary::Origin(const BPackageInfo&, const BString& repositoryIdentifier, bool isLocalFile = false)`.**
An empty identifier alone cannot tell an installed package from a local file, so callers pass
`isLocalFile` for files (PR 1). The marker
decides first; the repository identifier names foreign sources.

| Label | Rule |
| --- | --- |
| Renga | It carries the marker, from whatever repository. |
| Renga (unmarked) | It counts as Renga's only through the transition rule (section 1). It is guarded like Renga; the label shows what still needs a rebuild. |
| Haiku | The identifier starts with `tag:haiku-os.org,2001:repositories/haiku/` (`src/data/repository_infos/haiku:6`). For an installed package, which has no repository: vendor "Haiku Project" with packager "The Haiku build system". |
| HaikuPorts | The identifier starts with `tag:haikuports.org,2013:repositories/haikuports/` (`src/data/repository_infos/haikuports:6`). For an installed package: vendor "Haiku Project" and any other packager. |
| other (`<vendor>`) | Anything else, including a package without the marker in the Renga repository (`tag:techniix.github.io,2026:RengaPorts/`, `3rdparty/ce/repositories/Renga.repo.info:6`). `update-repo.sh` makes that case impossible; if it happens anyway, it is shown as foreign, not trusted. Local files are "other (local file)" unless they carry the marker. |

- **pkgman.** Each plan line gets a suffix, so existing prefix parsers keep working:
  `upgrade package libsdl2-2.32.74-100 to 2.34.0-1 from repository HaikuPorts [Renga -> HaikuPorts]`.
  A crossing also gets ` ! replaces a Renga package`. HaikuPorter parses only download URLs
  (`DependencyResolver.py:241`), so it is unaffected. PR #75's `package_integrity_test` plan parser
  is checked and adjusted in the same PR.
- **Renga Depot.**
  - The source column (`renga_source_label`, `ui/PackageListView.cpp:889-905`, today by depot name,
    "RengaPorts") uses `Origin()` and reads "Renga".
  - `ResultWindow` marks each line with its origin and shows a warning badge on a foreign
    replacement.
  - The package page shows the badge when installing the selected package would replace a Renga one.

## 5. The switch

**Decision: one system-wide setting, on by default, in two places that edit the same file.**
- **File.** `B_SYSTEM_SETTINGS_DIRECTORY/package-boundary`, in driver_settings format, `guard on|off`.
  A missing or unreadable file means on, so the guard fails safe. libpackage and the daemon read it on
  each transaction, so no restart is needed. Any process can write the file. That is acceptable for
  accident protection; it is the same trust as the repository configuration beside it.
- **Where.**
  - Control Panel's "Software and repositories" page, which opens the Repositories preference
    (`headers/private/shared/control_panel_index.h:88-91`, `src/preferences/repositories/`): a
    checkbox, "Protect Renga's packages from replacement by other sources".
  - The same checkbox in Renga Depot's Settings window (`src/apps/haikudepot/ui/SettingsWindow.cpp`).
  - A settings-index entry with the synonyms "protect renga packages haikuports replace boundary".
  - Turning it off asks once: "Updates may then replace Renga's packages with Haiku's or HaikuPorts'
    builds." The default answer is Cancel.
- **What off does.** No hiding, no refusal, and the daemon accepts crossings. It still computes them,
  to label the restore point. Origin labels, the
  ` ! replaces a Renga package` warning, the Depot badge and the labelled restore point all stay, so an
  expert who turns it off still sees what happens.

## 6. Interaction with A-7 and M-3

- **A-7.** System packages carry the marker (section 1), and the Renga repository holds no system
  packages. With the guard on, nothing but a new image changes them: Haiku's hrev builds are hidden
  and refused even if Haiku's repository is added back (`HAIKU_RENGA_HAIKU_REPOSITORY = 1`, or
  `pkgman add-repo`). The image's list of system package names (section 2) keeps them hidden even
  after a deliberate uninstall. When pkgman system updates arrive later (A-7's "with Renga Depot restore
  points"), they come from Renga-marked packages and are Renga-to-Renga, so the guard is unaffected.
  They reuse section 3's restore point.
- **M-3.** The guard does not replace PR #75 (merged at ea91c7b501); the two layers complement each other.
  - PR #75's repository migration (`data/system/boot/RengaRepositoryMigration`) removes Haiku's
    repository once.
  - Its `package_integrity_test` keeps checking the plans.
  - Its "protected" rule (an hrev in the version, or vendor Techniix) is replaced by
    `IsRengaPackage` when PR 2 lands, so that test and the guard agree.
  - The build VM rules stay ("never `pkgman update` in the build VM without the check afterwards";
    `buildvm-ports sync`), and they get a second line of defence.
  - `update-repo.sh` adds the marker check (section 1).

## 7. Test plan

**How the old code is shown failing.** Where practical, each check is shown failing on the old code:
the PR's description gives the run on ce/main with the test only, then the run with the fix (the PR
#75 pattern). Where the old code cannot fail meaningfully (a new option is simply unknown), the table
says so.

**Test fixtures.** The tests extend the helpers in `package_priority_test.cpp`, which today build
only `cetestpkg`, `cetestvnd` and `cetestother`.
- `make_repository` (`:125-211`) gets an identifier parameter. Today the identifier is hard-coded.
- The package builder gets extra `provides`, `replaces`, `conflicts`, flags and packager.

The fixtures:
- `cetestrenga-1-100`: vendor Techniix, provides `renga_package` and `lib:libcetestrenga`; installed
  from its file;
- `cetestrenga-2-1`: vendor "Haiku Project", in a repository with the HaikuPorts identifier prefix;
- `cetestrenga-1-101`: Renga, in a repository with the Renga identifier;
- `cetestfree-2-1`: foreign, unrelated, newer than an installed `cetestfree-1-1`;
- `cetestshadow-1-1`: foreign, another name, provides `lib:libcetestrenga`;
- `cetestneeds-1-1`: foreign, requires `cetestrenga>=2`.

They form a new suite, `pkg_boundary`, in `3rdparty/ce/tests/package_priority/`, which runs without
the network. Updates name their package (`pkgman update -y -R cetestrenga`), so the suite never
touches the image's own packages.

| Check | Method | Old code |
| --- | --- | --- |
| `update.renga_kept` (M-4 check 1) | `pkgman update -y -R cetestrenga`: stays 1-100; output names the hidden 2-1 with both origins | Upgrades to 2-1 (vendor class `LibsolvSolver.cpp:615`): fails |
| `update.others_still_updated` | `pkgman update -y -R cetestrenga cetestfree`: cetestfree goes to 2-1 while cetestrenga stays 1-100 | Fails (cetestrenga is replaced) |
| `full_sync.renga_kept` | The same with `full-sync` (`-R`, test repositories only) | Fails in the same way |
| `install.foreign_file_refused` | `pkgman install -y <cetestrenga-2-1.hpkg>`: exit 1, stderr names both packages and both sources | Replaces: fails |
| `install.unsolvable_names_hidden` | `pkgman install -y cetestneeds`: exit 1; stderr has the solver problem and names the hidden cetestrenga-2-1 | Installs, replacing 1-100: fails |
| `haikuporter.get_dependencies` (M-4 check 3) | Exactly HaikuPorter's call, `pkgman install -y 'cetestrenga>=2'` (`DependencyResolver.py:239`): exit 1, stderr names the hidden candidate, 1-100 still active | Replaces: fails |
| `shadow.home` | `pkgman install -H -y <cetestrenga-2-1.hpkg>` (home location): refused, and nothing is added to `~/config/packages` | Installed in home, shadowing: fails |
| `shadow.provides` | `pkgman install -y <cetestshadow-1-1.hpkg>` (system location, other name, same `lib:`): refused | Installed: fails |
| `shadow.system_package.allowed` | A foreign package providing the same `cmd:` as a `system_package` Renga test package, same location: installs | Allowed before too (guards against rule 4 over-blocking) |
| `shadow.existing_update.allowed` | `pkgman update -y -R` a foreign package that already coexisted with the Renga one and shares a resolvable: updated | Allowed before too (guards against over-blocking) |
| `override.replaces` (M-4 check 2) | `pkgman install -y --allow-non-renga=cetestrenga …`: 2-1 active; one confirmation pair is sent | Unknown option, exit 1. That fails, but only trivially ("where practical") |
| `override.names_only` | `pkgman update -y -R --allow-non-renga=cetestfree cetestrenga cetestfree`: cetestrenga is still kept | Unknown option (trivial) |
| `override.restore_point` | After the override, the newest state directory's note has `reason renga-replacement 1` after activation; `renga-replaced` holds the pair; the directory holds `cetestrenga-1-100-any.hpkg`; `restore_point_label` gives "Before replacing Renga packages, …". As implemented in PR 4: also pkgman's "Restore point:" line, `.note_failure` (fault injection: refused, nothing changed), `.switch_off` (a crossing with `guard off` is labelled), `.home` (only the path is printed), `cleanup.keeps_restore_point` (keep 1), `bootstate_test.label_renga_replacement`, and in `--restore-points` runs `restore_points.renga_replacement_note` and `restore_points.listed_renga_replacement` (the boot menu lists it) | No reason line: fails |
| `daemon.backstop` | A small in-guest client commits a raw `BActivationTransaction` through `BDaemonClient` (deactivate 1-100, activate 2-1). Checked three ways: with no confirmation, and with a pair naming another file, it is refused with the new error and the package set is unchanged; with the exact pair it passes. As implemented in PR 3 (`package_daemon_backstop_test`): also an old client's hand-made message, a reversed pair and a shadow from home (refused), the error's fields, and foreign back to Renga, an unrelated foreign package and `guard off` (accepted). | Accepted: fails |
| `uninstall.allowed`, `renga_to_renga.allowed`, `foreign_to_renga.allowed` | Plans of a plain removal, a 1-100 → 1-101 update, and a HaikuPorts → Renga update are not refused | Pass on both (they guard against over-blocking) |
| `switch.off` | With `guard off`, `update.renga_kept`'s plan takes 2-1 and prints the warning; the file is removed afterwards | No warning: fails |
| `origin.labels` | Plan lines carry `[Renga -> HaikuPorts]` | Fails |
| `marker.coverage` | As implemented in PR 1. Every package in `/boot/system/packages` built from this tree (packager "The Haiku build system", vendor Techniix) provides `renga_package`. Every other vendor-Techniix package (RengaPorts) provides it or counts as Renga's through the transition rule; the latter are listed as "Renga (unmarked)". Anything else fails. `marker.system_list`: the haiku package's list names `haiku` and `haiku_loader`, each name on it is an installed, marked package, and every installed package this tree built (vendor Techniix, packager "The Haiku build system") is on it. | Fails on the image (no marker). On renga-raw it also fails with the new code until the image pins move to rebuilt, marked packages (section 1). |

- **Not harness-covered: the daemon's drop-in path.** This is a file copied into
  `/boot/system/packages`. The daemon would open a modal window (`Root.cpp:455-459`), which would hang
  a headless run. The dialog's code is shared with Depot's and tested there. The daemon's commit on
  that path goes through the same `_CheckPackageBoundary` as `daemon.backstop`.
- **Unit tests.** `package_boundary_unit_test.cpp` (PR 1, suite `pkg_boundary`) runs in the same suite against `RengaBoundary`
  directly, with `BPackageInfo` values built in memory and no solver. One case each:
  - rules 1-4 of section 2, including r's own conflicts and "takes r's place";
  - the home-before-system order for shadows;
  - the two non-shadow cases of rule 4 (a same-location `system_package` r; an existing neighbour);
  - rule 3's pairs (one per foreign package);
  - each allowed case;
  - the transition rule, including vendor Techniix alone, which is not Renga;
  - the system-package-name list;
  - `Origin()` for every row of section 4;
  - settings parsing (missing, `on`, `off`, garbage, which means on);
  - confirmation-pair matching.
- **Depot.** `renga_depot_test.cpp` checks the "Renga" source label and that the dialog appears for a
  scripted foreign install. It also runs `largefont`, which the gate requires for changes under
  `src/apps` and `src/preferences`.
- **Real HaikuPorter.** Once, in the build VM: `haikuporter --get-dependencies` for a recipe that
  needs a higher HaikuPorts version of a Renga package. It must fail and replace nothing. This is
  recorded in the PR as "QEMU Tested (build VM)", not as a harness check.
  Done 2026-12-05 with an equivalent crossing (a version only HaikuPorts' build satisfies); see the
  status at the top.

## 8. Implementation as separate PRs

| PR | Content | Protected paths | Tests |
| --- | --- | --- | --- |
| 1. Identity marker | `RengaBoundary` (`IsRengaPackage`, `Origin`, crossings, settings) in libpackage; `%RENGA_PACKAGE_PROVIDES%` in `build/jam/PackageRules` and every `src/data/package_infos` template; the image's list of system package names; RengaPorts PR: recipes plus the `update-repo.sh` check | `build/jam/` → Architect-Approved | Unit tests; `marker.coverage` |
| 2. Solver check and pkgman | Hiding in `Init` (R from system and home); crossings and shadows in `_AnalyzeResult`; `BPackageBoundaryException` (a `BFatalErrorException`); hidden-candidate reports; the override; pkgman's flag, origin suffixes and messages; PR #75's protected rule changed to `IsRengaPackage` | None of the harness core. Correction (PR 1): the harness discovers test programs from the `3rdparty/ce/tests` Jamfiles (`installed_tests()`). `ce-test.py:264` is the compile-only list, so the suite needs no `ce-test.py` change. | `update.*`, `full_sync.*`, `install.*`, `shadow.*`, `override.replaces`, `override.names_only`, `haikuporter.*`, `origin.labels`, the allowed cases |
| 3. Daemon backstop | `_CheckPackageBoundary`; `BActivationTransaction` confirmation pairs; the new `BTransactionError` value; the dialog on the daemon's user-change path | `headers/os/package/` → Architect-Approved | `daemon.backstop` |
| 4. Restore point | The note before the move; the reason line kept by `_RecordRestorePoint`; `renga-replaced`; the label; cleanup keeps the newest override point; pkgman and Depot show the label | None, but `boot_state.h` is in the boot loader: Opus review and one quick boot run | `override.restore_point`; the `bootstate` suite |
| 5. Renga Depot and the switch | Preflight dialog, badges, the "Renga" label, `ResultWindow` marks; the checkbox in Repositories and in Depot's Settings window; the Control Panel settings index; HVIF not affected (no new program). As implemented: also Depot's restore point line, SoftwareUpdater's kept list, keep-N and "Remove" for labelled restore points (PR #94 review) | None | `switch.off`; `renga_depot_test`; `controlpanel`; `largefont`; `cleanup.keep_n_restore_points`; `bootstate.remove_*` |
| 6. Close | The four-way sweep; the build VM HaikuPorter run; `3rdparty/ce/README.md` (suite), `PORTING.md` (marker for partner ports), `docs/claude/build-and-release.md` (M-3 section); roadmap status line | Roadmap decision entry, if the legacy rule's removal is decided | Sweep |

- `src/kits/package/` and `src/servers/package/` are not in `tools/renga/protected-paths`. They are
  system components every program depends on, though, so PRs 2-4 get an architect review and a review
  subagent, as M-4 asks.
- Every PR runs `renga-changed-suites`, `renga-abi-check` (additions only) and the gates in CLAUDE.md.
- PR 1 must land first. PR 3 depends on PR 2's confirmation list, and PR 4 on PR 3.
- PR 5 can follow PR 2 in parallel with PRs 3-4.
