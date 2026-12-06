#!/system/bin/sh

set -e

MODDIR=${0%/*}
if [ "$ZYGISK_ENABLED" ]; then
  exit 0
fi

cd "$MODDIR"

if [ "$(which magisk)" ]; then
  for file in ../*; do
    if [ -d "$file" ] && [ -d "$file/zygisk" ] && ! [ -f "$file/disable" ]; then
      if [ -f "$file/post-fs-data.sh" ]; then
        cd "$file"
        log -p i -t "@@TAG@@-sh" "Manually trigger post-fs-data.sh for $file"

        # INFO: Don't propagate errexit
        set +e

        sh "$(realpath ./post-fs-data.sh)"

        # INFO: Re-enable errexit
        set -e

        cd "$MODDIR"
      fi
    fi
  done
fi

export TMP_PATH=@@TMP_PATH@@

# INFO: Restore module.prop to its default state before the monitor writes
#         to it, so that it never duplicates the module status in there. A
#         missing backup means a broken install: no output, boot continues
#         normally with no injection.
cp "$MODDIR/module.prop.bak" "$MODDIR/module.prop" 2>/dev/null || exit 0

# INFO: The zip is self-contained: the module dir carries the runtime
#         payload under payload/ (staged by customize.sh at install). If it
#         is missing there is no payload anywhere: bail out before creating
#         anything (no runtime dir, no injection this boot — boot continues
#         normally). No identifying output on any failure path.
PAYLOAD="$MODDIR/payload"
[ -f "$PAYLOAD/identity.props" ] || exit 0

# INFO: Runtime-dir setup fails silently like every other boot-side path:
#         no output, boot continues normally with no injection.
rm -rf "$TMP_PATH" 2>/dev/null || exit 0
mkdir -p "$TMP_PATH/bin" "$TMP_PATH/ovl/lib64" "$TMP_PATH/ovl/lib" 2>/dev/null || exit 0
chmod 700 "$TMP_PATH" 2>/dev/null || exit 0

# INFO: Fail-safe verification. identity.props is STRICT key=value split on
#         '=' (no spaces). The sha256 keys carry the payload-relative path, so
#         lib64/<lib>.sha256 verifies the loader in place inside the
#         module-dir payload. A module-id mismatch or ANY sha256 mismatch
#         means a corrupted or foreign payload: no injection this boot, boot
#         continues normally.
cd "$PAYLOAD" || exit 0

# INFO: A missing module.prop must not trip errexit (rc=2 abort); a missing
#         id is just as fatal to verification — either way boot continues
#         normally with no injection.
MODULE_ID=$(sed -n 's/^id=//p' "$MODDIR/module.prop" 2>/dev/null) || exit 0
[ -n "$MODULE_ID" ] || exit 0

# INFO: A truncated or empty identity.props must not verify vacuously — the
#         id key is mandatory; if it was never seen the payload is foreign.
#         An id-only manifest must not verify vacuously either: at least one
#         sha256 entry has to have been checked.
ID_SEEN=""
SHA_SEEN=""
while IFS= read -r line || [ -n "$line" ]; do
  key="${line%%=*}"
  value="${line#*=}"
  case "$key" in
    id)
      [ "$value" = "$MODULE_ID" ] || exit 0
      ID_SEEN=1
      ;;
    *.sha256)
      echo "$value  ${key%.sha256}" | sha256sum -c - >/dev/null 2>&1 || exit 0
      SHA_SEEN=1
      ;;
  esac
done < identity.props
[ -n "$ID_SEEN" ] || exit 0
[ -n "$SHA_SEEN" ] || exit 0

# INFO: Stage the verified payload. Binaries land flat in bin/ under their
#         installed names (the monitor re-execs ./bin/... from $TMP_PATH as
#         its cwd); the loaders become the overlay upper tree. COPIES, not
#         moves: the module-dir payload is the persistent install; the
#         tmpfs runtime tree is the exec/overlay source for this session and
#         wipes at reboot.
# INFO: The copy list is the verified manifest itself, nothing else: a key
#         under lib64/ or lib/ lands at $TMP_PATH/ovl/<key> (minus the
#         .sha256 suffix), a flat key lands at $TMP_PATH/bin/<name>. Unlisted
#         files in the module dir can therefore never reach the runtime tree,
#         and any key outside that layout bails. Both bitness loader dirs must
#         yield at least one file or the stub bails: each bitness has its own
#         loader, and a missing one must never mount a one-sided overlay.
LIB64_STAGED=""
LIB_STAGED=""
while IFS= read -r line || [ -n "$line" ]; do
  key="${line%%=*}"
  case "$key" in
    lib64/*.sha256)
      keypath="${key%.sha256}"
      name="${keypath#lib64/}"
      case "$name" in */*) exit 0 ;; esac
      cp -- "$keypath" "$TMP_PATH/ovl/lib64/$name" 2>/dev/null || exit 0
      LIB64_STAGED=1
      ;;
    lib/*.sha256)
      keypath="${key%.sha256}"
      name="${keypath#lib/}"
      case "$name" in */*) exit 0 ;; esac
      cp -- "$keypath" "$TMP_PATH/ovl/lib/$name" 2>/dev/null || exit 0
      LIB_STAGED=1
      ;;
    *.sha256)
      name="${key%.sha256}"
      case "$name" in */*) exit 0 ;; esac
      cp -- "$name" "$TMP_PATH/bin/$name" 2>/dev/null || exit 0
      ;;
  esac
done < identity.props
[ -n "$LIB64_STAGED" ] || exit 0
[ -n "$LIB_STAGED" ] || exit 0
chmod 755 "$TMP_PATH/bin/"* 2>/dev/null || exit 0

# INFO: Stage third-party module libraries (foreign injected modules living
#         under /data/adb/modules) into the overlay upper under
#         NEUTRAL names so the loader maps them from /system/lib64/<neutral>.so
#         and app memory maps never expose /data/adb/modules paths. The
#         neutral name is "ov" + the first 8 hex chars of sha256(module id) —
#         deterministic per module id, so staged names are stable across
#         reboots and the .ovl marker ksud reads stays valid. Both bitness
#         libraries are staged when present (arm64-v8a -> ovl/lib64,
#         armeabi-v7a -> ovl/lib). The neutral basename is written to
#         <module>/zygisk/.ovl; ksud's ReadModules handler prefers
#         /system/lib64/<neutral>.so when the marker exists and the file is
#         accessible, and falls back to the module-dir path otherwise
#         (modules staged by an older build or whose staging failed).
#         Disabled modules are skipped, mirroring ksud's own module scan.
#         Everything here is best-effort: any staging failure just means that
#         module keeps loading from its module-dir path.
# INFO: This staging must complete before ksud/zygote start and before
#         the monitor mounts the overlay (nothing is mounted in the shell):
#         the staged copies are upper-layer files at mount time, and the
#         markers exist by the time the loader requests the module list.
SELF_ID="$MODULE_ID"
if [ -f "$MODDIR/identity.env" ]; then
  set +e
  # shellcheck disable=SC1091
  . "$MODDIR/identity.env"
  set -e
  if [ -n "$ID_MOD_ID" ]; then
    SELF_ID="$ID_MOD_ID"
  fi
fi

stage_module_libs() {
  local self_id="$1" dir moddir modid hash neutral arch bits src dest staged
  for dir in /data/adb/modules/*/zygisk; do
    [ -d "$dir" ] || continue
    moddir="${dir%/zygisk}"
    modid="${moddir##*/}"
    if [ "$modid" = "$self_id" ]; then
      continue
    fi
    if [ -f "$moddir/disable" ]; then
      continue
    fi
    hash=$(printf '%s' "$modid" | sha256sum | cut -c1-8) || continue
    neutral="ov${hash}.so"
    staged=""
    for arch in arm64-v8a:lib64 armeabi-v7a:lib; do
      bits="${arch#*:}"
      arch="${arch%:*}"
      src="$moddir/zygisk/$arch.so"
      [ -f "$src" ] || continue
      dest="$TMP_PATH/ovl/$bits/$neutral"
      cp "$src" "$dest" 2>/dev/null || continue
      chmod 644 "$dest" 2>/dev/null || true
      chcon u:object_r:system_lib_file:s0 "$dest" 2>/dev/null || true
      staged=1
    done
    if [ -n "$staged" ]; then
      printf '%s\n' "$neutral" > "$moddir/zygisk/.ovl" 2>/dev/null || true
      chmod 644 "$moddir/zygisk/.ovl" 2>/dev/null || true
    fi
  done
  return 0
}
stage_module_libs "$SELF_ID"

