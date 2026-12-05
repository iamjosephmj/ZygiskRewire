# Drop the APK — payload ships inside the module zip — Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Make the module zip self-contained by staging the runtime payload (`daemon`, `ptracer`, both loaders, `identity.props`) inside the zip, and delete the carrier APK and all gradle/APK machinery.

**Architecture:** `scripts/stage_payload.sh` writes `payload/` into the module staging dir during `make build`; `customize.sh` extracts and verifies it at install (loud abort on corruption); `post-fs-data.sh` stages from `$MODDIR/payload` instead of hunting an installed APK (silent bail on absence/mismatch, unchanged contract). The app module, gradle scaffolding, `export_payload.sh`, and the manager keep-list rule are removed.

**Tech Stack:** POSIX sh module scripts, GNU Make, bash build scripts, `zip`; no native code changes.

**Spec:** `docs/superpowers/specs/2026-12-06-drop-apk-payload-in-zip-design.md`

## Global Constraints

- Payload layout inside the zip, exactly (names from `build/identity.mk`):
  `payload/<ID_DAEMON_BIN>32`, `payload/<ID_DAEMON_BIN>64`,
  `payload/<ID_PTRACER_BIN>32`, `payload/<ID_PTRACER_BIN>64`,
  `payload/lib64/<ID_LIB_NAME>`, `payload/lib/<ID_LIB_NAME>`,
  `payload/identity.props` (`id=<ID_MOD_ID>` first line, then one
  `<name>.sha256=<hex>` per file, payload-relative paths).
- One ABI per bitness is staged (`PAYLOAD_ABIS ?= arm64-v8a armeabi-v7a`);
  requesting two ABIs of the same bitness is a hard error, never an overwrite.
- Boot-time failure contract: any payload absence/corruption/id mismatch in
  `post-fs-data.sh` → silent `exit 0`, boot continues, no injection. No
  identifying output on any failure path.
- Install-time failure contract: same corruption in `customize.sh` → loud
  `ui_print` + `abort`.
- The literal `tech.thessemaj.zygiskrewire` must not remain anywhere in the
  repo after this plan.
- Never run `scripts/render_module.sh` on `module/src/` templates (destructive
  token substitution; staged copies only).
- Commit messages: plain, no attribution trailers.

**Shared verification loop** (used by both `customize.sh` and
`post-fs-data.sh`; in boot context replace `abort_verify` with silent
`exit 0`):

```sh
ID_SEEN=""
while IFS= read -r line || [ -n "$line" ]; do
  key="${line%%=*}"
  value="${line#*=}"
  case "$key" in
    id)
      [ "$value" = "<EXPECTED_MODULE_ID>" ] || <FAIL>
      ID_SEEN=1
      ;;
    *.sha256)
      echo "$value  ${key%.sha256}" | sha256sum -c - >/dev/null 2>&1 || <FAIL>
      ;;
  esac
done < identity.props
[ -n "$ID_SEEN" ] || <FAIL>
```

---

### Task 1: `scripts/stage_payload.sh` + Makefile staging of `payload/`

**Files:**
- Create: `scripts/stage_payload.sh` (rework of `scripts/export_payload.sh`, which stays for now and is deleted in Task 5)
- Modify: `Makefile` (build target insertion only; APK-chain removal is Task 4)

**Interfaces:**
- Consumes: staged outputs `$(MODULE_OUT)/bin/<abi>/<ID_DAEMON_BIN><bits>`,
  `$(MODULE_OUT)/bin/<abi>/<ID_PTRACER_BIN><bits>`,
  `$(MODULE_OUT)/lib/<abi>/<ID_LIB_NAME>`; identity values from
  `$BUILD_DIR/identity.mk` (`ID_MOD_ID`, `ID_DAEMON_BIN`, `ID_PTRACER_BIN`, `ID_LIB_NAME`).
- Produces: `$(MODULE_OUT)/payload/` in the Global-Constraints layout. Task 2
  and Task 3 rely on that layout verbatim; Task 4 relies on the script name
  `scripts/stage_payload.sh` with signature `stage_payload.sh <MODULE_STAGING_DIR> [ABI...]`.

- [ ] **Step 1: Create `scripts/stage_payload.sh`**

Full content:

