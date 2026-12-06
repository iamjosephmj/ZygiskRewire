<div align="center">

```
██████╗ ███████╗██╗    ██╗██╗██████╗ ███████╗██████╗
██╔══██╗██╔════╝██║    ██║██║██╔══██╗██╔════╝██╔══██╗
██████╔╝█████╗  ██║ █╗ ██║██║██████╔╝█████╗  ██║  ██║
██╔══██╗██╔══╝  ██║███╗██║██║██╔══██╗██╔══╝  ██║  ██║
██║  ██║███████╗╚███╔███╔╝██║██║  ██║███████╗██████╔╝
╚═╝  ╚═╝╚══════╝ ╚══╝╚══╝ ╚═╝╚═╝  ╚═╝╚══════╝╚═════╝
```

### Zygisk, re-engineered for detection resistance. **Every build is someone else.**

[![License](https://img.shields.io/badge/license-GPL--3.0-0E76A8?style=flat-square)](LICENSE)
[![Root](https://img.shields.io/badge/root-KSU%20·%20APatch%20·%20Magisk-2E7D32?style=flat-square)](#-what-it-does)
[![Identity](https://img.shields.io/badge/identity-random%20per%20build-C62828?style=flat-square)](#-per-build-identity)
[![Runtime](https://img.shields.io/badge/runtime-exec%20from%20tmpfs-455A64?style=flat-square)](#-how-a-boot-works)
[![Mimic](https://img.shields.io/badge/mimic-system%20library-6A1B9A?style=flat-square)](#-the-system-library-mimic)
[![RELRO](https://img.shields.io/badge/relro-full-FF6F00?style=flat-square)](#-the-system-library-mimic)

[![Stars](https://img.shields.io/github/stars/iamjosephmj/ZygiskRewire?style=flat-square&color=455A64&logo=github)](https://github.com/iamjosephmj/ZygiskRewire/stargazers)
[![Forks](https://img.shields.io/github/forks/iamjosephmj/ZygiskRewire?style=flat-square&color=455A64&logo=github)](https://github.com/iamjosephmj/ZygiskRewire/network/members)
[![Issues](https://img.shields.io/github/issues/iamjosephmj/ZygiskRewire?style=flat-square&color=455A64&logo=github)](https://github.com/iamjosephmj/ZygiskRewire/issues)
[![Last commit](https://img.shields.io/github/last-commit/iamjosephmj/ZygiskRewire?style=flat-square&color=455A64)](https://github.com/iamjosephmj/ZygiskRewire/commits/main)
[![Top language](https://img.shields.io/github/languages/top/iamjosephmj/ZygiskRewire?style=flat-square&color=A8B9CC)](#)

**[What it does](#-what-it-does) · [Boot flow](#-how-a-boot-works) · [The mimic](#-the-system-library-mimic) · [Build](#%EF%B8%8F-build--install) · [Detector surface](#%EF%B8%8F-what-a-determined-detector-can-still-see)**

</div>

---

> [!IMPORTANT]
> ZygiskRewire is a stealth re-engineering of Zygisk: every build carries a
> fresh random identity, the runtime lives on tmpfs, the loader and all
> third-party module libraries present as system libraries, and the module
> zip is self-contained: the runtime payload ships inside it. Nothing about
> one install — not a name, a path, a tag, or a string — matches the next.

---

<details>
<summary><b>Table of contents</b></summary>

- [🥷 What it does](#-what-it-does)
- [🎭 Per-build identity](#-per-build-identity)
- [🥾 How a boot works](#-how-a-boot-works)
- [🧬 The system-library mimic](#-the-system-library-mimic)
- [🕵️ Manager detection, without PackageManager](#%EF%B8%8F-manager-detection-without-packagemanager)
- [🧪 The validation module](#-the-validation-module)
- [📟 The WebUI](#-the-webui)
- [🛠️ Build & install](#%EF%B8%8F-build--install)
- [⚠️ What a determined detector can still see](#%EF%B8%8F-what-a-determined-detector-can-still-see)
- [📚 Documentation](#-documentation)
- [🤝 Credits](#-credits)
- [📄 License](#-license)

</details>

---

## 🥷 What it does

Every build mints a fresh random identity — module id, daemon/ptracer binary
names, library names, socket names, SELinux type, log tags. Two builds share
nothing: an identifier, path, tag, or string from one install never matches
the next, so blocklists built from one install cannot fingerprint another.

The module zip is self-contained: it carries the entire payload — daemon,
ptracer, and loader, each under its per-build name — under `payload/`, with
`identity.props` (module id + per-file sha256). The installer extracts
`payload/` into the module dir and verifies it loudly, so a missing or
corrupted payload aborts the install. At boot, the stub stages the payload
silently from the module dir into a tmpfs runtime dir, after verifying every
file's sha256 plus the module id against `identity.props` — and refuses
silently on any mismatch (fail-safe: no injection, boot continues). No app
ships or gets installed: no app-shaped artifact lands on the device.

The module directory holds the scripts, `module.prop`, `sepolicy.rule`, the
webroot, and `payload/` — the payload persists there under its per-build
names, while everything that executes or gets mapped lives on tmpfs.

```
flash zip → boot → verify payload in the module dir (sha256 + id) → stage to tmpfs → exec monitor → ptrace init → mount transient overlay on /system/lib{,64} → inject zygote → unmount overlay
```

## 🎭 Per-build identity

One run of `make identity` mints all of it — and none of it survives to the
next build:

| Layer | What gets randomized |
|:--|:--|
| Module | id (`syscfg-<8 hex>`), `module.prop`, webroot |
| Binaries | daemon, ptracer, and loader file names |
| IPC | daemon + controller socket names, state-file name |
| Kernel | SELinux type, log tags |
| Delivery | payload file names + `identity.props` (id + per-file sha256), shipped inside the zip |
| Integrity | `misaki.sig` — a whole-module Ed25519 signature (public key embedded) ships in every release zip |

## 🥾 How a boot works

```mermaid
sequenceDiagram
    participant K as Kernel (KSU Next)
    participant S as post-fs-data.sh (stub)
    participant P as Module dir payload/ (/data/adb/modules/(id)/payload/)
    participant RT as /dev/(id)/ (tmpfs)
    participant O as overlayfs /system/lib{,64}
    participant M as Monitor (ptracer, exec'd from tmpfs)

    K->>S: run module boot script
    S->>P: read payload/identity.props (id + per-file sha256)
    S->>S: verify sha256 of every payload file in place
    S->>S: verify id= matches rendered module id
    Note over S: any mismatch → exit 0 (fail-safe: no injection)
    S->>RT: copy payload binaries into bin/, loaders into ovl/lib{,64}/ (listed files only)
    S->>RT: stage third-party libs into ovl/lib{,64}/ (neutral names); perms, labels, workdirs
    S->>M: exec bin/(ptracer) monitor (fd-backed, neutral names)
    M->>M: ptrace-seize init
    M->>O: mount -t overlay (lower=real /system/lib, upper=staged)
    M->>M: wait for zygote exec, inject loader + daemon into zygote
    Note over M: loader mapped from /system/lib64/(lib)
    M->>O: unmount once every injected zygote has consumed the overlay
```

The stub never mounts anything. The monitor mounts the transient
`/system/lib{,64}` overlays itself (`loader/src/ptracer/overlay_mount.c`)
once it has claimed init and before any zygote can start. Once injection has
started, it tears the overlay down after the last zygote has consumed it or
at most 30 s after the last injection — the 30 s bound is armed by injection
itself, so before any injection there is no deadline. The shell only stages
the uppers, perms, labels, and workdirs, so after boot settles
`/proc/mounts` shows no overlay.

After injection, every app forked from the zygote carries the loader and the
module libraries — mapped file-backed from `/system/lib64/` paths, full RELRO,
no text relocations, exec text byte-identical to the overlay files.

## 🧬 The system-library mimic

Nothing in an app's memory maps points at `/data/adb`:

```mermaid
flowchart LR
    subgraph app maps
        A["/system/lib64/lib(random).so (loader, RELRO)"]
        B["/system/lib64/ov(hash).so (PIF)"]
        C["/system/lib64/ov(hash).so (helloworld)"]
        D["...real system libs..."]
    end
    subgraph overlayfs on /system/lib64
        L["lower: real /system/lib64"]
        U["upper: tmpfs /dev/(id)/ovl/lib64"]
    end
    A --- U
    B --- U
    C --- U
```

- The **loader** library is staged and mapped file-backed from the overlay:
  no text relocations (`-Wl,-z,text`), full RELRO (`BIND_NOW`, `GNU_RELRO`
  finalized read-only by the remote loader), exec text byte-identical to the
  overlay file.
- **Third-party module libraries** are staged at boot under neutral names
  (`ov` + 8 hex of sha256(module id), with a `.ovl` marker in the module's
  zygisk dir); ksud hands the loader the overlay path and the loader maps the
  library file-backed from `/system/lib64/<neutral>.so`. Modules without a
  marker fall back to their module-dir path.
- **Denylisted apps** have the overlay detached from their namespaces: no
  loader, no module libraries, no mount entries.

## 🕵️ Manager detection, without PackageManager

The daemon never asks PackageManager who the root manager is — PM is exactly
what hidden managers hide from. Instead it resolves the manager UID purely
root-side: statting `/data/user_de/<user>/<pkg>`, reading Magisk's own
`requester` database key for the repackaged app id, or asking the KernelSU
kernel for the manager UID directly. Manager detection keeps working while
the manager is invisible to PackageManager, and no binder PM call ever
appears on the wire. Full methodology in
[`docs/METHODOLOGY.md`](docs/METHODOLOGY.md).

## 🧪 The validation module

`module-hello/` contains a complete third-party Zygisk module used to
validate the pipeline end to end: it loads in every app process, and shows an
animated **"CHECKS BYPASSED"** banner (red card, slide-down, glow pulse,
persistent until dismissed) in its two target detector apps — and nothing
anywhere else. It doubles as the starter template for writing modules against
ZygiskRewire.

## 📟 The WebUI

KernelSU manager → module → **WebUI** opens a four-page panel served straight
from the module dir — no app, no network:

- **Home** — module version, root implementation, per-bitness zygote
  injection status with semantic status dots.
- **Modules** — every third-party module the daemon is serving, per bitness.
- **Actions** — monitor state plus a live **trace log**: every specialization
  the module handles, with package name and injected module list, read from
  the runtime dir (`/dev/<id>/trace.log`, capped ring file, wiped at reboot).
  Status-only by design — start/stop stays a root-shell affair.
- **Settings** — language, dark/light/amoled/system themes, fullscreen and
  system-font toggles.

All reads go through the manager's root bridge; nothing phones home, and the
panel exists only while it is open.



## 🛠️ Build & install

**Prebuilt:** grab the signed zip from
[Releases](https://github.com/iamjosephmj/ZygiskRewire/releases/latest) —
every release zip carries a whole-module Ed25519 signature (`misaki.sig`,
public key embedded) so tampering is detectable. Verify before flashing:

```sh
sha256sum SysConfig-*-release.zip
```

**From source:**

```sh
make identity                  # mint this build's random identity
make release                   # the module zip alone, payload included, signed
```

`make identity` has to come first: `common.mk` reads `build/identity.mk` at
parse time, so it must exist before `make` starts on any real build goal.

One artifact per build: the zip carries the runtime payload, so nothing has
to be built, paired, or installed alongside it.

> [!WARNING]
> Two ZygiskRewire modules cannot coexist on one device: uninstall the old
> module before flashing a new build.

1. Flash `build/out/SysConfig-*.zip` via your manager.
2. Reboot.

> [!NOTE]
> Upgrading from an older build: its companion manager app is separate from
> the module and the installer does not remove it — uninstall it once by
> hand. No build from this one on ships or needs an app.

## ⚠️ What a determined detector can still see

Stealth is engineering, not magic. The residual surface is accepted,
recorded, and tracked in [`docs/METHODOLOGY.md`](docs/METHODOLOGY.md):

| Detector probe | What it sees |
|:--|:--|
| `TracerPid` of init | the ptrace-on-init architecture itself |
| `dl_iterate_phdr` | nothing — the loader is invisible to the solist (by design, see phase-3 spike) |
| Unknown-system-lib heuristic | opaque names; the mapping is dictionary-invertible |
| `/proc/mounts` | the transient overlay entry while boot settles (its upperdir leaks the runtime dir name); none once every injected zygote has consumed it |
| Package visibility | nothing of this module — it ships no app; only the (hidden) root manager |

## 📚 Documentation

- [`docs/METHODOLOGY.md`](docs/METHODOLOGY.md) — the full stealth
  architecture: per-build identity, zip-embedded payload delivery, tmpfs
  runtime, system-library mimic, denylist interaction, manager
  identification, and the recorded residual surface.
- [`docs/superpowers/`](docs/superpowers/) — phase specs, plans, and
  research notes from the re-engineering effort.

## 🤝 Credits

- Fork of [PerformanC/ReZygisk](https://github.com/PerformanC/ReZygisk) —
  the Zygisk implementation this project re-engineers. GPL-3.0, upstream
  authors and license credited and preserved.
- Upstream channels:
  [PerformanC Discord](https://discord.gg/uPveNfTuCJ) ·
  [ReZygisk Telegram](https://t.me/rezygisk) ·
  [@performancorg](https://t.me/performancorg) on Telegram.

## 📄 License

GPL-3.0 — inherited from upstream ReZygisk; see [LICENSE](./LICENSE).
