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

The module installs its own app, as root, no adb. Three pages, each keeping
its state (filter, pause, scroll anchor) when the phone rotates or the app is
recreated:

- **Scope** — toggle apps in and out of the module's reach. A change takes
  effect at the app's next launch: no reboot. Search and sort cover the
  installed list, selected apps are counted, and a row opens a bottom sheet
  with that app's header plus Force Stop / Launch.
- **Scripts** — every script, bundled or yours, grouped by ownership in one
  list: toggle it, open its details, edit it, or write your own in the
  built-in editor (find/replace, snippets, undo, unsaved-changes guard).
- **Output** — the module's log as a diagnostic console: lines grouped by
  process session, coloured severity labels, All / JS / Errors filters,
  pause and resume, copy and export. Display pauses without stopping
  collection, and a "new events" button appears when output arrives while
  you are reading history.

A configuration state is never shown as proof that a target is running: the
status panel reports what was observed, and an app that has produced no
event is shown as unverified rather than stopped.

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
scripts' `console.log` stays visible, on the app's Output page.

## What this fork changes

This tree is `Fexture69/fkiab-zygisk`, built on `staleroot/fkiab-zygisk`.
Everything below is on top of that upstream.

### Scripting (Java bridge)

- **Java exceptions reach the script.** A method, constructor, field read or
  array read that throws raises a JS `JavaException` with `javaClass`,
  `message` and `$h` (the Throwable) instead of quietly returning `null`.
  Hook bodies keep their own contract: a throw inside `.implementation` is
  logged and the original method runs.
- **`Java.array(...)` behaves like an array:** `arr.length`, `arr[i]` and
  `arr[i] = x` work for object and primitive component types, and an
  out-of-range index throws `ArrayIndexOutOfBoundsException`.
- **`obj.$super.method(...)`** calls the superclass implementation
  non-virtually, one generation at a time (`C extends B extends A` reaches
  `B`, never `A`). `.overload(...)` works there too, including
  `.implementation` and `.unhook()`.
- `sigArgs` rejects a malformed signature immediately instead of scanning
  past its end, and instance fields are reachable from the class wrapper the
  way frida exposes them.

### Native core

- Fixed a class-loading lock inversion that could deadlock the app inside a
  hooked method, a signature-parser overrun, and a hook-install race where a
  hook could fire before its backup method was published.
- `atexit` off-by-one, fail-closed `config.json` parsing (a malformed config
  no longer silently falls back to "enabled"), ABX `packages.xml` handling
  and a worker-thread fix.
- QuickJS stack limit raised, and gum startup ordering made explicit.

### Companion app

- The FKZG redesign described above (Output console, Scope package rows,
  editor document state) and the M3 palette/theme mapping it needs.
- Script names are validated before being joined into a path that a root
  shell writes or deletes, so `../` cannot escape the module tree.
- Reading a file as root is restricted to the module's own tree.
- URL launches only accept `http`/`https`, so a script's `// url:` header
  cannot reach `ACTION_VIEW` with an `intent:` or `file:` scheme.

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
