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

Group 2 (2026-12-19): sweep merge-group2c on tree 0f7c649bb5 (key 67046f60fee78781): default 20261219-184235 1923/0, `--smp 2` 185811 1923/0, UEFI 191322 1918/0, renga-raw 193048 2647/0; selftest passed; no retries. ce/main's tree after the last merge equals the swept tree. Fixes during the group: #157 afc83c8364 (busybox-static pin r32 -> r35, Alpine replaced it), #152 24da16d9bb (bench limits on one CPU only), #162 4541749ffa (Displays test with one screen size). Stacked PRs (#198, #200, #201, #203 to #208) were retargeted to ce/main (REST API; `gh pr edit` fails on classic Projects) just before each merge; no branches deleted.

| 2 | #152 | batch/20-renguin-perf | 34fdcb69a9 | merge-group2c | src/add-ons/kernel/personalities |
| 2 | #157 | batch/20-fresh-build-fixes | f1efb2f3ff | merge-group2c | none |
| 2 | #159 | batch/21-kasen-name | 6eea841d75 | merge-group2c | src/servers/app |
| 2 | #161 | batch/21-control-panel-audit | af764bd549 | merge-group2c | none |
| 2 | #162 | batch/21-displays-revert | 3455e157e7 | merge-group2c | none |
| 2 | #164 | batch/21-cp-sidebar | 7e94eb124b | merge-group2c | none |
| 2 | #168 | docs/quasar-m27 | ea1b041517 | merge-group2c | none |
| 2 | #189 | infra/harness-network-option | f7d646dceb | merge-group2c | 3rdparty/ce/harness/ce-test.py, 3rdparty/ce/harness/selftest.py |
| 2 | #197 | docs/m33-vitruvian | f6669abb37 | merge-group2c | none |
| 2 | #198 | fix/chromium-pins | 0eb8a569b4 | merge-group2c | none |
| 2 | #199 | batch/21-renku-bfs-log | 66f45759cd | merge-group2c | none |
| 2 | #200 | batch/21-renku-bfs-grow | 00002e10b2 | merge-group2c | none |
| 2 | #201 | batch/21-renku-spawn | 1a89cacbfb | merge-group2c | none |
| 2 | #203 | harness/chromium-image-size | 05b85477f3 | merge-group2c | 3rdparty/ce/harness/ce-test.py |
| 2 | #204 | batch/21-renku-fork | 3dc93256d2 | merge-group2c | src/system/kernel |
| 2 | #205 | batch/21-renku-malloc | 21fd5cd89f | merge-group2c | none |
| 2 | #206 | batch/21-renku-udp | 5c2c73611b | merge-group2c | none |
| 2 | #207 | batch/21-renku-tty | 3243a61062 | merge-group2c | src/add-ons/kernel/drivers |
| 2 | #208 | batch/21-kernel-upstream | 1869a4703a | merge-group2c | src/system/kernel |
| 2 | #209 | batch/21-audio-guest-checks | 1c2c40d54e | merge-group2c | 3rdparty/ce/harness/ce-gates.sh, 3rdparty/ce/harness/ce-test.py |
| 2 | #213 | docs/kasen-renku-compositor | 9b6f732d93 | merge-group2c | none |
| 2 | #221 | harness/program-exit-status | bbd44ecedd | merge-group2c | 3rdparty/ce/harness/ce-test.py, 3rdparty/ce/harness/selftest.py |
| 2 | #223 | harness/multi-test-deskbar | a569673e43 | merge-group2c | none |
