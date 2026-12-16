# Desktop performance gate

M-15 item 4 (2026-12-15): every desktop PR runs the F-61 responsiveness measurement plus idle CPU and
memory, compared with a baseline; no regression is allowed. This note describes the gate built in
batch 21. What the baseline is (the PR's base, stock Haiku, or both) is open as Q-18 on the relay; the
working answer is the PR's base (ce/main).

## Looked for first (M-10)

Nothing measured idle CPU, memory or UI latency before this. F-61 was "Designed" with no suite; the
Deskbar test prints its menu build time as an INFO line (F-60); `media_latency.*` covers audio only.
Nothing in `3rdparty/ce/PORTING.md`, `docs/design/` or `docs/THIRD-PARTY-IMPORTS.md` fit. Reuse (M-6):
the measurement uses Haiku's own kernel interfaces (`get_cpu_info()` active time,
`get_team_usage_info()`, `get_next_area_info()`); no outside code fitted a Haiku-native in-guest probe.

## Pieces

| Piece | Where | What |
| --- | --- | --- |
| Metric lines | `3rdparty/ce/harness/ce-test.py` | `CE-METRIC <name> <value> [<unit>]`, kept in `results.json` (`metrics`) and listed in `summary.md`; never a check. `selftest.py` case "metrics" |
| Measurement | `3rdparty/ce/tests/desktop_perf/desktop_perf_test.cpp` | After the desktop is up and quiet: 30 s idle (system CPU, CPU of app_server, Deskbar, Tracker, input_server, registrar), memory (system, the same processes), then a window's move round trip and invalidate-to-draw time, 200 samples each, idle and under load (two busy threads per CPU and a disk writer) |
| Comparison | `tools/renga/renga-perf-compare` | Median per metric over several runs on each side; a regression needs the new median above the base by more than both an absolute and a relative margin. Exit 1 on a regression. `tools/renga/selftest` case "perf-compare" |

## How a desktop PR uses it

1. Run `tools/renga/renga-test desktop_perf` three times on the base tree and three times on the PR tree,
   same profile and `--smp`, on a quiet host (no other VM).
2. `tools/renga/renga-perf-compare --base <base runs> --new <PR runs>`; paste its table in the PR.
3. A regression blocks the PR, as F-61 asks. A known, accepted cost (a new feature that needs memory)
   is stated in the PR and decided by the architect, never hidden by widening a margin.

The built-in margins are a first setting. They are to be refined from five runs of an unchanged tree,
which show the spread on each side.

## Limits

- QEMU numbers compare two trees in the same setup. They are never presented as hardware numbers. The
  host's load moves them, so the gate runs with no other VM.
- Haiku has no per-thread wake-up counter. Idle wake-ups are seen only as CPU time.
- The latency probe measures app_server's answer to a program (move and redraw), not input-to-screen
  time. Pointer-to-screen latency needs the harness's pointer injection plus a screen read, and is left
  for F-61's full suite.
- Stock Haiku numbers (Q-18) need an upstream build at Renga's base with only this program added. They
  are not measured yet.

## First numbers (QEMU, default profile, one CPU, 2026-12-16, run 20261216-151004)

Idle CPU 0.94%. Memory in use 187 MiB, of which the desktop's five processes hold 86 MiB. Window move
p50/p95 0.47/0.76 ms idle and 1.68/13.6 ms under load. Draw 0.25/0.49 ms idle and 0.25/8.8 ms under load.
