# Design: WebUI v2, MCP server, and instrumentation gadget

Date: 2026-12-06
Status: direction approved in design review (chat + interactive mockups); not yet planned
Scope note: the probe-menu gadget is the agreed boundary. A general-purpose
process shell is explicitly out of scope and will not be built — see
"Out of scope" at the end.

## Problem

The module is stable, signed, and observable via the trace log, but the
WebUI exposes only a fraction of what the daemon already knows, and the only
way to inspect the module is adb plus manual parsing. Three gaps:

- The WebUI is a status readout, not a tool: no per-app view, no denylist
  editing, no monitor control, no diagnostics export.
- Module developers cannot tell whether their module loaded in a given app,
  or why it failed — "works on ReZygisk, silently fails here" is invisible.
- The RASP vendor evaluation is manual: every check is six adb commands.

One data model answers all three: a typed event stream with per-app and
per-module outcomes, read by a human (WebUI) and by an agent (MCP).

## Mockups

Interactive mockups with simulated live data are in this directory:

- `mock-v3-app-centric.html` — the chosen WebUI direction (app-list Home,
  per-app detail, Stream, Modules, More).
- `mock-mcp-option-b.html` — the chosen MCP screen (dialog-led gated
  requests, status strip, tool toggles, gadget allowlist) plus the
  workstation console.
- `mock-v1-gate.html`, `mock-v2-tabs.html` — earlier directions, kept for
  reference. The gate-fan diagram was rejected as unscalable.

Serve them with any static server (`python3 -m http.server`).

## Part 1 — data model (native)

The native change is small; everything else exposes it.

- **Per-specialization event** (already exists in the trace log) becomes a
  structured record the daemon keeps in memory: package, uid, bitness,
  modules offered, outcome (injected / denied / failed), timestamp.
- **Per-module load result**: the loader reports each module's load outcome
  back to the daemon — loaded, or failed with the dlopen errno and the
  searched paths. New; this is the real native work.
- **Zygote restart record**: pid, lifetime, last N specializations before
  death. Turns the crash-loop class into self-diagnosing data.
- **App registry**: first-seen time, last-seen, specialization count,
  running state — derived from the event stream.

Exposed to the WebUI and MCP as one JSON document written to the runtime
dir alongside the existing state file, plus the trace log.

## Part 2 — WebUI (vanilla, four tabs)

Direction: app-centric. The gate is a filter, not a diagram.

**Home** — health ring (one number, reason on tap), a filter bar that *is*
the gate (`148 through · 3 denied · 9 idle`, tap to filter), the app list
sorted by recency (name · last-seen · status word, capped at 14 rows with an
explicit "show N more" footer), and a **Watch** card: pin an app and its
specializations land live on a mini-ribbon.

**Per-app detail** (tap a row) — activity ticks since boot, first-seen,
modules injected into *this* app, its own trace, deny toggle, and maps on
demand rendered as a detector reads them (module libs teal, presented as
plain `/system/lib64/` paths, "0 from /data/adb" in the header).

**Stream** — the specialization ribbon over a 30 s window, the trace
terminal with type filters, pause (freezes ribbon + log), clear,
copy-diagnostics. Monitor stop/restart as gated actions with confirmation.

**Modules** — the compatibility matrix (module × bitness, `ld`/`dl`/`—`),
tap a red cell for the loader's actual error inline; "Test my setup" runs
the self-check (zygotes, overlay, susfs, per-module load).

**More** — denylist chips + presets (banking, integrity, anti-cheat), live
stealth posture (solist, mapped paths, `/proc/mounts`, TracerPid marked
inherent), environment report with Zygisk-implementation conflict warning,
trace verbosity and persistence toggles.

Motion only on data change. Cool slate + teal accent, status colors only
where they mean something. No gauges, no scores.

## Part 3 — MCP server

A small local process on the workstation bridging to the device over
`adb forward` to the module's socket. It exposes the Part-1 data model as
typed tools. **The agent proposes; the panel disposes.**

Read tools (free):

| Tool | Returns |
|:--|:--|
| `get_status` | root impl, per-bitness injection, monitor state, overlay phase |
| `get_trace` | specialization events, typed; filters by app, outcome, window |
| `list_apps` | the gate list with running/idle and last-seen |
| `list_modules` | the compatibility matrix with failure reasons |
| `get_app_maps` | a process's maps by path, with RELRO/text-reloc status |
| `run_self_test` | the self-check as pass/warn/fail items |

Gated tools (confirm on-device, logged to the audit feed):

| Tool | Effect |
|:--|:--|
| `ctl` | monitor start / stop / restart |
| `denylist` | add / remove / list |
| `apply_preset` | a named denylist bundle |

Rules: **no raw `exec` tool** — a single one makes every gate decorative.
Every gated call pauses the agent, raises the confirmation dialog in the
WebUI, and proceeds only on an on-device tap. Every call, read or write,
appears in the live feed on both surfaces.

**MCP screen in the WebUI**: a dialog-led pending-request card (asking
session, exact call, plain-English description, "This will" effects list,
Deny as quiet outline / Allow as the one filled button), a status strip
(up · calls · pending), the live feed, per-tool toggles with R/W badges,
and the gadget allowlist editor. A workstation console shows the same feed
and the session, but confirmation never happens there.

## Part 4 — instrumentation gadget (probe menu)

A separate Zygisk module (`module-probe/`, from the `module-hello`
template) using the existing, reviewed injection path. MCP injects nothing;
it only talks to a gadget already running in an allowlisted app.

- **Allowlist is the authorization boundary.** Root-maintained, empty by
  default. For every app not on it, the gadget loads and does nothing.
- **Socket is local** to the device, reachable only via `adb forward`.
- **Probes are a fixed, compiled menu**, not a command channel:
  - `inspect_surface()` — the detector's-eye view: maps, solist, overlay
    mounts, TracerPid, the checks a RASP vendor runs. Read-only.
  - `hook(name, mode)` — hook a *pre-declared* function (the root- and
    hook-detection primitives RASP SDKs use) with a pre-declared behavior:
    log calls, or return a fixed value. Not arbitrary code.
  - `report()` — structured findings, for the MCP to collect.
- The agent's loop: `run_probe(target, probe)` → the gadget runs that one
  probe in that one app → results return as data. New probes are added by
  editing the gadget and rebuilding, through the normal review loop.

This is Frida-shaped, which is how legitimate RASP research already works,
and it is the version of process debugging that can ship in a product.

## Non-goals

- Magisk-Zygisk coexistence (not a WebUI concern).
- Live streaming to the WebUI (poll on view is sufficient).
- Host-specific `ksu` bridge features beyond `exec`/`spawn`/`fullscreen`
  (the host ecosystem is fragmented; stick to the common denominator).

## Out of scope — and why

A general-purpose process shell — arbitrary code execution inside every app,
queryable by any agent — is **not** in this plan and will not be added. A
stealth loader combined with a command channel in every process is
remote-access tooling regardless of the customer or intent: it behaves
identically on a banking app, an authenticator, or a device that isn't
yours, and the stealth features are precisely what make the combination
unacceptable rather than merely dangerous. The probe menu answers the
questions a RASP evaluation actually asks; cases that truly need arbitrary
code execution belong to Frida, run by a human on a device they own.

## Testing

1. Build + identity gate PASS with every native change.
2. Device: the Part-1 JSON document appears and updates; the WebUI renders
   each tab from real data; gated MCP actions raise the dialog and log the
   decision; the gadget is inert for every non-allowlisted app.
3. Negative: MCP with the server toggle off refuses all calls; a denied
   gated call returns `E_PERM` to the agent and never executes.
