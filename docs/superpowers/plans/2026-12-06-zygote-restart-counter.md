# Zygote restart counter fix — Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Stop the inject-stop policy from counting non-zygote `app_process` execs (webview zygote, services) as zygote restarts; count only genuine restarts of the tracked zygote process.

**Architecture:** Split the overloaded `count_zygote##abi` counter in `loader/src/ptracer/monitor.c` into a `zygote_seen##abi` bool (companion `--restart` gating) and a `zygote_restart_count##abi`/`last_zygote_pid##abi` pair (genuine-restart counting via pid-liveness of the previously tracked zygote).

**Tech Stack:** C, single file (`loader/src/ptracer/monitor.c`) plus its macros.

**Spec:** `docs/superpowers/specs/2026-12-06-zygote-restart-counter-design.md`

## Global Constraints

- Best-effort silent contract untouched; no new output on any path except the existing stop/trace lines.
- Fail-open direction: a missed restart count keeps injecting (never inert).
- MAX_RETRY_COUNT (5) and the stop behavior on trip stay unchanged.
- `trace_log` call sites keep their current events; the stop line is unchanged.
- Commit messages: plain, no attribution trailers.

---

### Task 1: counter split in monitor.c

**Files:**
- Modify: `loader/src/ptracer/monitor.c` (the `should_stop_inject ## abi` macro ~448-470, the `PRE_INJECT`/`PRE_INJECT_TANGO` macros ~575-640, the companion `--restart` decision ~866, and the exec handler's trace/inject flow ~840-860)

**Interfaces:**
- Produces: `zygote_seen64/32` (bool), `zygote_restart_count64/32` (int), `last_zygote_pid64/32` (pid_t, 0 = unset) replacing `count_zygote64/32`. `should_stop_inject##abi()` becomes a pure check of `zygote_restart_count##abi >= MAX_RETRY_COUNT`.

- [ ] **Step 1: Rewrite the counter macro** — replace the `should_stop_inject ## abi` macro body: it becomes a plain `return zygote_restart_count ## abi >= MAX_RETRY_COUNT;` check (no increment, no clock). Add the new variables alongside.
- [ ] **Step 2: Move the restart counting into `PRE_INJECT`** — at the top of the per-ABI inject branch (after the program match), before the stop check: if `last_zygote_pid ## abi` is set and `kill(last_zygote_pid ## abi, 0) != 0`, increment `zygote_restart_count ## abi`; set `last_zygote_pid ## abi = pid`. First exec (pid unset) sets the pid without counting.
- [ ] **Step 3: Fix the companion `--restart` gating** — the `count_zygote ## abi > 1` test (~866) becomes `zygote_seen ## abi` evaluated BEFORE this exec's updates (i.e. `zygote_seen` set by previous execs). Set `zygote_seen ## abi = true` in the inject branch.
- [ ] **Step 4: Sweep for leftovers** — no remaining references to `count_zygote` anywhere; `grep -n "count_zygote" loader/src/ptracer/monitor.c` → empty.
- [ ] **Step 5: Build** — `rm -rf build && make identity && make release` exit 0, 0 warnings.
- [ ] **Step 6: Commit** — `fix: inject-stop counts only genuine zygote restarts`.

### Task 2: verification

- [ ] **Step 1:** Full identity gate: `ANDROID_HOME=$HOME/Android/Sdk scripts/check_identity.sh` → PASS.
- [ ] **Step 2:** Host reasoning check documented in the report: walk the macros against three scenarios (first zygote exec; secondary app_process exec while first zygote alive — webview zygote case; genuine restart after tracked zygote death) and show the new counter/restart-flag values for each.
- [ ] **Step 3:** Commit any stragglers (report is untracked; keep tree clean).