cd "$TMP_PATH"

# INFO: The monitor mounts the /system/lib{,64} overlays itself (transient
#         scaffold: mounted before zygote, unmounted once every loader has
#         consumed it - see loader/src/ptracer/overlay_mount.c). Staging only
#         finalizes perms, labels, and the overlayfs workdirs so zygote reads
#         the uppers exactly like system libs. No mount happens in the shell
#         anymore, so /proc/mounts never shows an overlay in the app-visible
#         namespace after boot settles.
for bits in lib64 lib; do
  upper="$TMP_PATH/ovl/$bits"
  [ -d "$upper" ] || continue
  chmod 644 "$upper/"* 2>/dev/null || true
  chcon u:object_r:system_lib_file:s0 "$upper/"* 2>/dev/null || true
  mkdir -p "$upper.w" 2>/dev/null || true
done

# INFO: Utilize the one with the biggest output, as some devices with Tango have the full list
#         in ro.product.cpu.abilist but others only have a subset there, and the full list in
#         ro.system.product.cpu.abilist
CPU_ABIS_PROP1=$(getprop ro.system.product.cpu.abilist)
CPU_ABIS_PROP2=$(getprop ro.product.cpu.abilist)

if [ "${#CPU_ABIS_PROP2}" -gt "${#CPU_ABIS_PROP1}" ]; then
  CPU_ABIS=$CPU_ABIS_PROP2
else
  CPU_ABIS=$CPU_ABIS_PROP1
fi

cd "$TMP_PATH"

if [[ "$CPU_ABIS" == *"arm64-v8a"* || "$CPU_ABIS" == *"x86_64"* ]]; then
  ./bin/@@PTRACER_BIN@@64 monitor &
else
  # INFO: Device is 32-bit only

  ./bin/@@PTRACER_BIN@@32 monitor &
fi

exit 0
