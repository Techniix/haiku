# Sound for Linux programs: pulse_server (R10 part 1)

Status: **Implemented, experimental, not yet tested (tests in batch 20).** Roadmap `F-27` (R10), relay M-21
(maintainer, 2026-12-15): R10's first part goes into the batch 19 image so that Linux Chromium, mpv and
paplay have sound. Playback only; capture waits for Renga's permission prompt. The server's own test suite
is deferred to batch 20 by the maintainer's decision; its list is at the end.

One QEMU smoke check was made before the image (2026-12-16, not a suite, not hardware): Alpine's `pacat` played an
8 s 480 Hz tone through `pulse_server`, and the tone was in the virtual sound card's output; the volume popup showed
the program as an application of its own; with the switch off a client was refused in 0.02 s.

## What it is

`pulse_server` (`src/servers/pulse`, signature `application/x-vnd.Renga-PulseServer`) is a background
application started at login by `data/launch/user_pulse_server`. It speaks the PulseAudio native protocol
on `$XDG_RUNTIME_DIR/pulse/native` (`/boot/system/var/run/user/<uid>/pulse/native`; the `pulse`
directory 0700, made by descriptor inside the checked runtime directory, as `session_bus` does) and plays
every stream through the Media Kit: one `BSoundPlayer` per stream, connected to the system mixer, which
resamples and mixes. Each Linux program is an application of its own in the system mixer, so it has its
own row, volume, mute and output in Media preferences' application volumes.

The `linux` command sets `PULSE_SERVER=unix:$XDG_RUNTIME_DIR/pulse/native` for every Linux program.
Deskbar's Linux entries (`linux-apps`), the Renguin Manager and Flatpak all start programs through
`linux`, so they get the same environment. In a Flatpak sandbox Flatpak itself maps the socket (its
`--socket=pulseaudio` grant); that path is not tested yet.

## Look first and reuse (M-10, M-6)

- Found in the tree: the servers for Linux programs in `src/servers/dbus` and `src/servers/wayland`
  (runtime directory, launch file with a "not setting" switch, packaging), copied as a pattern; the
  per-application mixer (`AudioMixer::_IdentifyApplication()`, PORTING.md "Per-application audio,
  routing and loopback"); the Renguin switches in the Renguin Manager.
- Reused: PipeWire's `module-protocol-pulse` (MIT), commit `9badfb1aab321279029797b7881e4cb4e87e8493`
  (2026-12-15), adapted in `src/servers/pulse/protocol/`: the tag reader and writer (`message.c`), the
  definitions and error codes (`defs.h`), the command numbers (`commands.h`), the sample format and
  channel position tables, channel map parsing and format info conversion (`format.c`), `struct volume`
  (`volume.h`) and the playback buffer rules (`fix_playback_buffer_attr()` and `stream_pop_missing()`, in
  `playback.c`). The adaptation removes the SPA and PipeWire types: formats and channel positions stay
  in the protocol's own numbering, proplists are a small list of Renga's (`props.c`), and a tiny reader
  replaces `spa_json` for the format properties. Each file states its changes at the top;
  `docs/THIRD-PARTY-IMPORTS.md` lists the import; PipeWire's licence is in `protocol/COPYING.pipewire`.
- Written for Renga, following `pulse-server.c`'s reply layouts: the connection handling, the command
  subset and the Media Kit side (`PulseServer.cpp`, `PulseStream.cpp`). PipeWire's server is built
  around its graph (`pw_manager`, `pw_stream`, its loop), none of which applies here.
- PulseAudio (LGPL) was a design reference only; none of its code is here.

## Protocol subset

Protocol version 35 is announced; libpulse 17 (Alpine 3.24, Debian) negotiates it.

- **AUTH:** any client in the user's 0700 directory is accepted (the cookie is not compared, as with
  PipeWire). Shared memory and memfd are not offered (no `FLAG_SHM*` bits in the reply), so clients send
  audio inline in memblock frames; a frame with shared-memory flags closes the connection.
