# Design: Drop the carrier APK — single self-contained module zip

Date: 2026-12-06
Status: approved by Joseph (chat), supersedes Phase 4/5 payload-carrier architecture
Motivation: stealth-first — no app-shaped artifact on the device. The installed
manager APK is itself a detection surface (RASP vendor SDKs enumerate packages;
the app is visible in launcher and settings). Secondary motivation: one build
artifact, no APK↔zip pairing ritual.

## Problem

Since Phase 4 the distributed module zip carries no binaries. The runtime
payload (daemon, ptracer, both bitness loaders) lives only in
`app/src/main/assets/payload/`, packaged into the manager APK. At boot
`post-fs-data.sh` locates the installed APK under `/data/app`, unzips
`assets/payload/*` into the tmpfs runtime dir, and exits silently when the APK
is absent or its `identity.props` does not match the module id. Consequences:

- A flashed zip alone never injects — verified on the Pixel 9 Pro (2026-12-06:
  no APK installed, no injection, no visible error).
- Two artifacts must be built and installed from the same commit in the right
  order; a mismatch fails silently.

## Design

The payload moves into the module zip. The module dir carries the payload;
the boot stub stages from the module dir instead of from an APK.

### Payload layout (inside the zip, new)

Identical layout to today's APK assets — only the container changes:

```
payload/<ID_DAEMON_BIN>32
payload/<ID_DAEMON_BIN>64
payload/<ID_PTRACER_BIN>32
payload/<ID_PTRACER_BIN>64
payload/lib64/<ID_LIB_NAME>
payload/lib/<ID_LIB_NAME>
payload/identity.props        # id=<ID_MOD_ID> + one <name>.sha256=<hex> per file
```

### Install time — `module/src/customize.sh`

- Extract `payload/*` from `$ZIPFILE` into `$MODPATH/payload/`.
- Verify `identity.props` at install: id key present, every recorded sha256
  matches. Corruption aborts the install loudly (install-time is the one place
  a loud error is acceptable; boot-time stays silent).
- Delete the obsolete invariant block ("module dir must hold no runtime
  binaries", `rm -rf bin lib lib64 system`): the module dir now carries
  `payload/` by design. Stale syscfg-* module dirs are still removed wholesale
  by the existing loop.

### Boot time — `module/src/post-fs-data.sh`

- Replace APK discovery + `unzip assets/payload/*` with:
  `PAYLOAD="$MODDIR/payload"`; bail (silent `exit 0`, boot continues) when the
  dir or `identity.props` is missing.
- Keep the existing verification loop unchanged: mandatory `id` key must equal
  the module id from `module.prop`, every `*.sha256` must verify, vacuous
  props (no id seen) are fatal to injection.
- The staging steps (loaders → `ovl/`, bins → `bin/`, third-party module-lib
  staging, overlay upper prep, ptracer monitor launch) are unchanged — the
  only difference is where the files come from.

### Build — top-level `Makefile`

- `release` staging: after the existing binary copy step, generate
  `$(MODULE_OUT)/payload/` with the flat layout above + `identity.props`
  (reworked `scripts/export_payload.sh` → `scripts/stage_payload.sh`, writing
  into the staging dir instead of app assets; same validation: abort on
  missing build outputs, same-bitness ABI conflict, sha256 self-check).
- The zip packaging keeps its existing excludes (`'*.DS_Store' 'bin/*'
  'lib/*' 'machikado.*'`) — the per-ABI staging trees `bin/<abi>/`,
  `lib/<abi>/` remain build-internal. `payload/` needs no exclude change: it
  is not matched by any pattern, so the zip includes it automatically. The
  only packaging edit is updating the stale Phase 4 comment above the recipe.
- Delete: `app-payload` target, `$(PAYLOAD_PROPS)` machinery, the gradle
  invocation + pairing warning inside `release`, and the "Paired carrier APK"
  messaging. The release chain now ends at the zip alone.

### Identity gate — `scripts/check_identity.sh`

- Drop the manager-package keep-list rule (`tech.thessemaj.zygiskrewire` →
  `the-manager-app`) and its comment. The literal must no longer appear
  anywhere in the repo; with the app gone the keep-list entry is dead weight
  that would silently mask a real `zygiskrewire` leak.
- The gate's check set grows automatically: it hashes the whole staging dir,
  which now includes `payload/`.

### Removals

- `app/` Gradle module (Phase 5 UI: `CarrierActivity`, `HudModel`, `HudPager`,
  `ModulesPageView`, `PipelinePageView`, `StatusPageView`, `SuShell`; payload
  assets; launcher resources).
- Gradle scaffolding that existed only for the app: `settings.gradle.kts`
  (`include(":app")` is its only project include), `build.gradle.kts`,
  `gradle/`, `gradlew`, `gradlew.bat`, `gradle.properties`, and
  `keystore.properties.example`.
- `scripts/export_payload.sh` (replaced by `scripts/stage_payload.sh`).
- Stale bare `app/` scaffold at the workspace root (outside this repo;
  template manifest, no sources, duplicate package id — approved for deletion
  in design discussion).

### Surviving functionality

- Start/stop: the payload binaries keep their `ctl` argv mode, reachable by
  hand via root shell. No UI is shipped. The webroot KSU WebUI has no
  ctl/status wiring today; a webroot control panel is an optional future
  phase, not in scope here.
- Identity randomization, transient overlay scaffold, third-party module-lib
  staging, hello banner module: all unchanged.

### Device ritual after this change

Install the zip, reboot. No APK install step; the pairing tripwire dissolves
(one artifact cannot mismatch itself). Upgrading over any older install: the
stale-module sweep removes prior syscfg-* dirs; if a manager APK from an
older build is still installed, uninstall it once manually.

## Error handling

- Install-time payload corruption → loud abort with ui_print message.
- Boot-time payload absence/corruption/id mismatch → silent `exit 0`, boot
  continues normally, no injection (unchanged from today's contract).
- Build-time missing outputs or same-bitness ABI conflict → non-zero make
  exit, no partial payload staged (unchanged from export_payload.sh).

## Testing

1. `make release` produces a zip whose listing contains `payload/` with the
   seven files above and no `bin/`, `lib/`, or machikado entries.
2. `ANDROID_HOME=$HOME/Android/Sdk scripts/check_identity.sh` → PASS on the
   reworked tree (two disjoint builds, zero leaks, gate covers payload/).
3. Negative test: corrupt one byte in a staged `payload/` binary in the
   staging dir → `customize.sh`-level verification aborts (unit-exercised by
   running the verification loop against a corrupted copy).
4. Device verification on the Pixel 9 Pro (after shell-root re-grant):
   uninstall old syscfg module, flash new zip, reboot → runtime dir populated
   under `/dev/<id>`, ptracer monitor running, hello banner matches target
   (existing module-hello checks), TracerPid evidence per prior methodology.
