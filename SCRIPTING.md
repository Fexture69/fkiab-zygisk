# Scripting Guide

fkiab-zygisk runs Frida-style JavaScript inside allowlisted apps using an embedded QuickJS runtime (`frida-gum`) paired with an LSPlant-backed Java bridge.

## Script Locations & Execution Order

On the device, scripts live under `/data/local/fkiab/scripts/`:

```
/data/local/fkiab/scripts/
  bundled/
    global.js          # Runtime bootstrap (exposes Java, SKIP, runs isolated scripts)
    il2cpp.js          # Lazy-loaded frida-il2cpp-bridge (Unity/IL2CPP targets only)
    <package>.js       # Compiled per-app scripts shipped with the module
    disabled.txt       # Optional disable list for bundled scripts
  user/
    <package>.js       # Raw JS for a specific package (never overwritten on updates)
    user_script.js     # Catch-all raw JS run for EVERY allowlisted app
    disabled.txt       # Optional disable list for user scripts
```

For an allowlisted package `<pkg>`, scripts are executed in order:

1. `bundled/global.js` — initializes the Java bridge and runs the remaining units
2. `bundled/il2cpp.js` — only if IL2CPP support is triggered (see [Lazy `Il2Cpp` Loading](#lazy-il2cpp-loading))
3. `bundled/<pkg>.js` — compiled module script for `<pkg>` (if present and enabled)
4. `user/<pkg>.js` — your per-app script for `<pkg>` (if present and enabled)
5. `user/user_script.js` — your catch-all script (if present and enabled)

A bundled script and a user script for the same package both run (bundled first, user second).

## Disabling Scripts (`disabled.txt`)

Both `bundled/` and `user/` support a `disabled.txt` file with one script name per line (basename without `.js`). Blank lines and `#` comments are ignored.

- **`bundled/disabled.txt`**:
  - `global` — switches off the QuickJS script runtime entirely (native module hooks and billing helper remain active).
  - `il2cpp` — prevents `bundled/il2cpp.js` from loading even on Unity/IL2CPP targets.
  - `<package>` — disables the bundled script for `<package>`.
- **`user/disabled.txt`**:
  - `<package>` — disables `user/<package>.js`.
  - `user_script` — disables the catch-all `user/user_script.js`.

## Header Metadata Comments

Scripts use a top comment block (first 40 lines, matching `// key: value`) that the companion app (FK-ZG) reads to display metadata and sort scripts:

```js
// name: Example App
// description: Unlocks pro features for Example App
// url: https://play.google.com/store/apps/details?id=com.example.app
// author: yourname
// modified-at: 04/12/2026 17:45
// version: 1
```

Supported keys used by the companion app:
- `// description:` — short summary shown in the Scripts list and details sheet.
- `// url:` — `http://` or `https://` link (such as a Play Store listing) opened from the details sheet.
- `// modified-at:` — timestamp (`dd/MM/yyyy HH:mm`, `yyyy-MM-dd HH:mm`, or ISO-8601 UTC such as `2026-12-04T17:45:05Z`) used for display and sorting.

## Isolated Execution (`__FKIAB_SCRIPTS`)

The native loader passes each script unit as a JSON-escaped string in `__FKIAB_SCRIPTS` (`{ il2cpp, app, user, every }`). `global.js` compiles and runs each unit independently inside its own `try / catch` via `new Function("Java", "SKIP", code)`.

Because each script runs in isolation:
- A syntax error or runtime exception in `user/<pkg>.js` or `user/user_script.js` logs under `FKIAB-JS` (for example `[user] SyntaxError: ...`) and **never** prevents `global.js`, `bundled/<pkg>.js`, or the startup `send("ready")` latch from completing.
- `Java` and `SKIP` are provided both as injected function parameters and on `globalThis`.

## Java Bridge API

### Entry Point & Class Resolution

```js
Java.perform(function () {
    const Billing = Java.use("com.example.BillingClient");
    // ...
});
```

- `Java.perform(fn)` / `Java.performNow(fn)` — runs `fn()` and returns its value (the Java bridge is initialized before scripts execute).
- `Java.available` — `true` (the bridge is present whenever a script runs).
- `Java.androidVersion` — Android release string from `android.os.Build$VERSION.RELEASE`, e.g. `"14"`.
- `Java.isMainThread()` — `true` when called on the Android main thread (`Looper.myLooper()` is `Looper.getMainLooper()`).
- `Java.ACC_PUBLIC` … `Java.ACC_SYNTHETIC` — JVM access-flag constants with the same values as frida (`0x0001` … `0x1000`).
- `Java.use(className)` — looks up `className` across the app's `ClassLoader` chain and returns a `JClass` wrapper with `$className`, `$handle`, `$new(...)`, `$methods`, and `$fields`. Methods, static fields and instance fields are resolved lazily on the wrapper.
- `Java.array(componentType, elements)` — creates a Java array (`JObj`) tagged as `<componentType>[]` for overload matching. The result is a real array wrapper: `arr.length`, `arr[i]` and `arr[i] = x` work, primitives stay numbers/booleans, and an out-of-range index throws a `JavaException` (`java.lang.ArrayIndexOutOfBoundsException`):
  ```js
  const arr = Java.array("java.lang.String", ["sku_pro", "sku_vip"]);
  arr.length;      // 2
  arr[0];          // "sku_pro"
  arr[1] = "sku_vip2";
  arr[9];          // throws JavaException (ArrayIndexOutOfBoundsException)

  const ints = Java.array("int", [1, 2, 3]);
  ints[1];         // 2 (a number, not a boxed handle)
  ```
- `Java.cast(obj, klass)` — re-tags an existing `JObj` handle in place with `klass.$className`.
- `Java.retain(obj)` — returns a new wrapper over the same object with its own JNI global ref (`obj.$clone()` does the same). Use it to keep a hook argument after the hook callback returns.
- `Java.noArgs(fn)` — mark a hook implementation as needing neither `this` nor arguments so dispatch skips argument marshalling (see [Hook body rules](#hook-body-rules)).

### Object Lifetime (`$clone` / `$dispose` / `$isSameObject`)

Every `JObj` owns one JNI global ref, released automatically when the JS wrapper is
collected. A hook argument or `this` inside `.implementation` is a `JObj` like any other,
so it is valid while the hook callback runs; keep it beyond that with `Java.retain(this)`
(or `this.$clone()`), which mints a second global ref.

- `obj.$clone()` — new wrapper with its own global ref (independent lifetime).
- `obj.$dispose()` — eagerly releases the wrapper's global ref and invalidates it
  (`obj.$getHandle()`, method and field access throw `Wrapper is disposed…`). Calling it
  twice is safe. Do not use the wrapper afterwards.
- `obj.$isSameObject(other)` — `true` when both wrappers refer to the same Java object
  (JNI `IsSameObject`); `false` for `null`, disposed, or different objects.
- `obj.$getHandle()` — the raw handle, throwing if the wrapper is disposed.

### Java Exceptions (`JavaException`)

When a Java method called from a script throws, the bridge surfaces it as a real JS
error instead of returning `null`:

```js
try {
  Klass.riskyCall();
} catch (e) {
  if (e.name === 'JavaException') {
    console.log(e.javaClass);  // e.g. 'java.lang.IllegalStateException'
    console.log(e.message);    // Throwable.getMessage()
    e.$h;                      // JObj over the Throwable, or null
  }
}
```

- `e.name` is always `'JavaException'`; `e instanceof Error` is true on device.
- `e.javaClass` is the fully-qualified Throwable class name from `getClass().getName()`.
- `e.message` is `Throwable.getMessage()` (already truncated at 1024 characters), so
  `e.javaClass + ': ' + e.message` does not duplicate the class name.
- `e.$h` is a `JObj` wrapping the Throwable (usable as an argument, e.g. to re-throw or
  log it), or `null` when no handle could be retained. It owns one global ref like any
  other `JObj`, so `e.$h.$dispose()` is safe when you are done with it.
- The same envelope covers method calls, constructor calls, field reads and array
  element reads.
- **Hook bodies are different**: a throw inside `.implementation` is caught and logged
  (`hook impl threw: …`), then the original method runs. Exceptions are not propagated
  through the hooked Java frame.

### Calling a Superclass Method (`$super`)

`obj.$super.method(...)` runs the superclass implementation non-virtually (JNI
`CallNonvirtual*MethodA`), bypassing an override on `obj`'s own class:

```js
const inst = Java.use('com.example.Child').$new();
inst.toString();          // Child's override
inst.$super.toString();   // the parent's implementation
```

- Resolution is one generation at a time: from `C extends B extends A`, `inst.$super.m()`
  on a `C` instance runs `B`'s body, never `A`'s.
- `.overload(...)` works the same way: `inst.$super.m.overload('int').call(7)`.
- A class whose superclass is `java.lang.Object` (or that reports none) throws
  `… has no superclass …`.
- Explicit form for a whole class: `Java.use('com.example.B').m.overload().callSuper(inst)`
  invokes `m` as declared on `B`'s parent. This is distinct from `callOriginal(...)`,
  which runs the *unhooked original* of the same method and only works inside a hook.

### Overloads, Hooks, and `SKIP`

- **Selecting overloads**: Use `.overload(...argTypes)` with Java type names (`"int"`, `"boolean"`, `"java.lang.String"`, `"java.lang.String[]"`, etc.). If a method has only one overload, you can assign `.implementation`, read `.implementation`, or call it directly without `.overload(...)`. With several overloads, reading or assigning `.implementation` on the bare method throws and you must pick an overload.
- **Installing a hook**: Assign a function to `.implementation` — on an overload (`Klass.method.overload(...).implementation = fn`), on a single-overload method (`Klass.method.implementation = fn`), or on an instance (`obj.method.overload(...).implementation = fn`). For every non-static method, `this` inside the callback is the receiver `JObj`; for static methods `this` is `null`.
- **Constructor hooks**: hook the constructor overload via `$new`, e.g. `Klass.$new.overload("java.lang.String").implementation = function (arg) { ... }` (or assign `.implementation` when the class has one constructor). A constructor hook is an instance hook, so `this` is the object being constructed and the declared arguments follow; `callOriginal(...)` runs the real constructor on that same object. `$init` and `$alloc` are not available in fkiab.
- **Replacing return values**: Return a primitive, string, `JObj`, or `null` from `.implementation` to override the return value without running the original method (unless `callOriginal` was called). Returning `undefined` runs the original method. `null` replaces the result with a real Java `null`.
- **Blocking a method (`SKIP`)**: Return `SKIP` from `.implementation` to skip the original method completely. No replacement value is written, so the Java caller receives `null`; for a **primitive** return type the Java caller then throws `NullPointerException` — return an explicit value (`0`, `false`, …) instead when the method returns a primitive.
- **Reverting a hook**: Assign `null` to `.implementation` (`impl = null`, the frida idiom) or call `overload.unhook()` / `Klass.method.unhook()` (reverts every overload; both return `true` when a hook was removed). Reading `.implementation` returns the installed function, or `null`.
- **Overload metadata**: `.sig` (JNI descriptor), `.methodName`, `.holder` (class wrapper), `.type` (`1` constructor, `2` static, `3` instance), `.returnType` and `.argumentTypes` (Java type names), `.unhook()`, `.call(...)`, `.callOriginal(...)`. Method groups additionally expose `.overloads` and `.unhook()`.
- **Hook install failures** throw with the native reason, e.g. `hook install failed (hook slot table full (256 slots in use)): …` or `(LSPlant hook failed)`. The hook slot table holds 256 hooks.

### Not Supported (frida API names)

These frida-java-bridge entry points are not implemented; calling them throws
`Java.<name> is not supported in the fkiab bridge` (or the `$init`/`$alloc` message
above), so a ported script fails with a reason instead of a bare `TypeError`:
`choose`, `enumerateLoadedClasses`, `enumerateLoadedClassesSync`, `enumerateClassLoaders`,
`enumerateClassLoadersSync`, `enumerateMethods`, `registerClass`, `openClassFile`,
`backtrace`, `synchronized`, `deoptimizeAll`, `deoptimizeMethod`, `deoptimizeBootImage`,
`scheduleOnMainThread`.

`Java.release` and `Java.heapDump` are not frida-java-bridge API at all (lifetime is
GC plus `$dispose`), so they are `undefined` here too rather than stubs.

### Hook body rules

1. **Never call `this.<sameMethod>(...)` inside its own hook (ART self-recursion).**

   > [!CAUTION]
   > **Never call `this.methodName(...)` (or `Klass.methodName(...)` for static methods) inside the `.implementation` of `methodName` itself.**
   > On ART, hooks swap the `ArtMethod` entry point via LSPlant. Calling `this.methodName(...)` dispatches through ART again and re-enters your own hook infinitely until the thread overflows its stack or crashes.

   Always save the `Overload` handle and invoke **`overload.callOriginal(...args)`** (for single-overload methods, `Klass.methodName.callOriginal(...args)` also works). In fkiab's `bridge.js`, `callOriginal(...args)` takes **only the method's declared parameter arguments** (`args.length` must equal the overload's parameter count) — do **not** pass `this` as a leading argument, because `this` is already preserved at slot 0 of the native hook frame (`ctx.argsPtr`). Calling a **different** method on `this` or another `JObj` (such as `this.getPackageName()`) works normally.

   ```js
   Java.perform(function () {
       const Checker = Java.use("com.example.LicenseChecker");
       const isLicensed = Checker.isLicensed.overload("java.lang.String");

       isLicensed.implementation = function (sku) {
           // BAD: recurses at the ART level until stack overflow!
           // const orig = this.isLicensed(sku);

           // GOOD: invokes the unhooked LSPlant backup (`this` is implicit)
           const orig = isLicensed.callOriginal(sku);
           console.log("isLicensed(" + sku + ") original=" + orig);
           return true;
       };
   });
   ```

2. **Keep hook bodies small and lean.**
   - **Prefer constant / no-args hooks**: A hook whose function takes no parameters and does not reference `this`, `arguments`, or `eval` (as well as any 0-arg static method) automatically takes the bridge's zero-marshalling fast path, skipping `argsToJson`, `JSON.parse`, and `JObj`/`Proxy` allocation on every invocation. You can also opt in explicitly with `Java.noArgs(fn)` (for example, `BillingClient.isFeatureSupported.overload("java.lang.String").implementation = Java.noArgs(() => 0);`).
   - **Concentrate heavy Java object construction**: Keep `$new(...)` calls and builder chains (`ArrayList.$new()`, `BillingResult.newBuilder()`, JSON-backed `ProductDetails.$new(...)`, etc.) in one designated hook rather than duplicating allocations across many hot callbacks.
   - **Avoid blocking work in hot hooks**: hook bodies run synchronously on the Java thread that called the method and all callbacks share one runtime lock, so keep them short and do not wait or sleep inside them.

### Field Getters and Setters

Static and instance fields both expose `.value` getters and setters:

```js
const BuildConfig = Java.use("com.example.BuildConfig");
console.log("DEBUG =", BuildConfig.DEBUG.value);
BuildConfig.DEBUG.value = true;                       // static field

const user = Java.use("com.example.User").$new();     // or a JObj from a method
console.log(user.balance.value);                      // instance field
user.balance.value = 100;                             // uses JNI Get/Set<Type>Field
```

- Each field accessor has `value` (get/set), `fieldType` (Java type name) and `holder`.
- Instance fields are read/written on an instance `JObj`. Accessing an instance field through the class wrapper throws `Cannot access an instance field without an instance`.
- **Method/field name collisions** follow frida: a method keeps its bare name and a field that shares it is exposed with a leading `_` (repeated while it still collides). A name starting with `$` also gets a `_` prefix, so a field `foo` colliding with method `foo` is `obj._foo`, and a field `$bar` is `obj._$bar`.
- Object/array fields accept a `JObj`, a JS string (for `L`-type fields, boxed as `java.lang.String`) or `null`; primitive fields accept numbers/booleans, and `char` also accepts a 1-character string. Any other value throws instead of silently writing `null`.
- Reading a field that cannot be resolved returns `null`; a pending Java exception throws `JavaException`, and a failed write throws.
- `Klass.$fields` (`{ static: Map, instance: Map }`) still holds the raw field names mapped to their JNI signatures for introspection.

## Lazy `Il2Cpp` Loading

`frida-il2cpp-bridge` is packaged separately in `bundled/il2cpp.js` so non-Unity apps do not pay its bundle parsing or memory cost.

The native loader automatically includes `bundled/il2cpp.js` when **either**:
1. Any active script (`app`, `user`, or `user_script.js`) references `Il2Cpp` or `libil2cpp.so`, **or**
2. `libil2cpp.so` is already present in `/proc/self/maps`.

For Unity games that `dlopen` `libil2cpp.so` after app startup, wait for it with `Process.attachModuleObserver` and then call `Il2Cpp.perform(...)`:

```js
const observer = Process.attachModuleObserver({
    onAdded(module) {
        if (module.name === "libil2cpp.so") {
            setImmediate(() => {
                observer.detach();
                Il2Cpp.perform(() => {
                    // Use Il2Cpp.domain, Il2Cpp.corlib, etc.
                });
            });
        }
    }
});
```

Add `il2cpp` to `/data/local/fkiab/scripts/bundled/disabled.txt` to opt out completely.

## `billing_enabled` Config Option

By default, fkiab-zygisk initializes its built-in Java billing helper (`qzx.hlp.IabModule`) for allowlisted apps (`billing_enabled = true`). If you only want to run JS scripts on a target without activating the billing helper, you can disable it in either config mode under `/data/local/fkiab/`:

- **Simple config (global flag file)**: create `/data/local/fkiab/billing_enabled` containing `0`, `false`, `no`, or `off` on the first line (case-insensitive).
- **Advanced config (`/data/local/fkiab/config.json`)**: set `"billing_enabled": false` on the target object:

```json
{
  "targets": [
    {
      "app_name": "com.example.app",
      "enabled": true,
      "kernel_assisted_evasion": true,
      "start_up_delay_ms": 0,
      "billing_enabled": false,
      "injected_libraries": []
    }
  ]
}
```

> [!NOTE]
> When `/data/local/fkiab/config.json` exists, config loading is fail-closed: invalid JSON or targets omitted from `targets` will not activate.
