# fkiab-zygisk

Zygisk module for scriptable in-process Java hooks: frida-gum (QuickJS) runs
compiled JavaScript inside allowlisted target apps, with DexKit 2.3.0 for
runtime class/method discovery and lsplant/Dobby for ART method hooking.

* Opt-in activation: only packages listed in the runtime allowlist are hooked.
* Two install modes with the same "clear device dir except allowlist +
  user_script.js" semantics:
  * **debug** — adb flow (`install-debug.ps1`), full logging (logcat +
    per-app `fkiab.log`)
  * **release** — Magisk zip (`build.ps1 -Release`), logging compiled out of
    the binary entirely (build audits fail if any log string survives)
* All paths come from `config/project.conf` (build-time config); nothing
  machine- or project-specific is hardcoded anywhere.

## Repository layout

```
build.ps1              build + package + audits (debug default, -Release for zip)
install-debug.ps1      adb installer for debug builds
check.ps1              tail a target app's fkiab.log (debug builds)
config/project.conf    single source of truth: device_base, allowlist
jni/                   native module source (C/C++)
scripts/               JavaScript sources + frida-compile build (npm)
helper/                helper Java -> dex, DexKit dex packaging
install.sh.in          debug on-device installer template (baked by build.ps1)
install-release.sh.in  release on-device installer template (baked as customize.sh)
external/              submodules: gumjs (staleroot/frida-gum) + dobby + lsplant
                       (staleroot forks, source changes are commits there), xdl
                       (upstream)
tools/                 build helpers (frida-gum devkit script, ps1 tool resolvers)
denylist.txt           build-time package denylist (baked into the .so)
module.prop            Magisk module metadata (id=fkiab)
```

Generated (git-ignored): `out/` — everything generated lives here (module tree,
zip, audits, `build-cmake*/`, `frida-gum-built{,-armv7}/` devkits); `scripts/out`
is **not** ignored — compiled
scripts are committed; `helper/libs/` (downloaded dependencies, see below).

## Clone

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
# build.ps1 verifies the pinned SHAs of all of the above on every build.
```

## Prerequisites

Host (Windows 10/11, PowerShell 5.1 — tested on Windows with):

| Tool | Notes |
|---|---|
| Android NDK | `ANDROID_NDK_ROOT` (tested: `android-ndk-r29`) |
| Android SDK | `ANDROID_HOME` — needs **Build-Tools** (d8) and **Platforms** (android.jar) |
| JDK 17+ | `JAVA_HOME` (tested: JDK 24), `javac`/`java` resolvable |
| CMake | on PATH, or unpack into `tools\cmake\` (tested: 3.30 bundled) — <https://cmake.org/download/> |
| Ninja | on PATH, or unpack into `tools\ninja\` (tested: 1.13.2) — <https://ninja-build.org/> |
| Node.js 20+ | for `scripts/` (tested: v26), npm included |
| adb + a rooted device | Magisk with Zygisk enabled (tested: Magisk 30.7, Android 8.1 armv7) |

WSL2 (Ubuntu, for the frida-gum devkit build once):
`ANDROID_NDK_ROOT`, `node >= 20`, `python3`, `git`, `ninja`, `pkg-config`,
`cmake` (releng/meson fetches most of the rest).

### One-time dependency fetch (`helper/libs/`, git-ignored)

```powershell
cd helper\libs
# DexKit 2.3.0 AAR -> https://github.com/luckypray/DexKit/releases (v2.3.0)
# kotlin-stdlib 1.9.20 and flatbuffers-java 23.5.26 from Maven Central
#   (org.jetbrains.kotlin:kotlin-stdlib:1.9.20,
#    com.google.flatbuffers:flatbuffers-java:23.5.26)
Copy-Item dexkit-2.3.0.aar dexkit.zip
Expand-Archive dexkit.zip -DestinationPath aar_extract
Remove-Item dexkit.zip
```

Expected layout: `helper/libs/dexkit-2.3.0.aar`,
`helper/libs/kotlin-stdlib-1.9.20.jar`,
`helper/libs/flatbuffers-java-23.5.26.jar`,
`helper/libs/aar_extract/classes.jar` (+ `aar_extract/jni/...`).

## Build

```powershell
# 1) frida-gum devkit (once per gumjs update) — WSL:
#    export ANDROID_NDK_ROOT=/path/to/android-ndk-r29
./tools/build-frida-gum-devkit.sh /mnt/<path>/fkiab-zygisk/external/gumjs android-arm64
./tools/build-frida-gum-devkit.sh /mnt/<path>/fkiab-zygisk/external/gumjs android-arm
#    -> out/frida-gum-built/ and out/frida-gum-built-armv7/
#    (override with FRIDA_GUM_DEVKIT / FRIDA_GUM_DEVKIT_ARMV7 or -GumDir*)

