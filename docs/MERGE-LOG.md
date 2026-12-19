# Merge log (relay A-28)

The architect merges PRs into `ce/main` itself, in stack order, one at a time, using GitHub's merge commit (no
squash, no rebase of pushed branches, never force). Each group's merge is first built locally as the same
merge commits and given the four-way sweep (default, `--smp 2`, `--firmware uefi`, `--profile renga-raw`). The
PRs are then merged on GitHub, and `ce/main`'s tree is checked against the swept tree. A failing sweep is
fixed forward, or the merge is undone with `git revert`. `ce/main` is never rewritten.

Branches that conflict with what merged before them get `ce/main` merged into them. The conflicts are resolved
and their own suites re-run before they are merged.

| Group | PR | Branch | Merge commit on ce/main | Sweep (tree) | Protected paths |
| --- | --- | --- | --- | --- | --- |
| 1 | #150 | batch/19-upstream-merge | 1e3dbbef1f | merge-group1c, tree eaef8f9b63 (key ce46fe9347b71e88): default 20261219-112856 1890/0, `--smp 2` 114447 1890/0, UEFI 115803 1887/0, renga-raw 104122 2598/0; selftest passed | build/jam, headers/os, headers/posix, src/system (upstream merge) |
| 1 | #151 | batch/19-renguin-coverage | 88be1aab5a | same sweep | Renguin kernel module |
| 1 | #156 | batch/19-linux-audio | 60cd2f0af1 | same sweep | build/jam |
| 1 | #158 | batch/19-net-interface-race | 47bd17e77e | same sweep | none |

Group 1 notes (2026-12-19):
- **ce/main's tree after #158 equals the swept tree** (eaef8f9b63).
- **Fixes made during this group:**
  - #158 got 114e9e5708 (whole-interface removal no longer starves while busy). The renga-raw leg failed `net_interface_race.cycles` before it (20261219-051452).
  - #156 got 443e2b1329 (the `pulse_identity.gone` check).
- **Open, recorded on #156:** two full renga-raw runs failed media checks late in the run (070002, 074311). Runs without the test, and one with it, passed. The cause is unknown and is recorded as intermittent.
| 1b | #231 | fix/net-socket-acquire | 395bbedddd | fix-net-socket, tree 149e2d22e5 (key bd6c13f440c28bc9): default 20261219-144922 1892/0, `--smp 2` 150252 1892/0, UEFI 151628 1889/0, renga-raw 161637 2600/0 (first run 153239 failed known-flaky media_audio.route_click_free, retry passed); selftest passed; ce/main tree = swept tree | none |
