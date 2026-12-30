[![Telegram Channel](https://img.shields.io/badge/Telegram-Channel-blue.svg?logo=telegram)](https://t.me/fkiab)
[![Latest Release](https://img.shields.io/github/v/release/staleroot/fkiab-zygisk?label=Latest%20Release&color=%23ff9000)](https://github.com/staleroot/fkiab-zygisk/releases/latest)

# FKIAB Zygisk

A Zygisk module that runs Frida-style JavaScript inside the apps you pick.
No Xposed framework, no frida-server, no PC — one zip, and everything after
that happens on the phone. It is the standalone sibling of the
[FKIAB Xposed module](https://github.com/Xposed-Modules-Repo/com.fuck.iab):
the same idea of hooking and customizing in-app billing, with no Xposed
framework involved.

Only the apps you pick are ever hooked; everything else boots as if the
module were not installed.

## Companion app (FK-ZG)

The module installs its own app, as root, no adb. Three pages:

- **Scope** — toggle apps in and out of the module's reach. A change takes
  effect at the app's next launch: no reboot. A row tap also offers
  Force Stop / Launch for that app.
- **Scripts** — every script, bundled or yours, in one list: toggle it,
  edit it, or write your own in the built-in editor.
- **Log** — the module's own log, live.

## Scripts

Scripts are plain JavaScript and live on-device:

```
/data/local/fkiab/scripts/
  bundled/   shipped by the module; replaced on updates
  user/      yours; never touched by installs or updates
```

The module ships bundled scripts for a start; the Scripts page lists them
with their descriptions and Play Store links. A bundled script and a user
script for the same app both run, bundled first. The catch-all
`user_script.js` runs for every hooked app. Each folder has its own
`disabled.txt` — one script name per line — that switches individual
scripts off.

See [SCRIPTING.md](SCRIPTING.md) for the full scripting reference
(isolated execution, Java bridge API, avoiding ART self-recursion, lazy
`Il2Cpp` loading, and `billing_enabled`).

Scripts carry their metadata in a comment block at the top — the same
format the FKIAB Xposed repo uses:

```
// name: App or game name.
// url: Google Play Store link.
// author: Your name.
// description: A brief description of what the script does.
// modified-at: 26/10/2026 1:10
// version: 1
```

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

## Install

From the latest [release](https://github.com/staleroot/fkiab-zygisk/releases):

1. Flash `fkiab-zygisk-v<version>.zip` in the Magisk/KernelSU app
   (Modules -> Install from storage), then reboot.
2. The installer does the rest: installs the FK-ZG app, copies its scripts
   and libraries, and starts with an empty allowlist.
3. Open FK-ZG, pick your apps, launch them.
4. Update or remove like any Magisk module. Updating replaces the bundled
   scripts and keeps your allowlist and everything in `scripts/user/`.

Requirements: a rooted phone with Magisk or KernelSU and Zygisk enabled,
Android 8.0+, arm64-v8a or armeabi-v7a.

## Under the hood

frida-gum (QuickJS) executes the scripts in the target process, DexKit
finds obfuscated classes and methods at runtime, and lsplant + Dobby hook
ART methods — all in one stripped native library. Release builds are
silent by design: the module's own logging is compiled out, and only your
scripts' `console.log` stays visible, on the app's Log page.

## Building

Built on Windows with a WSL2 detour for the frida-gum devkit — toolchain,
steps, and verification live in [BUILDING.md](BUILDING.md).

## Telegram Channel

Join the FKIAB Telegram channel to get notified as soon as a new release
is available: [t.me/fkiab](https://t.me/fkiab)

## Disclaimer

This project is provided for educational and research purposes only. Use
it responsibly and only on applications and environments you own or have
permission to test. The authors and contributors are not responsible for
any misuse, damage, or violations caused by using this project. Please
respect developers, software licenses, and platform rules.
