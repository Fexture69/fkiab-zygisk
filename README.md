[![Telegram Channel](https://img.shields.io/badge/Telegram-Channel-blue.svg?logo=telegram)](https://t.me/fkiab)
[![Latest Release](https://img.shields.io/github/v/release/staleroot/fkiab-zygisk?label=Latest%20Release&color=%23ff9000)](https://github.com/staleroot/fkiab-zygisk/releases/latest)

# FKIAB Zygisk

Some apps now look for Xposed modules and react differently when they find
one. This module offers the same billing toolkit through Zygisk alone: one
`.so` in the app's address space, no framework loaded, nothing to find.

A Zygisk module that runs Frida-style JavaScript inside the apps you pick:
frida-gum (QuickJS) executes compiled scripts in the target process, DexKit
finds obfuscated classes and methods at runtime, and lsplant + Dobby hook ART
methods. It is the standalone sibling of the
[FKIAB Xposed module](https://github.com/Xposed-Modules-Repo/com.fuck.iab) --
the same idea of hooking and customizing in-app billing, with no Xposed
framework involved.

Only allowlisted packages are ever hooked; everything else boots as if the
module were not installed.

## Features

- Zygisk only -- no Xposed / LSPlant framework needed.
- Opt-in scope: an app is hooked only while listed in the allowlist. The FK-ZG
  app toggles it per app, and the change takes effect at the next app launch
  -- no reboot, no reinstall.
- Scripts are plain JavaScript (frida-compile, QuickJS). Bundled scripts ship
  in the module; your own scripts live on-device in `scripts/user/` and are
  never touched by installs. A bundled script and a user script for the same
  package both run, bundled first; a catch-all `user_script.js` runs for every
  hooked app.
- DexKit 2.3.0 runtime discovery, lsplant + Dobby ART hooking, frida-gum
  QuickJS -- all in one stripped `.so`.
- Release builds are silent by design: logging is compiled out of the binary
  (the build fails if a log string leaks) and upstream identity strings are
  patched out of the `.so`. Script `console.log` output still flows, and the
  FK-ZG app shows it on its Log page.
- The companion app is installed and updated by the module itself -- on-device,
  as root, no adb and no PC.

## Scripts

On-device layout (`/data/local/fkiab` by default):

```
scripts/
  bundled/        shipped by the module: global.js (entry), per-package
                  scripts, disabled.txt
  user/           yours: <package>.js, the catch-all user_script.js,
                  disabled.txt
```

Each directory has its own `disabled.txt` (one script name per line, without
the `.js`, `#` starts a comment) that switches individual scripts off. The
kill switch is the bundled entry: no `bundled/global.js`, or `global` listed in
`bundled/disabled.txt`, skips the JS layer entirely -- the module and its
built-in hooks stay active.

Scripts carry their metadata in a comment block at the top -- the same format
the FKIAB Xposed repo uses:

```
// name: App or game name.
// url: Google Play Store link.
// author: Your name.
// description: A brief description of what the script does.
// modified-at: 26/10/2026 1:10
// version: 1
```

The companion app reads that block to fill a script's sheet (description and
link button).

Bundled scripts:

- `com.kiloo.subwaysurf` -- [Subway Surfers](https://play.google.com/store/apps/details?id=com.kiloo.subwaysurf):
  waits for `libil2cpp.so` and hooks the Unity/il2cpp entry points.
- `in.krosbits.musicolet` -- [Musicolet](https://play.google.com/store/apps/details?id=in.krosbits.musicolet):
  hooks the native pro checks.

Minimal user script (raw JS, runs inside the hooked app):

```js
Java.perform(function () {
    const Credit = Java.use("com.example.billing.Credit");
    Credit.add.implementation = function (n) {
        console.log("add(" + n + ") -> forced 999");
        return 999;
    };
});
```

## Companion app (FK-ZG)

Package `com.fkiab.zygisk`, plain Android Views (no Compose), root required.
Three pages:

- **Scope** -- every app with a launcher entry, plus allowlisted-but-uninstalled
  ones; a chip toggles a package in and out of the allowlist.
- **Scripts** -- every script file in `bundled` and `user`; toggling edits that
  directory's `disabled.txt`, editing writes a script into `scripts/user/`.
- **Log** -- the module's own logcat stream (`su logcat`), live, autoscrolling.

## Install

From the latest [release](https://github.com/staleroot/fkiab-zygisk/releases):

1. Flash `fkiab-zygisk-v<version>.zip` in the Magisk/KernelSU app
   (Modules -> Install from storage), then reboot.
2. The module's installer does the rest: it installs the FK-ZG companion app,
   copies its scripts and libraries to `/data/local/fkiab`, and creates an
   empty allowlist.
3. Open FK-ZG: pick target apps on the Scope page, turn scripts on, launch the
   app.
4. Disable or remove like any Magisk module (module list + reboot).

Reinstalling the module replaces the bundled scripts and keeps your allowlist
and everything in `scripts/user/`.

## Building

Built on Windows (PowerShell 5.1) with one WSL2 detour for the frida-gum
devkit. Device: rooted, Magisk (or KernelSU) with Zygisk, Android 8.0+
(arm64-v8a and armeabi-v7a builds).

```powershell
git clone git@github.com:staleroot/fkiab-zygisk.git
cd fkiab-zygisk
# init only the submodules the build needs (lsplant's test-only
# lsparself/lsprism are unreachable and not required):
git submodule update --init -- external/gumjs external/dobby external/lsplant external/xdl
git -C external/lsplant submodule update --init -- lsplant/src/main/jni/external/dex_builder
git -C external/lsplant/lsplant/src/main/jni/external/dex_builder submodule update --init -- external/parallel_hashmap
# gumjs's own build tooling (releng + meson) -- required for the devkit build:
git -C external/gumjs submodule update --init --recursive
```

| Tool | Notes |
|---|---|
| Android NDK | `ANDROID_NDK_ROOT` (tested: r29) |
| Android SDK | `ANDROID_HOME` -- needs **Build-Tools** (d8, apksigner) and **Platforms** (android.jar) |
| JDK 17+ | `JAVA_HOME` (tested: JDK 24) |
| CMake + Ninja | on PATH, or unpack into `tools\cmake\` / `tools\ninja\` |
| Node.js 20+ | for `scripts/` (frida-compile), npm included |
| adb + rooted device | for the debug flow |

One-time dependency fetch into `helper/libs/` (git-ignored): DexKit 2.3.0 AAR
from [luckypray/DexKit releases](https://github.com/luckypray/DexKit/releases)
(keep the `.aar`, extract it to `helper/libs/aar_extract/`), plus
`kotlin-stdlib-1.9.20.jar` and `flatbuffers-java-23.5.26.jar` from Maven
Central.

```powershell
# 1) frida-gum devkit (once per gumjs update) -- in WSL:
./tools/build-frida-gum-devkit.sh /mnt/<path>/fkiab-zygisk/external/gumjs android-arm64
./tools/build-frida-gum-devkit.sh /mnt/<path>/fkiab-zygisk/external/gumjs android-arm

# 2) compile the JavaScript (once per script change):
cd scripts; npm ci; node build.js; cd ..

# 3) build the module:
powershell -ExecutionPolicy Bypass -File .\build.ps1            # debug
powershell -ExecutionPolicy Bypass -File .\build.ps1 -Release   # release zip
```

Debug builds stage the module tree in `out\module\` and you push it with
`install-debug.ps1` (adb); full logging (logcat + a per-app log file,
`check.ps1` tails it). Release builds produce
`out\fkiab-zygisk-v<version>.zip` -- Magisk-installable, logging compiled out.
Every build runs audits and throws on violation (identity strings, log
residue, undefined symbols).

The release zip also carries the companion app: `build.ps1 -Release` consumes
the signed `app-release.apk` you exported into `app\app\release` (Android
Studio -> Build -> Generate App Bundle/APK; the app itself builds with
`app\gradlew.bat`) and bundles it as `app/companion.apk`. It refuses unsigned
or stale exports, and nothing in the build signs -- your key does.

All paths and log identity come from `config/project.conf` (device base dir,
allowlist and disabled file names, script dir names, logcat tags, companion
package) and are baked into the `.so` and both installers at build time --
rebuild after editing it.

## Verify

```powershell
adb logcat -v tag -s FKIAB-ZYGISK:V FKIAB-JS:V    # module + script console
powershell -File .\check.ps1 -Package <package>   # per-app debug log (debug builds)
powershell -File .\check.ps1 -Package <package> -Log   # tags, works for release too
```

Debug builds log under `FKIAB-ZYGISK` (loader, allowlist decisions, hooks) and
`FKIAB-JS` (script console output), and write
`<app data dir>/files/fkiab-zygisk.log`. Release builds log nothing native by
design; only script console output stays visible.

## Tested

Windows build host, Magisk 30.7 + Zygisk on Android 8.1 (armeabi-v7a) and
arm64 devices: both install flows end-to-end, allowlist gating, DexKit loader,
lsplant hooks, QuickJS execution, bundled + user script composition, and the
clear-except reinstall semantics (allowlist and `scripts/user` survive).

## Telegram Channel

Join the FKIAB Telegram channel to get notified as soon as a new release is
available: [t.me/fkiab](https://t.me/fkiab)

## Disclaimer

This project is provided for educational and research purposes only. Use it
responsibly and only on applications and environments you own or have
permission to test. The authors and contributors are not responsible for any
misuse, damage, or violations caused by using this project. Please respect
developers, software licenses, and platform rules.