```bash
#!/usr/bin/env bash
# scripts/stage_payload.sh — stage the runtime payload into the module
# staging dir so the distributed zip is self-contained (replaces the Phase 4
# APK-assets carrier; the APK is gone).
#
# Staged layout (consumed by customize.sh at install and post-fs-data.sh at boot):
#   payload/<ID_DAEMON_BIN>32/64   flat — daemon, installed name
#   payload/<ID_PTRACER_BIN>32/64  flat — ptracer, installed name
#   payload/lib64/<ID_LIB_NAME>    64-bit loader
#   payload/lib/<ID_LIB_NAME>      32-bit loader
#   payload/identity.props         id=<ID_MOD_ID> + one <name>.sha256=<hex> per file
#
# One ABI per bitness is staged (default: the arm pair). Two ABIs of the same
# bitness is a hard error — their installed names would overwrite each other.
#
# Usage: scripts/stage_payload.sh <MODULE_STAGING_DIR> [ABI...]
#   <MODULE_STAGING_DIR> is the module staging dir (e.g. build/module/release)
#   whose bin/<abi>/ and lib/<abi>/ trees must already be populated.
set -euo pipefail

REPO_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
STAGE="${1:?usage: stage_payload.sh <MODULE_STAGING_DIR> [ABI...]}"
[ "$#" -gt 0 ] && shift
ABIS=("$@")

if [ "${#ABIS[@]}" -eq 0 ]; then
  ABIS=(arm64-v8a armeabi-v7a)
fi

die() { echo "stage_payload: ERROR: $*" >&2; exit 1; }

identity_of() {
  # Alternate build roots render their own identity; IDENTITY_MK overrides build/identity.mk.
  local mk="${IDENTITY_MK:-$REPO_ROOT/build/identity.mk}"
  sed -n "s/^$1 := //p" "$mk"
}
bits_of() { case "$1" in arm64-v8a | x86_64) echo 64 ;; *) echo 32 ;; esac; }

# --- Validate the identity and the staged build outputs (write nothing yet) ---

ID_MOD_ID="$(identity_of ID_MOD_ID)"
ID_DAEMON_BIN="$(identity_of ID_DAEMON_BIN)"
ID_PTRACER_BIN="$(identity_of ID_PTRACER_BIN)"
ID_LIB_NAME="$(identity_of ID_LIB_NAME)"
[ -n "$ID_MOD_ID" ] && [ -n "$ID_DAEMON_BIN" ] && [ -n "$ID_PTRACER_BIN" ] \
  && [ -n "$ID_LIB_NAME" ] \
  || die "identity.mk is missing ID_MOD_ID/ID_DAEMON_BIN/ID_PTRACER_BIN/ID_LIB_NAME"

SEEN_BITS=""
for abi in "${ABIS[@]}"; do
  bits="$(bits_of "$abi")"
  case " $SEEN_BITS " in
    *" $bits "*) die "two ABIs of the same bitness requested ($abi); their installed names would overwrite each other" ;;
  esac
  SEEN_BITS="$SEEN_BITS $bits"
  for f in "bin/$abi/${ID_DAEMON_BIN}${bits}" \
           "bin/$abi/${ID_PTRACER_BIN}${bits}" \
           "lib/$abi/${ID_LIB_NAME}"; do
    [ -f "$STAGE/$f" ] \
      || die "module build output missing for ABI $abi: $STAGE/$f"
  done
done

# --- Stage ---

OUT="$STAGE/payload"
PROPS="$OUT/identity.props"

# Rebuild the payload tree from scratch so no stale file survives an identity change.
rm -rf "$OUT"
mkdir -p "$OUT/lib" "$OUT/lib64"
printf 'id=%s\n' "$ID_MOD_ID" > "$PROPS"

copy_out() { # $1 = staged source, $2 = payload-relative destination, $3 = kind (bin|lib)
  cp "$STAGE/$1" "$OUT/$2"
  if [ "$3" = bin ]; then
    chmod 755 "$OUT/$2"
  else
    chmod 644 "$OUT/$2"
  fi
  printf '%s.sha256=%s\n' "$2" "$(sha256sum "$OUT/$2" | cut -d ' ' -f1)" >> "$PROPS"
}

# Stable ordering: 64-bit family first, then 32-bit; daemon, ptracer, loader.
for abi in "${ABIS[@]}"; do
  bits="$(bits_of "$abi")"
  copy_out "bin/$abi/${ID_DAEMON_BIN}${bits}" "${ID_DAEMON_BIN}${bits}" bin
  copy_out "bin/$abi/${ID_PTRACER_BIN}${bits}" "${ID_PTRACER_BIN}${bits}" bin
  if [ "$bits" -eq 64 ]; then
    copy_out "lib/$abi/${ID_LIB_NAME}" "lib64/${ID_LIB_NAME}" lib
  else
    copy_out "lib/$abi/${ID_LIB_NAME}" "lib/${ID_LIB_NAME}" lib
  fi
done

# Self-check: every recorded digest must verify against the staged file.
rc=0
while IFS='=' read -r key hash; do
  case "$key" in
    id) ;;
    *.sha256) echo "$hash  $OUT/${key%.sha256}" | sha256sum -c - >/dev/null 2>&1 || rc=1 ;;
  esac
done < "$PROPS"
[ "$rc" -eq 0 ] || die "payload self-check failed against $PROPS"

echo "stage_payload: staged $(( $(wc -l < "$PROPS") - 1 )) files to $OUT (id=$ID_MOD_ID)"
```

