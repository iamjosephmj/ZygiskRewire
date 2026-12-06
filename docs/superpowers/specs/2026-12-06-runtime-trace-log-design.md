# Design: runtime trace log + Actions-tab log viewer

Date: 2026-12-06
Status: approved by Joseph (chat)

## Problem

The module's WebUI Actions tab shows only the monitor state ("Tracing"),
read from a state JSON written once at boot. Runtime events — zygote
connections, per-app injections, module loads, errors — are emitted
nowhere (release builds log to logcat on error paths only, which rotate
away). There is no way to see what the module is doing at runtime.

## Design

A capped, human-readable event log in the runtime tmpfs dir, written by
the monitor and the daemon, viewed from the Actions tab.

### Trace file

- Path: `@@TMP_PATH@@/trace.log` (tmpfs, wiped at reboot, root-owned,
  mode 0644 — same visibility class as the existing state file).
- Ring behavior: append-only while size < 64 KiB; on exceeding the cap,
  rewrite keeping the newest 32 KiB. Implementation must be
  crash-simple: no mmap, plain fopen/fprintf/fclose.
- Line format: `MM-DD HH:MM:SS <event>\n` (localtime via strftime).
- Every write is best-effort: any failure is ignored (no output, no
  state change, never breaks injection — the boot-time silent contract
  is unaffected; this feature adds no failure paths that escape).

### Events

- Monitor (ptracer): monitor started; zygote64/32 connected; zygote64/32
  injected; monitor stopping/exiting.
- Daemon (zygiskd): per specialization request: `specialization: <package>
  (uid N): modules [<ids>]` (fires before any injection decision, including
  the zygote's own first request); companion connections; errors.
- No secrets beyond what the daemon already knows; package names only
  (no paths, no identity strings).

### Implementation shape

- A tiny trace helper in each build tree (loader/src/ptracer/trace.{c,h}
  and zygiskd/src/trace.{c,h}, identical logic, separate compilation —
  the two trees do not share sources): `trace_log(fmt, ...)` +
  `trace_init(path)` (no-op if path unset — trace disabled).
- Call sites: existing event points only (zygote connect/inject handlers,
  per-app request handler, monitor lifecycle). No new threading: writes
  happen on the process already handling the event, fclose per call.
- Identity: the path uses the existing TMP_PATH token; no new identity
  surface.

### WebUI

- Actions tab gains a "Trace log" section under the monitor status: a
  monospace, scrollable, capped-height `<pre>`-style panel rendered via
  `textContent` (never innerHTML — untrusted-ish content discipline),
  with a Refresh button and auto-refresh on page view (onceViewAfterUpdate).
  Read via the existing `exec('cat @@TMP_PATH@@/trace.log')` pattern.
  Empty log renders a neutral "No events yet." line. Neutral DOM ids.

## Non-goals

- No live streaming/websocket; refresh-on-view + button.
- No settings for verbosity; fixed event set.
- No log export/persistence beyond the tmpfs file.

## Testing

1. Build + identity gate PASS.
2. Device: trace.log appears in the runtime dir after boot; zygote/app
   events accumulate as apps launch; Actions tab renders the lines;
   corrupt/absent file renders the empty state without errors.
3. Negative: trace.log absent → all writes no-op silently, module
   behavior unchanged.
