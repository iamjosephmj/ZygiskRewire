# Runtime trace log + Actions-tab log viewer — Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Give the module a runtime event trace: monitor + daemon append human-readable events to a capped tmpfs ring file, and the WebUI Actions tab shows it.

**Architecture:** A tiny `trace_log()` helper compiled into both build trees (ptracer and zygiskd), called from existing event points; the Actions tab reads `@@TMP_PATH@@/trace.log` via `exec('cat …')` and renders it with `textContent`.

**Tech Stack:** C (both module build trees), vanilla ES modules/CSS in `webroot/`.

**Spec:** `docs/superpowers/specs/2026-12-06-runtime-trace-log-design.md`

## Global Constraints

- Best-effort writes only: any trace failure is swallowed (no output, no state change, no bail). The boot silent contract is untouched.
- The trace file is `@@TMP_PATH@@/trace.log`, capped at 64 KiB with newest-32-KiB retention.
- Line format `MM-DD HH:MM:SS <event>`; package names and module ids only — no identity strings, no paths.
- All per-build tokens (@@TMP_PATH@@ etc.) survive; no new @@ token kinds beyond adding @@TMP_PATH@@ use in the actions page (already a used kind).
- Never run render_module.sh on templates; webroot + module/src only via staged copies.
- Commit messages: plain, no attribution trailers.

---

### Task 1: trace helper in both build trees + event call sites

**Files:**
- Create: `loader/src/ptracer/trace.h`, `loader/src/ptracer/trace.c`, `zygiskd/src/trace.h`, `zygiskd/src/trace.c` (identical logic; the trees do not share sources)
- Modify: `loader/Makefile`, `zygiskd/Makefile` (add trace.c to the build), `loader/src/ptracer/monitor.c` (call sites), `zygiskd/src/zygiskd.c` (call sites)

**Interfaces:**
- Produces: `void trace_log(const char *fmt, ...)` and `void trace_init(const char *path)` in both trees. `trace_init` stores the path (NULL disables tracing); monitor passes `TMP_PATH "/trace.log"`, daemon passes its TMP_PATH equivalent at startup.

- [ ] **Step 1: Implement the helper** — fopen append; if ftell size > 65536, rewrite file keeping the newest 32768 bytes (read tail to temp buffer, rewrite); format timestamp with `localtime_r` + `strftime "%m-%d %H:%M:%S"`; `vsnprintf` the event; every failure path `return` silently.
- [ ] **Step 2: Wire monitor call sites** — monitor started (before state json write), zygote64/32 connect handlers, zygote inject handlers, stopping/exiting transitions (`tracing_state` assignments). Pass `TMP_PATH "/trace.log"` to `trace_init` in the monitor entry point.
- [ ] **Step 3: Wire daemon call sites** — per specialization request (with package name/uid/module list it already computes for the denylist path), companion connect, daemon error paths. `trace_init` at daemon startup with its TMP_PATH.
- [ ] **Step 4: Build both trees** — `rm -rf build && make identity && make release` exit 0.
- [ ] **Step 5: Commit** — `feat: runtime trace log written by monitor and daemon`.

### Task 2: Actions-tab trace panel

**Files:**
- Modify: `webroot/js/pages/actions/index.js`, `webroot/js/pages/actions/index.html`, `webroot/js/pages/actions/index.css`, `webroot/lang/en_US.json` (+ mirror the new keys in the other 14 lang files with untranslated English text, matching how this codebase handles missing translations — check an existing non-en file for the pattern first and follow it)

**Interfaces:**
- Consumes: `exec('cat @@TMP_PATH@@/trace.log')` (same pattern as the state file read).
- Produces: a trace panel with neutral ids (`trace_section`, `trace_output`, `trace_refresh`), rendered via `textContent`, refresh button + refresh on `onceViewAfterUpdate`, neutral empty state string.

- [ ] **Step 1: HTML** — section under the monitor status card: title `{{traceTitle}}`, scrollable capped-height output box, refresh button labeled `{{traceRefresh}}`.
- [ ] **Step 2: JS** — read file; errno != 0 or empty → "No events yet." neutral line; render with `textContent`; refresh button re-runs; panel refresh in `onceViewAfterUpdate`.
- [ ] **Step 3: CSS** — monospace, capped height (~40vh) with overflow-y auto, card styling consistent with the 18-token palette; refresh button matches existing buttons.
- [ ] **Step 4: Lang keys** — `traceTitle`, `traceRefresh`, `traceEmpty` in all 15 files.
- [ ] **Step 5: Verify + commit** — `node --check`; `make release`; rendered webroot greps (no external URLs, no new @@ kinds, tokens intact); zip assertions; gate PASS. Commit: `feat: actions tab trace log viewer`.

### Task 3: device verification

- [ ] Flash clean-tip build to the Pixel 6 Pro (uninstall sweep is automatic), reboot, verify: `/dev/<id>/trace.log` exists and accumulates zygote/app events as apps launch; Actions tab renders lines and refresh works; absent-file negative (rm trace.log, open panel) shows the empty state and the module keeps tracing.
