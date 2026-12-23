# Renga Bridge: native abilities for AI assistants

Status: first part QEMU Tested (2026-12-23). Not run on real hardware, and on no image but the harness's.

## Purpose

Claude Code has no native build for Renga and its source is not published, so it would run under Renguin.
There it sees a Linux environment, not Renga. `renga_bridge` is a small native program that offers Renga's
own abilities through the Model Context Protocol (MCP), an open protocol that Claude Code and other
assistants already speak. Nothing in the assistant is changed.

The main use is a development session on real hardware: build, install, test on the GPU, read the logs, and
continue after a reset knowing which step caused it.

## What the first part does

| Tool | Ability | What it does |
| --- | --- | --- |
| `bridge_status` | none | The switches, and the steps a restart interrupted |
| `system_info`, `read_log`, `crash_reports` | logs | Version, uptime, syslog, kernel and program crash reports |
| `run_command` | commands | A native shell command, with a timeout and an optional `risky_step` name |
| `screenshot` | screenshots | The desktop or the active window, through the Screenshot program |
| `journal_begin`, `journal_finish` | none | The same crash record for steps not run through `run_command` |

**Crash record.** A risky step is written and synced to disk before it runs. Each boot has an ID in a shared
memory object, whose file system launch_daemon mounts empty at each boot; the clock is not used, since it
can be set while running. A step begun in an earlier boot and never finished was interrupted. After two
interruptions in a row the same step is refused unless `force` is set.

**Transports.** HTTP on 127.0.0.1, for a client under Renguin, and standard input and output for a client
that can start native programs. Tool calls over HTTP answer with an event stream that opens at once, because
clients expect a first response within a minute and a command may take longer.

## Security

- Off by default, and each ability has its own switch, read again for every call.
- `commands` means the user's full rights, disks included. The bridge cannot fence that in, and does not
  claim to. A blocklist of commands would only look like protection.
- Loopback only, with a 256-bit token. Requests with an `Origin` or a foreign `Host` are refused, so a web
  page cannot reach it through the browser.
- Every call, refused ones included, is in the audit log (`renga_bridge log`).
- Local programs running as the same user can read the token. On a single-user system that is every program.

## Reuse (M-6)

- JSON: cJSON 1.7.19 (MIT), imported unchanged; also in HaikuPorts.
- HTTP: written here, about 200 lines for one path and one method. cpp-httplib (MIT) was considered: there is
  no HaikuPorts recipe, so its state on Haiku is unknown, and it is far larger than what is needed.
- Kernel crash reports come from `crash_collector` (F-51), screenshots from Screenshot.

## Tests

`src/bin/renga_bridge/tests/bridge_test.py <binary>` runs on the build host and on Renga (Python 3). To build
on the host, from `src/bin/renga_bridge`:

    gcc -c cjson/cJSON.c -o /tmp/cJSON.o
    g++ -std=c++17 -Wall -Wextra *.cpp /tmp/cJSON.o -lpthread -o /tmp/renga_bridge

On Renga: `ce-test.py --only renga_bridge_test` (suite `renga_bridge`). It simulates the reset by removing the
shared memory object. A real one was tried by hand on 2026-12-23: QEMU's `system_reset` during a risky step;
after the boot `bridge_status` named that step and not the one finished before it.

## Open

1. Add the suite to `tools/renga/suite-map` (protected), run it on renga-raw, where Screenshot exists, and on
   real hardware; add the program to the image (`build/jam`, protected).
2. A full session of Claude Code under Renguin: sign-in, the interactive interface, its own tools, long runs.
   Shown so far (QEMU, by hand, 2026-12-23): Anthropic's musl build of Claude Code 2.1.357 starts under
   Renguin on the Alpine root, runs `--version` and `mcp list`, and connects to the bridge both ways: over
   HTTP on 127.0.0.1, and by starting the native program itself (`renga_bridge stdio`). The second needs no
   server and no token, so it is the better default.
3. GUI (standing rule): a settings page with the switches, a visible sign while a client is active, an icon.
   Until it exists the program is a developer tool and stays out of release images.
4. Start with the session, and reopen the assistant after a reset.
5. Desktop control (window list, input, scripting) as a further ability with its own switch.
6. Network use from a second computer. It needs encryption and pairing; an SSH tunnel to the loopback port
   does the job without any change.