- [ ] **Step 2: Wire it into the `build` target**

In the `Makefile` `build` target, immediately after the "Copying binaries..."
`for arch in $(ARCHS); do … done` block and before the `@echo "Copying webroot..."` line, insert one recipe line:

```make
	@echo "Staging payload..."
	@IDENTITY_MK="$(IDENTITY_MK)" bash scripts/stage_payload.sh $(MODULE_OUT) $(PAYLOAD_ABIS)
```

(`IDENTITY_MK` is mandatory in the prefix: gate runs build with
`BUILD_DIR`/`IDENTITY_MK` overrides, and stage_payload.sh must read THAT
build's identity, never the default `build/identity.mk`.)

(`PAYLOAD_ABIS` stays defined; it is no longer APK-specific — its comment
block at the top of the Makefile gets reworded in Task 4.)

- [ ] **Step 3: Build and verify the zip carries the payload**

Run: `make release`
Expected: succeeds; output includes `stage_payload: staged 7 files to ... payload (id=syscfg-...)`.

Run:
```bash
unzip -l build/out/SysConfig-*-release.zip | grep -E "payload/|bin/|lib/" | head -20
```
Expected: the seven `payload/` entries (4 flat bins + `payload/lib64/<lib>` + `payload/lib/<lib>` + `payload/identity.props`), and NO `bin/<abi>/` or `lib/<abi>/` entries (the zip excludes `'bin/*' 'lib/*'`, which do not match `payload/...`).

- [ ] **Step 4: Commit**

```bash
git add scripts/stage_payload.sh Makefile
git commit -m "feat: stage runtime payload inside the module zip"
```

---

### Task 2: `customize.sh` — install-time payload extraction + loud verification

**Files:**
- Modify: `module/src/customize.sh` (template; the block around the current
  "INFO: The manager app's APK is the payload carrier now" comment,
  `rm -rf "$MODPATH/bin" ...` lines, and the webroot extraction)

**Interfaces:**
- Consumes: `$ZIPFILE`, `$MODPATH`, `$ID_MOD_ID` (already sourced from
  `$TMPDIR/identity.env` earlier in the script); zip entries `payload/*` from Task 1.
- Produces: `$MODPATH/payload/` on the installed device. Task 3's boot stub reads exactly that path.

- [ ] **Step 1: Replace the obsolete invariant block with payload extraction + verification**

Find this block in `module/src/customize.sh`:

```sh
# INFO: The manager app's APK is the payload carrier now — the module dir
#         must hold no runtime binaries. Remove the bin/, lib/, lib64/ and
#         system/ trees both from this install and as stale leftovers when
#         upgrading over a Phase 1-3 build that staged them here.
rm -rf "$MODPATH/bin" "$MODPATH/lib" "$MODPATH/lib64" "$MODPATH/system"
```

Replace it with:

```sh
# INFO: The zip is self-contained (no carrier APK): the runtime payload
#         (daemon, ptracer, loaders, identity.props) ships inside this zip
#         and lives in the module dir. Extract it, then verify loudly —
#         install time is the one place a loud failure is acceptable; the
#         boot stub stays silent on the same corruption.
ui_print "- Extracting runtime payload"
unzip -o "$ZIPFILE" 'payload/*' -d "$MODPATH" >&2
if [ ! -f "$MODPATH/payload/identity.props" ]; then
  ui_print "*********************************************************"
  ui_print "! Runtime payload missing from zip!"
  ui_print "! This zip may be corrupted, please try downloading again"
  abort    "*********************************************************"
fi

PAYLOAD="$MODPATH/payload"
cd "$PAYLOAD" || abort "! Cannot enter payload dir"
ID_SEEN=""
while IFS= read -r line || [ -n "$line" ]; do
  key="${line%%=*}"
  value="${line#*=}"
  case "$key" in
    id)
      if [ "$value" != "$ID_MOD_ID" ]; then
        ui_print "*********************************************************"
        ui_print "! Payload identity mismatch ($value != $ID_MOD_ID)!"
        abort    "*********************************************************"
      fi
      ID_SEEN=1
      ;;
    *.sha256)
      if ! echo "$value  ${key%.sha256}" | sha256sum -c - >/dev/null 2>&1; then
        ui_print "*********************************************************"
        ui_print "! Payload file failed verification: ${key%.sha256}!"
        ui_print "! This zip may be corrupted, please try downloading again"
        abort    "*********************************************************"
      fi
      ;;
  esac
done < identity.props
if [ -z "$ID_SEEN" ]; then
  ui_print "*********************************************************"
  ui_print "! Payload identity.props carries no id!"
  abort    "*********************************************************"
fi
cd "$MODPATH"
```

- [ ] **Step 2: Negative test — corrupted payload fails the verification loop**

The rendered script cannot run on the host, so exercise the exact loop standalone:

```bash
cd /tmp && rm -rf payload-test && mkdir -p payload-test/corrupt payload-test/intact
unzip -o -j /home/joseph/AndroidStudioProjects/ZygiskRewire/ReZygisk/build/out/SysConfig-*-release.zip 'payload/*' -d payload-test/intact >/dev/null
cp -r payload-test/intact payload-test/corrupt
# Corrupt one byte of the first binary in the copy:
first_bin=$(cd payload-test/corrupt && ls | grep -Ev 'identity.props|lib' | head -1)
printf 'X' | dd of=payload-test/corrupt/$first_bin bs=1 seek=64 conv=notrunc 2>/dev/null
```

Then run this twice (once with `DIR=intact`, once with `DIR=corrupt`), substituting the real module id for `<MOD_ID>` (read it from `ReZygisk/build/identity.mk`):

```bash
cd payload-test/$DIR && sh -c '
ID_MOD_ID=<MOD_ID>; FAIL=0
cd . || FAIL=1
ID_SEEN=""
while IFS= read -r line || [ -n "$line" ]; do
  key="${line%%=*}"; value="${line#*=}"
  case "$key" in
    id) [ "$value" = "$ID_MOD_ID" ] || FAIL=1; ID_SEEN=1 ;;
    *.sha256) echo "$value  ${key%.sha256}" | sha256sum -c - >/dev/null 2>&1 || FAIL=1 ;;
  esac
done < identity.props
[ -n "$ID_SEEN" ] || FAIL=1
echo "verification FAIL=$FAIL"'
```

Expected: `intact` prints `verification FAIL=0`; `corrupt` prints `verification FAIL=1`.

- [ ] **Step 3: Syntax check and rebuild**

Run: `sh -n module/src/customize.sh && make release`
Expected: no syntax errors; release succeeds (rendered zip picks up the new block).

- [ ] **Step 4: Commit**

```bash
git add module/src/customize.sh
git commit -m "feat: install-time payload extraction with loud verification"
```

---

### Task 3: `post-fs-data.sh` — stage from the module dir, APK hunt deleted

**Files:**
- Modify: `module/src/post-fs-data.sh` (template; the APK-discovery and
  extraction block between the `module.prop` restore comment block and the
  `mv`/staging steps)

**Interfaces:**
- Consumes: `$MODDIR/payload/` installed by Task 2; the shared verification
  loop (Global Constraints); `$TMP_PATH` from `@@TMP_PATH@@`.
- Produces: unchanged staging contract — `$TMP_PATH/ovl/{lib,lib64}` loaders
  and `$TMP_PATH/bin/<daemon|ptracer><bits>` executables, then the existing
  third-party staging, overlay prep, and monitor launch, all untouched.

- [ ] **Step 1: Replace the APK discovery + extraction block**

Find and delete this block in `module/src/post-fs-data.sh`:

```sh
# INFO: The module directory carries no binaries anymore — the manager app's
#         installed APK is the payload carrier (Phase 4). If the app is not
#         installed there is no payload anywhere: bail out before creating
#         anything (no runtime dir, no injection this boot — boot continues
#         normally). No identifying output on any failure path.
# INFO: Android 11+ nests the installed package under TWO random directory
#         levels (/data/app/~~rnd==/<pkg>-rnd==/base.apk) and sh globs do not
#         cross '/', so the glob needs both levels. The find fallback uses
#         -maxdepth 3, which covers exactly that two-level layout; a
#         hypothetical three-deep layout would need -maxdepth 4.
APK=$(ls /data/app/*/*/tech.thessemaj.zygiskrewire*/base.apk 2>/dev/null | head -1)
if [ ! -f "$APK" ]; then
  APK=$(find /data/app -maxdepth 3 -name base.apk -path '*tech.thessemaj.zygiskrewire*' 2>/dev/null | head -1)
fi
if [ ! -f "$APK" ]; then
  exit 0
fi

rm -rf "$TMP_PATH"
mkdir -p "$TMP_PATH/bin" "$TMP_PATH/ovl/lib64" "$TMP_PATH/ovl/lib"
chmod 700 "$TMP_PATH"

# INFO: Extract the payload PRESERVING the lib/ + lib64/ loader subdirs (no
#         -j for those entries): both loaders share one installed name, the
#         subdirectory IS the bitness. The daemon/ptracer binaries are flat
#         assets and land beside them together with identity.props.
unzip -o "$APK" 'assets/payload/*' -d "$TMP_PATH" >/dev/null 2>&1 || exit 0
PAYLOAD="$TMP_PATH/assets/payload"
[ -f "$PAYLOAD/identity.props" ] || exit 0
```

Replace with:

```sh
# INFO: The zip is self-contained: the module dir carries the runtime
#         payload under payload/ (staged by customize.sh at install). If it
#         is missing there is no payload anywhere: bail out before creating
#         anything (no runtime dir, no injection this boot — boot continues
#         normally). No identifying output on any failure path.
PAYLOAD="$MODDIR/payload"
[ -f "$PAYLOAD/identity.props" ] || exit 0

rm -rf "$TMP_PATH"
mkdir -p "$TMP_PATH/bin" "$TMP_PATH/ovl/lib64" "$TMP_PATH/ovl/lib"
chmod 700 "$TMP_PATH"
```

- [ ] **Step 2: Keep `cd "$PAYLOAD"`, keep the verification loop, switch `mv` to `cp`**

The existing lines `cd "$PAYLOAD" || exit 0` and the whole
`identity.props` verification loop (through `[ -n "$ID_SEEN" ] || exit 0`)
stay byte-identical — the loop reads `identity.props` from the cwd, which is
now the module-dir payload. Then replace the staging `mv` block:

```sh
# INFO: Stage the verified payload. Binaries land flat in bin/ under their
#         installed names (the monitor re-execs ./bin/... from $TMP_PATH as
#         its cwd); the loaders become the overlay upper tree. COPIES, not
#         moves: the module-dir payload is the persistent install; the
#         tmpfs runtime tree is the exec/overlay source for this session and
#         wipes at reboot.
cp lib64/* "$TMP_PATH/ovl/lib64/" 2>/dev/null || exit 0
cp lib/* "$TMP_PATH/ovl/lib/" 2>/dev/null || exit 0
cp @@DAEMON_BIN@@32 @@DAEMON_BIN@@64 @@PTRACER_BIN@@32 @@PTRACER_BIN@@64 "$TMP_PATH/bin/" || exit 0
chmod 755 "$TMP_PATH/bin/"* 2>/dev/null || exit 0
```

Also delete the later `rm -rf "$TMP_PATH/assets"` line (there is no assets
tree anymore; the module dir must stay intact for future boots).

- [ ] **Step 3: Verify template + rendered output**

Run:
```bash
sh -n module/src/post-fs-data.sh
grep -c "thessemaj\|/data/app\|assets/payload" module/src/post-fs-data.sh
make release
grep -c "thessemaj\|/data/app" build/module/release/post-fs-data.sh
```
Expected: syntax clean; first grep prints `0`; release succeeds; second grep prints `0`.

- [ ] **Step 4: Commit**

```bash
git add module/src/post-fs-data.sh
git commit -m "feat: boot stub stages payload from the module dir, APK hunt removed"
```

---

### Task 4: Strip the APK/gradle chain from the Makefile

**Files:**
- Modify: `Makefile`

**Interfaces:**
- Consumes: `scripts/stage_payload.sh` (Task 1), `PAYLOAD_ABIS` (kept).
- Produces: `make release` = gen identity → build → zip. No gradle, no
  `app-payload`, no `PAYLOAD_PROPS`, no `CARRIER_APK`.

- [ ] **Step 1: Delete the APK machinery, keep `PAYLOAD_ABIS`**

In the top block (lines ~20–38), remove `PAYLOAD_PROPS`, `PAYLOAD_GOAL`, and
`CARRIER_APK` and their comment blocks; reword the `PAYLOAD_ABIS` comment to:

```make
# Payload staging (payload/ inside the module zip): the asset names are keyed
# by bitness (32/64 suffixes, lib/ + lib64/ loader subdirs), so exactly one
# ABI per bitness is staged — the arm pair by default; override for an
# x86-family payload: make release PAYLOAD_ABIS="x86_64 x86".
PAYLOAD_ABIS ?= arm64-v8a armeabi-v7a
```

- [ ] **Step 2: Simplify the `release` target**

`release` becomes exactly:

```make
release:
	$(ROOT_DIR)/scripts/gen_identity.sh $(BUILD_DIR)
	$(MAKE) BUILD_TYPE=release BUILD_DIR=$(BUILD_DIR) build
```

Delete the entire serial gradle tail (`CARRIER_APK` if-block, "Paired carrier
APK built" / "WARNING: carrier APK build FAILED" echoes) and its INFO comment.

- [ ] **Step 3: Remove `app-payload` and the `$(PAYLOAD_PROPS)` rule**

- `.PHONY` line: `identity app-payload` → `identity`.
- Delete the `app-payload:` goal.
- Delete the whole `ifeq ($(CURDIR)/build,$(BUILD_DIR)) $(PAYLOAD_PROPS): … endif` conditional rule.
- Update the stale Phase 4 comment above the `zip -r9` recipe (the one
  starting "INFO: The staged bin/ + lib/ trees are kept for export_payload.sh
  …"): the trees now feed `scripts/stage_payload.sh`, and the zip excludes
  them while including `payload/`.

- [ ] **Step 4: Verify no APK machinery remains and release still works**

Run:
```bash
grep -n "gradle\|app-payload\|PAYLOAD_PROPS\|CARRIER_APK\|apk" Makefile
make release
unzip -l build/out/SysConfig-*-release.zip | grep -c payload/
```
Expected: grep prints nothing; release succeeds; payload count ≥ 7.

- [ ] **Step 5: Commit**

```bash
git add Makefile
git commit -m "build: drop carrier-APK chain, release produces the zip alone"
```

---

### Task 5: Delete the app module, gradle scaffolding, `export_payload.sh`

**Files:**
- Delete: `app/` (whole tree — Phase 5 UI sources, payload assets, resources)
- Delete: `settings.gradle.kts`, `build.gradle.kts`, `gradle/`, `gradlew`, `gradlew.bat`, `gradle.properties`, `keystore.properties.example`, `local.properties`
- Delete: `scripts/export_payload.sh`
- Modify: `.gitignore` (drop the Gradle/keystore entries that reference deleted paths)

**Interfaces:**
- Consumes: nothing (removal only). Nothing else in the repo may reference these paths — Task 4 already stripped the Makefile; if `grep` in Step 2 finds references, fix them before deleting.

- [ ] **Step 1: Update `.gitignore`**

Delete the block:

```
# Gradle / Android app build outputs
.gradle/
app/build/
local.properties
```

and the block:

```
# Release signing material (never commit)
keystore.properties
*.jks
*.keystore
```

Keep `.clangd`, `.clang-format`, `.idea`, `.vscode`, `build`, and the
`module/identity.env` block untouched.

- [ ] **Step 2: Prove nothing references the doomed paths**

Run:
```bash
grep -rn "gradle\|gradlew\|export_payload\|app/build\|keystore" --include="*.sh" --include="Makefile" --include="*.mk" --include="*.py" . 2>/dev/null | grep -v "\.git/" | grep -v stage_payload.sh:
```
Expected: no output (references already removed by Tasks 1–4). If any hit appears, fix the referencing file first — do not delete while a live reference exists.

- [ ] **Step 3: Delete the files**

```bash
git rm -r --quiet app settings.gradle.kts build.gradle.kts gradle gradlew gradlew.bat gradle.properties keystore.properties.example scripts/export_payload.sh
rm -f local.properties   # gitignored, never tracked
```

- [ ] **Step 4: Rebuild clean to prove nothing broke**

Run: `rm -rf build && make release`
Expected: full rebuild succeeds; zip present with payload entries.

- [ ] **Step 5: Commit**

```bash
git add -A
git commit -m "feat: remove carrier APK and gradle scaffolding"
```

---

### Task 6: Identity gate — drop the manager keep-list, full PASS

**Files:**
- Modify: `scripts/check_identity.sh`

**Interfaces:**
- Consumes: the reworked build (Tasks 1–5) — the gate builds two disjoint releases, so it exercises the whole chain end to end.
- Produces: gate PASS evidence; no keep-list entry left that could mask a `zygiskrewire` leak.

- [ ] **Step 1: Remove the manager-package keep-list rule**

In `filter_keep_list()`, delete the final substitution:

```
s/tech[.]thessemaj[.]zygiskrewire/the-manager-app/g
```

so the sed becomes:

```bash
  sed -E 's/zygisk_module_entry//g; s/zygisk_companion_entry//g; s/ZYGISK_ENABLED//g; s,/zygisk([^[:alnum:]_]|$),/dir\1,g'
```

Delete the comment paragraph above it (the one explaining the Phase 4
package-id keep-list), keeping the other keep-list commentary.

- [ ] **Step 2: Prove the literal is gone from the repo**

Run:
```bash
grep -rn "thessemaj" . 2>/dev/null | grep -v "\.git/" | grep -v build/
```
Expected: no output. (`build/` staging is regenerated, not source; if a hit
appears in `build/` only, it is stale staging — `rm -rf build` clears it.)

- [ ] **Step 3: Run the full gate**

Run: `ANDROID_HOME=$HOME/Android/Sdk scripts/check_identity.sh`
Expected: `PASS: builds are identity-disjoint and neutral`. If it reports
leaks, the leaked strings are real now that the keep-list mask is gone — fix
the leak, not the gate.

- [ ] **Step 4: Commit**

```bash
git add scripts/check_identity.sh
git commit -m "build: drop manager-package keep-list from identity gate"
```

---

### Task 7: Docs — README and METHODOLOGY describe zip-payload delivery

**Files:**
- Modify: `README.md` (APK/carrier passages at approximately lines 37, 69–79,
  93, 101–108, 170, 189–200, 214, 219)
- Modify: `docs/METHODOLOGY.md` (approximately lines 6–7, 15, 21–24, 26–33, 51)

**Interfaces:**
- Consumes: the shipped architecture after Tasks 1–6.
- Produces: documentation consistent with the delivered artifact. No code dependency.

- [ ] **Step 1: Rewrite README passages**

Apply these replacements at the grep-located passages (match surrounding prose style):

- "payload ships inside the manager app's APK" → "the zip is self-contained: the runtime payload ships inside the module zip".
- The architecture paragraph (69–79): the manager app no longer exists; state that the module zip carries `payload/` (daemon, ptracer, loaders, `identity.props`), extracted at install into the module dir, verified by sha256, staged into the tmpfs runtime dir at boot.
- The flow line (79): `flash zip → boot → stage payload from module dir → sha256 gate → tmpfs → overlay /system/lib → ptrace init → inject zygote`.
- The sequence diagram (101–108): replace the APK participant with the module dir (`/data/adb/modules/<id>/payload/`); the stub reads `payload/identity.props` from there.
- The table row (93) "Delivery": now "payload file names + `identity.props` (id + per-file sha256), shipped inside the zip".
- The manager-HUD section (~170) and the build/install instructions (189–200): delete gradle commands; `make release` yields the zip alone; install is flash zip → reboot. Remove the APK↔zip pairing warning and the "install the paired APK" step.
- The table row (~214) on package visibility: the carrier app no longer exists — nothing app-shaped on the device.
- Closing architecture sentence (~219): "per-build identity, zip-embedded payload delivery, tmpfs runtime".

- [ ] **Step 2: Rewrite METHODOLOGY passages**

- Section 2 heading "Boot-from-APK payload delivery" → "Boot-time payload staging from the module dir"; body: the zip carries the payload; customize.sh extracts + verifies loudly at install; the boot stub stages silently from `$MODDIR/payload`.
- Replace the APK-glob bullet (32–33) with module-dir staging.
- The line ~51 ("the payload moved into the APK (the extracted payload IS the session copy)") → the payload lives in the module dir; the tmpfs runtime tree is the session copy, refreshed from the module dir each boot.
- The release-artifacts sentence (~21–24): "the module zip ships per release" — drop the APK mention.

- [ ] **Step 3: Verify no stale APK claims remain**

Run: `grep -rn -i "apk\|carrier\|gradle" README.md docs/METHODOLOGY.md`
Expected: only intentional mentions (e.g. "install from KernelSU or Magisk app" style manager references are fine; no carrier-APK delivery claims).

- [ ] **Step 4: Commit**

```bash
git add README.md docs/METHODOLOGY.md
git commit -m "docs: zip-only payload delivery, carrier APK removed"
```

---

### Task 8: Final verification + workspace-root scaffold cleanup

**Files:**
- Delete (outside this repo, untracked): `/home/joseph/AndroidStudioProjects/ZygiskRewire/app/` — the stale bare Android Studio template scaffold (template manifest, no sources, duplicate package id `tech.thessemaj.zygiskrewire`). Approved in design discussion; untracked and unrecoverable once deleted, so re-verify it is the scaffold before deleting.

**Interfaces:** none — verification and cleanup only.

- [ ] **Step 1: Confirm the scaffold identity, then delete**

```bash
ls /home/joseph/AndroidStudioProjects/ZygiskRewire/app/src/main/java/ 2>/dev/null
```
Expected: no `tech` tree (empty template). Then:
```bash
rm -rf /home/joseph/AndroidStudioProjects/ZygiskRewire/app
```
Leave the rest of the workspace root (`.idea`, `gradle*`, `settings.gradle.kts`, …) alone; report them to Joseph for a one-shot wipe decision.

- [ ] **Step 2: Full local verification sweep**

```bash
cd /home/joseph/AndroidStudioProjects/ZygiskRewire/ReZygisk
rm -rf build
make release
unzip -l build/out/SysConfig-*-release.zip | grep -E "payload/" | wc -l   # >= 7
unzip -l build/out/SysConfig-*-release.zip | grep -E " bin/| lib/" | wc -l # 0
ANDROID_HOME=$HOME/Android/Sdk scripts/check_identity.sh                  # PASS
grep -rn "thessemaj" . | grep -v "\.git/" | grep -v build/                 # empty
```

- [ ] **Step 3: Device handoff (manual, needs Joseph)**

Joseph: re-grant shell root to the KSU manager on the Pixel 9 Pro, then:
1. Uninstall the currently installed syscfg module (stale identity).
2. `adb push build/out/SysConfig-*-<commit>-release.zip /data/local/tmp/` and install via ksud (or flash through the KSU manager app).
3. Reboot; verify `/dev/<new-id>/bin` populated, ptracer monitor running, hello banner appears in a target app.

No APK step exists anymore. If an old manager APK were installed (none is, per 2026-12-06 check), uninstall it once.

- [ ] **Step 4: Commit any stragglers**

```bash
git status --porcelain   # should be empty; commit leftovers if any
```
