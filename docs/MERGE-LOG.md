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
