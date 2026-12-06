# Design: count only genuine zygote restarts for the inject-stop policy

Date: 2026-12-06
Status: approved by Joseph (chat)

## Problem

`should_stop_inject##abi()` in `loader/src/ptracer/monitor.c` increments
`count_zygote##abi` on EVERY `/system/bin/app_process{64,32}` exec within a
30-second window. The webview zygote (and any app_process-based service)
runs from the same binary, so boots where ≥5 app_process execs occur within
the first 30 seconds falsely trip `MAX_RETRY_COUNT` (5): the monitor stops
injecting and the boot completes with the module inert. Observed once on
the Pixel 6 Pro (first boot after flash); other boots with the execs spread
out work fine. Pre-existing upstream design flaw — invisible until the
runtime trace log gave boot-time visibility.

## Design

Split the overloaded counter into two signals in `monitor.c`:

1. `zygote_seen##abi` (bool): set on the first app_process<abi> exec for
   this boot. Replaces the `count_zygote##abi > 1` test at the companion
   `--restart` decision (~line 866) — the intent there is "not the first
   zygote this boot", which a restart counter conflated with its 30 s
   reset. Side effect (documented, intentional): a zygote restart after a
   >30 s quiet period now correctly passes `--restart` (companions are
   restarted), where the old reset made it behave like a first start.

2. `zygote_restart_count##abi` (int) + `last_zygote_pid##abi` (pid_t):
   on each app_process<abi> exec, BEFORE injection: if
   `last_zygote_pid##abi` is set and `kill(last_zygote_pid##abi, 0) != 0`
   (the previously tracked zygote process is gone) → genuine restart →
   increment `zygote_restart_count##abi`; otherwise (first exec, or the
   previously tracked zygote is still alive — a secondary app_process
   start such as the webview zygote) → do not increment. Then set
   `last_zygote_pid##abi` to the exec'd pid.
   The stop policy keeps its shape: stop injecting when
   `zygote_restart_count##abi >= MAX_RETRY_COUNT` (5) within the existing
   30-second window semantics (window now measured from the last genuine
   restart). Fail direction is fail-open: a missed count keeps injecting
   (module active), never inert.

`should_stop_inject##abi()` becomes the genuine-restart check; it no
longer counts app_process execs. `count_zygote##abi` is removed.

## Non-goals

- No change to injection behavior per exec (every app_process exec is
  still injected — webview zygote service is intentional).
- No change to MAX_RETRY_COUNT value or the stop/trace behavior on trip.

## Testing

1. Build + identity gate PASS.
2. Device: two consecutive reboots — each boot must show exactly the
   zygote pair injected, stable loader mapping, and NO "monitor stopping"
   line in trace.log; app launches keep specializing.
3. The false-trip class: if ≥5 app_process execs occur in 30 s on a boot,
   the monitor must NOT stop (webview/secondary execs must not count).