# 2) compile the JavaScript (once per script change):
cd scripts; npm ci; node build.js; cd ..     # or: npm run build

# 3) build the module
powershell -ExecutionPolicy Bypass -File .\build.ps1            # debug
powershell -ExecutionPolicy Bypass -File .\build.ps1 -Release   # release zip
```

Outputs:

* debug: `out\module\` (staging tree), `out\arm64-v8a.so` / `out\armeabi-v7a.so`
* release: `out\fkiab-zygisk-<version>.zip` (Magisk/KSU installable)

Both builds run audits and **throw** on violation: identity strings,
`mediaext`, `gj.log`, and (release only) any `fkiab.log`/log-call residue.
Release additionally patches known upstream fingerprints and verifies the
final `.so` with llvm-strings.

Edit `config/project.conf` for paths (`device_base`, `allowlist` file name) —
values are baked into the `.so` and both installers at build time; rebuild
after changing it.

## Install (debug flow, tested)

```powershell
# one device connected:
powershell -ExecutionPolicy Bypass -File .\install-debug.ps1
# multiple devices:
powershell -ExecutionPolicy Bypass -File .\install-debug.ps1 -Device <serial>
# automatic reboot when done:
... -Reboot
```

What it does (in order):

1. Clears `<device_base>` **except** `target_packages.txt` (allowlist) and
   `scripts/user_script.js` (kept via a keep-file outside the sweep).
2. Pushes `out\module\` to `<device_base>\data` and runs the baked
   `install.sh`: copies libs+scripts into the live dir, installs the zygisk
   module to `/data/adb/modules/fkiab`, removes stale same-name module dirs.
3. Reboot to activate (Zygisk loads the module at boot).

## Install (release flow, tested)

1. `build.ps1 -Release` → `out\fkiab-zygisk-<v>.zip`
2. On the device: Magisk app → **Modules → Install from storage** → pick the
   zip — or from a PC:
   `adb push out\fkiab-zygisk-<v>.zip /data/local/tmp/` then
   `adb shell "su -c 'magisk --install-module /data/local/tmp/fkiab-zygisk-<v>.zip'"`.
3. Reboot. The baked `customize.sh` performs the same clear-except step and
   stages libs/scripts from the zip (no `data/` staging dir is created).

## Configure

### Runtime allowlist (no rebuild needed)

```
adb shell
su -c 'vi /data/local/fkiab/target_packages.txt'   # path from config/project.conf
```

One package name per line, `#` comments. Only listed packages are activated;
anything else is skipped (`activation skipped ... not in .../target_packages.txt`).
Build-time exclusions live in `denylist.txt` (baked — edit + rebuild).

### user_script.js (raw, survives both install flows)

Place your script at `<device_base>/scripts/user_script.js`
(`/data/local/fkiab/scripts/user_script.js`). It is never overwritten by
installs (set aside and restored). Minimal example:

```js
Java.perform(function () {
    const Credit = Java.use("com.example.billing.Credit");
    Credit.add.implementation = function (n) {
        console.log("add(" + n + ") -> forced 999");
        return 999;
    };
});
```

Per-app scripts in `scripts/*.js` are compiled with frida-compile and loaded
by package name; `scripts/out/global.js` is the always-on entry (a missing
`global.js` only skips the JS script — the module itself stays active).

## Verify / logs

Debug builds:

```powershell
adb logcat -s Fkiab                      # module log channel
powershell -File .\check.ps1 -Package com.example.target   # per-app fkiab.log
```

The per-app log lands at `/data/user/0/<package>/files/fkiab.log` and shows
syscheck/allowlist decisions, DexKit loader status, hook installs and JS
output. Release builds are silent by design: no logcat lines, no
`fkiab.log` file, and no log strings in the binary.

## Rollback / disable

```powershell
# disable (kept across OTA-style reboots until removed):
adb shell "su -c 'touch /data/adb/modules/fkiab/disable'"   # then reboot
# remove:
adb shell "su -c 'rm -rf /data/adb/modules/fkiab'"          # then reboot
```

## Tested

* Windows build host: debug + release builds, both ABIs, audits green
* Magisk 30.7 + Zygisk, Android 8.1 (armv7): both install flows end-to-end
* Clear-except semantics: junk removed, allowlist + `user_script.js`
  preserved across reinstalls (debug and release)
* Runtime (debug): allowlist gating (non-listed apps skipped), two-stage
  DexKit loader on Android 8.1, lsplant hooks, frida-gum/QJS execution,
  billing service hooks (`InAppBillingService` connect + result codes),
  `user_script.js` loaded
* Runtime (release): silent (no logcat/`fkiab.log`), deployed `.so`
  identity/log-string audit clean, target app stable