- **Handled:** `SET_CLIENT_NAME`, `GET_SERVER_INFO`, `GET_SINK_INFO`, `GET_SINK_INFO_LIST` (one sink,
  `renga`, float32le stereo at the system mixer's rate), `LOOKUP_SINK`, `GET_SOURCE_INFO_LIST` (empty),
  `GET_CARD_INFO_LIST` (empty), also the empty module, source-output and sample lists, `GET_CLIENT_INFO`
  and its list, `GET_SINK_INPUT_INFO` and its list, `SUBSCRIBE` (sink-input events for the streams it
  creates and removes and their changes, client events), `CREATE_PLAYBACK_STREAM`,
  `DELETE_PLAYBACK_STREAM`, `CORK_PLAYBACK_STREAM`, `TRIGGER`, `FLUSH`, `PREBUF`, `DRAIN` (answered when
  the stream's queue ran empty), `GET_PLAYBACK_LATENCY`, `UPDATE_PLAYBACK_STREAM_PROPLIST`,
  `UPDATE_CLIENT_PROPLIST`, `SET_PLAYBACK_STREAM_NAME`, `SET_SINK_INPUT_VOLUME`, `SET_SINK_INPUT_MUTE`,
  `SET_PLAYBACK_STREAM_BUFFER_ATTR`.
- **Sent by the server:** `REQUEST` (by the client's tlength and minreq, PipeWire's rules), `STARTED`,
  `UNDERFLOW`, `OVERFLOW` (data beyond the buffer is dropped), `SUBSCRIBE_EVENT`.
- **Refused:** `CREATE_RECORD_STREAM` with `PA_ERR_ACCESS` (no capture before the permission prompt); a
  command before AUTH with `PA_ERR_ACCESS`; `GET_SOURCE_INFO`, `LOOKUP_SOURCE` and unknown indexes with
  `PA_ERR_NOENTITY`. **Everything else** (sample cache, modules, extensions, sink volume, moves, `STAT`)
  gets `PA_ERR_NOTSUPPORTED` at once; nothing stalls a connection.
- **Formats:** s16le, s32le and float32le as the brief asks, and u8, s24le, s24-32le, which cost nothing
  more; 1-8 channels; any rate from 1 Hz to 1536 kHz that the sample spec allows (the mixer resamples).
  The sample spec, or else the first PCM format of a version-21 format list; `fix_format`, `fix_rate`,
  `fix_channels` take the sink's.
- **Timing:** `GET_PLAYBACK_LATENCY` gives the write and read indexes in bytes (the read index moves when
  the sound player's callback takes data) and the sink latency, the sound player's node latency
  (`BSoundPlayer::Latency()`, taken when the stream starts): the time from the callback to the speaker.
  libpulse adds the queued bytes itself, as with PulseAudio, which Chromium's A/V sync relies on.
- **Volume:** `SET_SINK_INPUT_VOLUME` and `_MUTE` set the stream's own volume, applied in the callback.
  It is a second control on top of the mixer's per-application volume (which the user sets and which is
  remembered per program); mapping it onto the mixer's gain was the alternative, left out because a
  program changing its own volume would then overwrite the user's remembered setting.

## Threads

- The application thread (`BApplication`) only starts and stops.
- One event-loop thread: `poll()` over the listening socket, every client and a wake-up pipe. Sockets are
  non-blocking; replies are queued per client and written as the socket takes them. A client reads at
  most 64 KiB per round, so one client cannot starve the others.
- One sound-player thread per stream (the Media Kit's): it drains the stream's ring buffer into float,
  applies the stream volume, moves the read index, and sets flags for the events (`STARTED`,
  `UNDERFLOW`, drain done); it wakes the event loop with a non-blocking one-byte pipe write, at most once
  per minreq of data or event. It takes no lock and allocates nothing.
- The ring buffer is single-producer single-consumer: the protocol thread writes data and then the write
  index (release), the callback reads up to it (acquire). `FLUSH` hands the callback a target read index
  rather than moving the index from the protocol thread.

## Limits

32 clients, 8 streams per client and 32 in all, 256 KiB per command packet, 1 MiB per audio block and per
stream buffer (`MAXLENGTH`, PipeWire has 4 MiB), 128 properties per proplist and 64 KiB per value, 4 MiB
of unsent replies per client. Every length read from the socket is checked before use (frame lengths
before allocation, every tag against the frame's end). A client over a limit, with a malformed frame, or
that does not read its replies is disconnected and its streams are freed; the server goes on.

## The identity hook (one application per Linux program)

The mixer names a stream's application after the team owning the producer's port, which would make all
Linux programs one application ("pulse_server"). The server therefore names each sound player
`pulse:<binary>/<name>` (`<binary>`: libpulse's `application.process.binary`, letters, digits and
`._+-`, at most 24; `<name>`: `application.name`; within `B_MEDIA_NAME_LENGTH`). In
`AudioMixer::_IdentifyApplication()`, and only when the producer's team has the signature
`application/x-vnd.Renga-PulseServer` and runs `/boot/system/servers/pulse_server` (any program can
declare the signature), the mixer takes the stream's signature
`application/x-vnd.Renga-linux-<binary>` and name `<name>` from it (`PulseStreamIdentity.h`). For any
other team the name means nothing, so no program can take another's identity this way. Volume, mute and
output are remembered per signature as for native applications. Media preferences' application volumes
group a program's streams by team and signature (they grouped by team only). The streams' team stays the
server's: a loopback by team records all Linux programs at once, by signature one of them.

## Off switch and failure

- One setting: `linux_audio` in `~/config/settings/Renguin/settings`, on by default. The Renguin
  Manager's Settings tab has it ("Sound for Linux programs (through the Media Kit). Experimental, not yet
  tested (tests in batch 20)"). The launch file does not start the server when the file says
  `linux_audio false`; the server reads the switch again at every connection and closes new connections
  while it is off, so turning it off applies to the next program at once. Turning it on in the Renguin
  Manager starts the server if it is not running.
- The `linux` command sets `PULSE_SERVER` whether or not the switch is on. libpulse therefore never looks
  for other servers and never autospawns a daemon (it autospawns only without a configured server; the
  root's `client.conf.d/50-renga.conf` says `autospawn = no` too, for programs that clear their
  environment). With the server off, missing or crashed, the connection is refused at once and the
  program plays nothing: silence as before, no wait.
- When the Media Kit cannot give a stream a sound player (media_server down), `CREATE_PLAYBACK_STREAM`
  fails with `PA_ERR_IO` at once; the program gets an error and plays nothing, without waiting.
- If the runtime directory or `pulse` directory is refused (a link, someone else's), the server does not
  listen and stays idle rather than quitting (launch_daemon would restart it).

## Checked so far

- On the build host (Linux, libpulse 17.0, the server built with stand-ins for `BSoundPlayer`; not
  QEMU, not hardware): `pa_simple` playback of 1 s of 440 Hz in s16le stereo at 44.1 kHz came out as
  exactly 440 cycles; float32 6 channels at 48 kHz and s32 mono at 22.05 kHz played and drained;
  introspection (server info, sink list, sink-input list while playing, empty card and source lists,
  `STAT` refused as not supported); a missing socket fails in 5 ms; oversized frames, shared-memory
  flags and 200 random packets close only their connections; commands before AUTH get `PA_ERR_ACCESS`,
  record streams `PA_ERR_ACCESS`, unknown commands `PA_ERR_NOTSUPPORTED`.
- QEMU results are in the batch 19 pull request.

## Deferred to batch 20: the server's own suite

The maintainer deferred it (M-21 item 2). It must check at least:

1. paplay (and a libpulse client of the harness's own) through the harness audio device: the phases are
   in `audio.wav`, on the right channels, without gaps.
2. One application per Linux program: two Linux programs playing at once are two rows in the
   per-application volumes, with their names and `application/x-vnd.Renga-linux-<binary>` signatures;
   a native program cannot claim such a signature by naming its player `pulse:...`.
3. Volume and mute: the mixer's per-application volume and mute of a Linux program are applied and
   remembered across a restart of the program; `pa_context_set_sink_input_volume()` and `_mute()` work.
4. The switch off: a Linux program gets silence and exits normally, quickly.
5. Fallback to silence when the server is missing or crashed: no hang, a quick failure.
6. No hang: a client that stops reading, one that sends garbage, one that disconnects mid-stream; the
   server keeps serving the others; limits (clients, streams, frame sizes).
7. Timing: `pa_stream_get_latency()` stays plausible while playing (Chromium's A/V sync); drain returns.
8. Recording refused with `PA_ERR_ACCESS`; formats s16le, s32le, float32le, 1-8 channels, odd rates.
