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
# Exactly one ABI per bitness is staged, and both bitnesses are required
# (default: the arm pair): the boot stub stages and the monitor opens both
# bitnesses unconditionally, so a single-bitness payload would silently never
# inject on the missing bitness. Two ABIs of the same bitness is a hard error
# — their installed names would overwrite each other.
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
# INFO: An unknown ABI token is rejected outright — silently mapping it to
#         32-bit would stage a wrongly-named payload instead of failing.
bits_of() {
  case "$1" in
    arm64-v8a | x86_64) echo 64 ;;
    armeabi-v7a | x86) echo 32 ;;
    *) die "unknown ABI: $1" ;;
  esac
}

# --- Validate the identity and the staged build outputs (write nothing yet) ---

ID_MOD_ID="$(identity_of ID_MOD_ID)"
ID_DAEMON_BIN="$(identity_of ID_DAEMON_BIN)"
ID_PTRACER_BIN="$(identity_of ID_PTRACER_BIN)"
ID_LIB_NAME="$(identity_of ID_LIB_NAME)"
[ -n "$ID_MOD_ID" ] && [ -n "$ID_DAEMON_BIN" ] && [ -n "$ID_PTRACER_BIN" ] \
  && [ -n "$ID_LIB_NAME" ] \
  || die "identity.mk is missing ID_MOD_ID/ID_DAEMON_BIN/ID_PTRACER_BIN/ID_LIB_NAME"

# INFO: Every ABI passes the bitness checks before any file-existence check,
#         so the diagnostic names the root cause: a bad ABI set is reported
#         even when its build outputs are missing too.
SEEN_BITS=""
for abi in "${ABIS[@]}"; do
  bits="$(bits_of "$abi")"
  case " $SEEN_BITS " in
    *" $bits "*) die "two ABIs of the same bitness requested ($abi); their installed names would overwrite each other" ;;
  esac
  SEEN_BITS="$SEEN_BITS $bits"
done
case "$SEEN_BITS" in
  " 32 64" | " 64 32") ;;
  *) die "payload must cover both bitnesses (32 and 64), got:${SEEN_BITS:- none}" ;;
esac

for abi in "${ABIS[@]}"; do
  bits="$(bits_of "$abi")"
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

# INFO: Staging order follows the ABI argument order (default: arm64-v8a,
#         then armeabi-v7a — not a bitness sort); per ABI: daemon, ptracer,
#         loader. The order is fixed per invocation, so identity.props is
#         deterministic.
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
