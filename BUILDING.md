# Building

Built on Windows (PowerShell 5.1) with one WSL2 detour for the frida-gum
devkit. The companion app is plain Android Views (no Compose), root-only,
and builds on its own with `app\gradlew.bat`.

## Get the source

```powershell
git clone https://github.com/staleroot/fkiab-zygisk.git
cd fkiab-zygisk
# init only the submodules the build needs (lsplant's test-only
# lsparself/lsprism are unreachable and not required):
git submodule update --init -- external/gumjs external/dobby external/lsplant external/xdl
git -C external/lsplant submodule update --init -- lsplant/src/main/jni/external/dex_builder
git -C external/lsplant/lsplant/src/main/jni/external/dex_builder submodule update --init -- external/parallel_hashmap
# gumjs's own build tooling (releng + meson) -- required for the devkit build:
git -C external/gumjs submodule update --init --recursive
```

## Toolchain

| Tool | Notes |
|---|---|
| Android NDK | `ANDROID_NDK_ROOT` (tested: r29) |
| Android SDK | `ANDROID_HOME` — needs **Build-Tools** (d8, apksigner) and **Platforms** (android.jar) |
| JDK 17+ | `JAVA_HOME` (tested: JDK 24) |
| CMake + Ninja | on PATH, or unpack into `tools\cmake\` / `tools\ninja\` |
| Node.js 20+ | for `scripts/` (frida-compile), npm included |
| adb + rooted device | for the debug flow |

One-time dependency fetch into `helper/libs/` (git-ignored): DexKit 2.3.0 AAR
from [luckypray/DexKit releases](https://github.com/luckypray/DexKit/releases)
(keep the `.aar`, extract it to `helper/libs/aar_extract/`), plus
`kotlin-stdlib-1.9.20.jar` and `flatbuffers-java-23.5.26.jar` from Maven
Central.

## Build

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
`out\fkiab-zygisk-v<version>.zip` — Magisk-installable, logging compiled out.
Every build runs audits and throws on violation (identity strings, log
residue, undefined symbols).

The release zip also carries the companion app: `build.ps1 -Release` consumes
the signed `app-release.apk` you exported into `app\app\release` (Android
Studio -> Build -> Generate App Bundle/APK) and bundles it as
`app/companion.apk`. It refuses unsigned or stale exports, and nothing in the
build signs — your key does.

All paths and log identity come from `config/project.conf` (device base dir,
allowlist and disabled file names, script dir names, logcat tags, companion
package) and are baked into the `.so` and both installers at build time —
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

## Unit tests

Host-runnable unit tests live in `tests/` (compiled with `g++ -std=c++20` using
`tests/stubs/`), and companion app unit tests live in `app/`:

```bash
# Native unit tests (Bash / MSYS2 / Linux):
g++ -std=c++20 -Ijni -Ijni/include -Itests/stubs tests/test_native_core.cpp jni/config.cpp -o /tmp/test_native_core && /tmp/test_native_core
g++ -std=c++20 -D__cxa_atexit=test_cxa_atexit -D__cxa_finalize=test_cxa_finalize jni/atexit.cpp tests/test_atexit.cpp -o /tmp/test_atexit && /tmp/test_atexit
g++ -std=c++20 -Ijni -Itests/stubs tests/test_sysapp.cpp jni/sysapp.cpp -o /tmp/test_sysapp && /tmp/test_sysapp
```

```powershell
# Companion app unit tests (Windows):
cd app; .\gradlew.bat testDebugUnitTest; cd ..
# Linux / macOS / CI:
# cd app && ./gradlew testDebugUnitTest
```

## Tested

Windows build host, Magisk 30.7 + Zygisk on Android 8.1 (armeabi-v7a) and
arm64 devices: both install flows end-to-end, allowlist gating, DexKit loader,
lsplant hooks, QuickJS execution, bundled + user script composition, and the
clear-except reinstall semantics (allowlist and `scripts/user` survive).
