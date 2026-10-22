'use strict';

// =====================================================================
// Light Java bridge for the fkiab-zygisk module.
// Talks to the jb_* native exports (java_bridge/js_api) via
// NativeFunction, and installs hooks with NativeCallback pointers
// handed to LSPlant through JB_hookMethodJs.
//
// Handles: every Java object crossing into JS is a fresh tracked JNI
// global ref represented as a NativePointer, wrapped in a JObj with
// Script.bindWeak auto-release. JSON wire format:
//   primitives -> numbers/booleans, Strings -> strings,
//   other objects -> {"$h":"0x..."}.
// =====================================================================

function exp(name) {
    // Prefer the native-injected address table (zygisk modules are not
    // visible to Process.enumerateModules).
    if (typeof __JB_ADDR === 'object' && __JB_ADDR !== null) {
        const map = {
            jb_freeStr: 'freeStr', jb_findClass: 'findClass',
            jb_methodsJson: 'methodsJson', jb_fieldsJson: 'fieldsJson',
            jb_hookMethodJs: 'hookMethodJs', jb_hookConstructorJs: 'hookConstructorJs',
            jb_unhook: 'unhook', jb_argsToJson: 'argsToJson',
            jb_setArgJson: 'setArgJson', jb_callOriginalJson: 'callOriginalJson',
            jb_boxJson: 'boxJson', jb_callStaticJson: 'callStaticJson',
            jb_callVirtualJson: 'callVirtualJson', jb_newObjectJson: 'newObjectJson',
            jb_getFieldJson: 'getFieldJson', jb_setFieldJson: 'setFieldJson',
            jb_getStaticFieldJson: 'getStaticFieldJson',
            jb_setStaticFieldJson: 'setStaticFieldJson',
            jb_newArrayJson: 'newArrayJson',
            jb_release: 'release', jb_sigOf: 'sigOf',
        };
        const k = map[name];
        if (k && __JB_ADDR[k]) return ptr(__JB_ADDR[k]);
    }
    if (typeof Module !== 'undefined' && typeof Module.getGlobalExportByName === 'function') {
        try {
            const g = Module.getGlobalExportByName(name);
            if (g && !g.isNull()) return g;
        } catch (e) { /* fall through */ }
    }
    const mods = Process.enumerateModules();
    for (let i = 0; i < mods.length; i++) {
        try {
            const p = mods[i].findExportByName(name);
            if (p && !p.isNull()) return p;
        } catch (e) { /* skip module */ }
    }
    throw new Error('missing export ' + name);
}

const N = {
    freeStr:    new NativeFunction(exp('jb_freeStr'), 'void', ['pointer']),
    findClass:  new NativeFunction(exp('jb_findClass'), 'pointer', ['pointer']),
    methodsJson:new NativeFunction(exp('jb_methodsJson'), 'pointer', ['pointer']),
    fieldsJson: new NativeFunction(exp('jb_fieldsJson'), 'pointer', ['pointer']),
    hookMethod: new NativeFunction(exp('jb_hookMethodJs'), 'int', ['pointer','pointer','pointer','pointer']),
    hookCtor:   new NativeFunction(exp('jb_hookConstructorJs'), 'int', ['pointer','pointer','pointer']),
    unhook:     new NativeFunction(exp('jb_unhook'), 'int', ['int']),
    argsToJson: new NativeFunction(exp('jb_argsToJson'), 'pointer', ['int','pointer']),
    setArgJson: new NativeFunction(exp('jb_setArgJson'), 'int', ['int','pointer','int','char','pointer']),
    callOrigJson: new NativeFunction(exp('jb_callOriginalJson'), 'pointer', ['int','pointer']),
    boxJson:    new NativeFunction(exp('jb_boxJson'), 'pointer', ['char','pointer']),
    callStaticJson: new NativeFunction(exp('jb_callStaticJson'), 'pointer', ['pointer','pointer','pointer','pointer']),
    callVirtualJson: new NativeFunction(exp('jb_callVirtualJson'), 'pointer', ['pointer','pointer','pointer','pointer']),
    newObjectJson: new NativeFunction(exp('jb_newObjectJson'), 'pointer', ['pointer','pointer','pointer']),
    getFieldJson: new NativeFunction(exp('jb_getFieldJson'), 'pointer', ['pointer','pointer','pointer']),
    setFieldJson: new NativeFunction(exp('jb_setFieldJson'), 'int', ['pointer','pointer','pointer','pointer']),
    getStaticFieldJson: new NativeFunction(exp('jb_getStaticFieldJson'), 'pointer', ['pointer','pointer','pointer']),
    setStaticFieldJson: new NativeFunction(exp('jb_setStaticFieldJson'), 'int', ['pointer','pointer','pointer','pointer']),
    newArrayJson: new NativeFunction(exp('jb_newArrayJson'), 'pointer', ['pointer','pointer']),
    release:    new NativeFunction(exp('jb_release'), 'void', ['pointer']),
};

function utf8(s) { return Memory.allocUtf8String(String(s)); }
function takeStr(p) {
    if (p.isNull()) return null;
    const s = p.readCString();
    N.freeStr(p);
    return s;
}
function jstr(s) { return JSON.parse(takeStr(s) || 'null'); }

// ---- JNI signature helpers ----
const PRIM = {
    int:'I', boolean:'Z', long:'J', float:'F', double:'D',
    short:'S', byte:'B', char:'C', void:'V',
};
function toSig(t) {
    if (PRIM[t]) return PRIM[t];
    if (t.endsWith('[]')) return '[' + toSig(t.slice(0, -2));
    return 'L' + t.replace(/\./g, '/') + ';';
}
function sigArgs(sig) {
    const out = [];
    let i = 1;
    while (sig[i] !== ')') {
        let start = i;
        if (sig[i] === '[') i++;
        if (sig[i] === 'L') { while (sig[i] !== ';') i++; i++; }
        else i++;
        out.push(sig.slice(start, i));
    }
    return out;
}
function sigRet(sig) { return sig.slice(sig.lastIndexOf(')') + 1); }
function jniTypeToUser(t) {
    for (const k in PRIM) if (PRIM[k] === t) return k;
    if (t.startsWith('[')) return jniTypeToUser(t.slice(1)) + '[]';
    if (t.startsWith('L') && t.endsWith(';')) return t.slice(1, -1).replace(/\//g, '.');
    return t;
}

// ---- JObj wrapper ----
const NULL_HANDLE = ptr(0);

class JObj {
    constructor(handle, className) {
        this._h = handle;
        this._cls = className || null;
        const self = this;
        Script.bindWeak(this, function () {
            if (!self._h.isNull()) N.release(self._h);
        });
        // Instance-method forwarding (frida-java-bridge style): returned
        // objects are proxies so `results.size()` / `md.getClassName()` work.
        return new Proxy(this, {
            get(target, prop) {
                if (typeof prop !== 'string') return target[prop];
                if (Object.prototype.hasOwnProperty.call(target, prop)) return target[prop];
                if (prop in target) {
                    const v = target[prop];
                    return typeof v === 'function' ? v.bind(target) : v;
                }
                if (target._cls) {
                    try {
                        const m = makeInstMethod(target, prop);
                        if (m) return m;
                    } catch (e) { /* not resolvable */ }
                }
                return undefined;
            },
        });
    }
    get handle() { return this._h; }
    isNull() { return this._h.isNull(); }
    toJSON() { return { $h: this._h.toString() }; }
    toString() { return this._cls ? (this._cls + '@' + this._h) : ('obj@' + this._h); }
}

// Callable method group bound to a JObj instance: `jobj.method(args)` and
// `jobj.method.overload(...)(args)`. Returns undefined if the wrapped class
// does not declare/inherit a method with that name.
function makeInstMethod(jobj, name) {
    const clsName = jobj._cls;
    const methods = loadMethods(clsName);
    let found = false;
    for (const m of methods) {
        if (m.name === name) { found = true; break; }
    }
    if (!found) return undefined;
    const mg = new MethodGroup(findClassHandle(clsName), clsName, name, false);
    const fn = function () {
        const args = Array.prototype.slice.call(arguments);
        return mg.call.apply(mg, [jobj].concat(args));
    };
    fn.overload = function () {
        const ov = mg.overload.apply(mg, arguments);
        const inst = jobj;
        return {
            sig: ov._sig,
            call: function () {
                return ov.call.apply(ov, [inst].concat(Array.prototype.slice.call(arguments)));
            },
            callOriginal: function () {
                return ov.callOriginal.apply(ov, arguments);
            },
            get implementation() { return ov.implementation; },
            set implementation(f) { ov.implementation = f; },
        };
    };
    return fn;
}

function wrapHandle(h, className) {
    if (!h || h.isNull()) return null;
    return new JObj(ptr(h), className);
}

// A parsed JSON value -> JS value (JObj for handles).
function unwrap(v, className) {
    if (v === null || v === undefined) return null;
    if (typeof v === 'object' && v.$h) return new JObj(ptr(v.$h), className);
    return v;
}

// A JS value -> JSON for jb_boxJson / call args (per expected JNI type).
function boxArgFor(v, jniType) {
    if (v === null || v === undefined) return 'null';
    if (v instanceof JObj) return JSON.stringify({ $h: v._h.toString() });
    if (typeof v === 'boolean' || typeof v === 'number') return JSON.stringify(v);
    if (typeof v === 'string') {
        // For L-type: native turns a JSON string into java.lang.String.
        // For C-type (char): pass char code.
        if (jniType === 'C') return JSON.stringify(v.charCodeAt(0));
        return JSON.stringify(v);
    }
    if (v._h) return JSON.stringify({ $h: v._h.toString() });
    return 'null';
}

// ---- Argument-type dispatch (frida-java-bridge style) ----
// Direct calls pick an overload by argument types instead of requiring
// .overload() everywhere. match level: 1 = exact, -1 = possibly compatible
// object (class hierarchy not modeled in JS), 0 = incompatible.
function argMatchLevel(jt, v) {
    if (jt === 'V') return 0;
    if (jt === 'C') {
        if (typeof v === 'number') return 1;
        if (typeof v === 'string' && v.length === 1) return 1;
        if (v instanceof JObj) return -1;
        return 0;
    }
    if (jt === 'I' || jt === 'J' || jt === 'F' || jt === 'D' ||
        jt === 'B' || jt === 'S' || jt === 'Z') {
        if (typeof v === 'number' || typeof v === 'boolean') return 1;
        if (v instanceof JObj) return -1;  // boxed Number/Boolean
        return 0;
    }
    // object / array parameter
    const userType = jniTypeToUser(jt);
    if (v === null || v === undefined) return 1;
    if (typeof v === 'string') return userType === 'java.lang.String' ? 1 : -1;
    if (v instanceof JObj) return (v._cls === userType) ? 1 : -1;
    if (typeof v === 'object' && v.$h) return -1;
    return 0;
}

function sigMatchLevel(sig, args) {
    const types = sigArgs(sig);
    if (types.length !== args.length) return 0;
    let level = 1;
    for (let i = 0; i < types.length; i++) {
        const m = argMatchLevel(types[i], args[i]);
        if (m === 0) return 0;
        if (m < 0) level = -1;
    }
    return level;
}

// ---- Callback context stack (for callOriginal during a hook) ----
const cbStack = [];

// Return SKIP from an implementation to block the original entirely
// (void-safe: the Java caller receives null instead of a re-run original).
export const SKIP = Object.freeze({ __hook_skip: true });

// Active NativeCallbacks, keyed by hookId â€” kept strongly referenced so
// the QJS runtime never frees the C trampoline while LSPlant points at it.
const activeHooks = new Map();

// ---- Class cache ----
const classCache = new Map();
const methodsCache = new Map();
const fieldsCache = new Map();

function loadMethods(dotName) {
    if (!methodsCache.has(dotName)) {
        methodsCache.set(dotName, jstr(N.methodsJson(utf8(dotName))));
    }
    return methodsCache.get(dotName);
}
function loadFields(dotName) {
    if (!fieldsCache.has(dotName)) {
        fieldsCache.set(dotName, jstr(N.fieldsJson(utf8(dotName))));
    }
    return fieldsCache.get(dotName);
}

function findClassHandle(dotName) {
    if (!classCache.has(dotName)) {
        const h = N.findClass(utf8(dotName));
        if (h.isNull()) throw new Error('class not found: ' + dotName);
        classCache.set(dotName, h);
    }
    return classCache.get(dotName);
}

// =====================================================================
// Overload: one (class, name, sig) binding
// =====================================================================
class Overload {
    constructor(clsHandle, dotName, name, sig, isStatic, isCtor) {
        this._cls = clsHandle;
        this._clsName = dotName;
        this._name = name;
        this._sig = sig;
        this._static = isStatic;
        this._ctor = !!isCtor;
        this._hookId = -1;
        this._cb = null;
    }
    get sig() { return this._sig; }
    get returnType() { return jniTypeToUser(sigRet(this._sig)); }

    // --- static call ---
    callStatic() {
        const args = Array.prototype.slice.call(arguments);
        const types = sigArgs(this._sig);
        if (args.length !== types.length)
            throw new Error('callStatic arity: expected ' + types.length);
        const arr = args.map((a, i) => boxArgFor(a, types[i]));
        const r = jstr(N.callStaticJson(this._cls, utf8(this._name), utf8(this._sig),
                                        utf8('[' + arr.join(',') + ']')));
        return unwrap(r, sigRet(this._sig).startsWith('L')
            ? jniTypeToUser(sigRet(this._sig)) : null);
    }

    // --- instance call ---
    call(inst) {
        const args = Array.prototype.slice.call(arguments, 1);
        const obj = (inst instanceof JObj) ? inst._h
                  : (inst && inst._h) ? inst._h : ptr(inst);
        const types = sigArgs(this._sig);
        if (args.length !== types.length)
            throw new Error('call arity: expected ' + types.length);
        const arr = args.map((a, i) => boxArgFor(a, types[i]));
        const r = jstr(N.callVirtualJson(obj, utf8(this._name), utf8(this._sig),
                                        utf8('[' + arr.join(',') + ']')));
        return unwrap(r, sigRet(this._sig).startsWith('L')
            ? jniTypeToUser(sigRet(this._sig)) : null);
    }

    // --- constructor invoke ---
    invoke() {
        const args = Array.prototype.slice.call(arguments);
        const types = sigArgs(this._sig);
        if (args.length !== types.length)
            throw new Error('invoke arity: expected ' + types.length);
        const arr = args.map((a, i) => boxArgFor(a, types[i]));
        const r = jstr(N.newObjectJson(this._cls, utf8(this._sig),
                                       utf8('[' + arr.join(',') + ']')));
        return unwrap(r, this._clsName);
    }

    // --- call original (only valid inside a hooked implementation) ---
    callOriginal() {
        if (cbStack.length === 0) throw new Error('callOriginal outside hook callback');
        const ctx = cbStack[cbStack.length - 1];
        const args = Array.prototype.slice.call(arguments);
        const types = sigArgs(this._sig);
        const start = this._static || this._ctor ? 0 : 1; // raw args include this at 0
        if (args.length !== types.length)
            throw new Error('callOriginal arity: expected ' + types.length);
        // Sync JS-side args back into the raw array so mutations apply.
        for (let i = 0; i < args.length; i++) {
            const jt = types[i];
            const json = boxArgFor(args[i], jt);
            N.setArgJson(ctx.hookId, ctx.argsPtr, start + i, jt.charCodeAt(0), utf8(json));
        }
        ctx.calledOriginal = true;
        const r = jstr(N.callOrigJson(ctx.hookId, ctx.argsPtr));
        return unwrap(r, sigRet(this._sig).startsWith('L')
            ? jniTypeToUser(sigRet(this._sig)) : null);
    }

    // --- install hook ---
    set implementation(fn) {
        if (typeof fn !== 'function') throw new Error('implementation must be a function');
        if (this._hookId >= 0) this.unhook();

        const self = this;
        const retT = sigRet(this._sig);
        const types = sigArgs(this._sig);

        // NativeCallback: int fn(void* thisObj, void* argsArray, void* outRetSlot)
        // return 0 = run original, 1 = replacement written to out slot.
        const cb = new NativeCallback(function (thisObj, argsPtr, outSlot) {
            let parsed;
            try {
                parsed = jstr(N.argsToJson(self._hookId, argsPtr)) || [];
            } catch (e) {
                console.log('argsToJson failed: ' + e);
                return 0;
            }
            const ctx = { hookId: self._hookId, argsPtr: argsPtr, calledOriginal: false };
            let userThis = null;
            let userArgs = parsed;
            if (!self._static && !self._ctor) {
                userThis = unwrap(parsed[0], self._clsName);
                userArgs = parsed.slice(1);
            }
            userArgs = userArgs.map(function (a, i) {
                const t = types[i];
                const cn = (t && t.startsWith('L')) ? jniTypeToUser(t) : null;
                return unwrap(a, cn);
            });

            let result;
            cbStack.push(ctx);
            try {
                result = fn.apply(userThis, userArgs);
            } catch (e) {
                console.log('hook impl threw: ' + e);
                cbStack.pop();
                // If the original already ran inside callOriginal, do NOT
                // return 0 (that would invoke the original a second time).
                return ctx.calledOriginal ? 1 : 0;
            }
            cbStack.pop();

            if (result === SKIP) return 1; // impl explicitly blocked the original
            if (retT === 'V') return ctx.calledOriginal ? 1 : 0;
            if (result === undefined) return ctx.calledOriginal ? 1 : 0;
            if (result === null) {
                // Explicit null replacement for a non-void return.
                ptr(outSlot).writePointer(ptr(0));
                return 1;
            }

            let json;
            if (result instanceof JObj || (result && result._h)) {
                json = JSON.stringify({ $h: (result._h || result).toString() });
            } else if (typeof result === 'string') {
                json = JSON.stringify(result);
            } else if (typeof result === 'number' || typeof result === 'boolean') {
                json = JSON.stringify(result);
            } else {
                console.log('unsupported return value, running original');
                return ctx.calledOriginal ? 1 : 0;
            }
            const boxed = N.boxJson(retT.charCodeAt(0), utf8(json));
            if (boxed.isNull()) return ctx.calledOriginal ? 1 : 0;
            ptr(outSlot).writePointer(boxed);
            return 1;
        }, 'int', ['pointer', 'pointer', 'pointer']);

        let id;
        if (this._ctor) {
            id = N.hookCtor(this._cls, utf8(this._sig), cb);
        } else {
            id = N.hookMethod(this._cls, utf8(this._name), utf8(this._sig), cb);
        }
        if (id < 0) {
            throw new Error('hook install failed: ' + this._clsName + '.' + this._name + this._sig);
        }
        this._hookId = id;
        this._cb = cb;
        activeHooks.set(id, this);
        console.log('hooked[' + id + '] ' + this._clsName + '.' +
            (this._ctor ? '<init>' : this._name) + this._sig);
    }

    unhook() {
        if (this._hookId < 0) return false;
        const ok = N.unhook(this._hookId) !== 0;
        activeHooks.delete(this._hookId);
        this._hookId = -1;
        this._cb = null;
        return ok;
    }
}

// =====================================================================
// MethodGroup: all overloads of one method name on a class
// =====================================================================
class MethodGroup {
    constructor(clsHandle, dotName, name, isCtor) {
        this._cls = clsHandle;
        this._clsName = dotName;
        this._name = name;
        this._ctor = !!isCtor;
        this._overloads = null;
    }
    _ensure() {
        if (this._overloads) return this._overloads;
        const methods = loadMethods(this._clsName);
        const list = [];
        for (const m of methods) {
            if (this._ctor ? m.name === '<init>' : m.name === this._name) {
                list.push(new Overload(this._cls, this._clsName, m.name, m.sig,
                                       m.static, this._ctor));
            }
        }
        if (list.length === 0)
            throw new Error('no method ' + (this._ctor ? '<init>' : this._name) +
                            ' on ' + this._clsName);
        this._overloads = list;
        return list;
    }
    overload() {
        const types = Array.prototype.slice.call(arguments).map(toSig);
        const want = '(' + types.join('') + ')';
        for (const o of this._ensure()) {
            if (o.sig.startsWith(want)) return o;
        }
        throw new Error('no overload ' + this._name + want + ' on ' + this._clsName);
    }
    // Single-overload convenience: resolve directly.
    _single() {
        const list = this._ensure();
        if (list.length !== 1)
            throw new Error(this._name + ' has ' + list.length +
                            ' overloads â€” use .overload(...)');
        return list[0];
    }
    // Pick an overload by argument types: exact matches win; a single
    // possibly-compatible object match is the fallback; otherwise error.
    _pick(args) {
        const list = this._ensure();
        let lenient = null, lenientN = 0;
        for (const o of list) {
            const lvl = sigMatchLevel(o._sig, args);
            if (lvl === 1) return o;
            if (lvl < 0) { lenient = o; lenientN++; }
        }
        const hint = list.map(o => o.sig).join(' ');
        if (lenientN === 1) return lenient;
        if (lenientN === 0)
            throw new Error(this._name + ': argument types do not match any of: ' + hint);
        throw new Error(this._name + ': ambiguous argument types, use .overload(...): ' + hint);
    }
    callStatic() {
        const args = Array.prototype.slice.call(arguments);
        const ov = this._pick(args);
        return ov.callStatic.apply(ov, args);
    }
    call() {
        const args = Array.prototype.slice.call(arguments);
        const inst = args.shift();
        const ov = this._pick(args);
        return ov.call.apply(ov, [inst].concat(args));
    }
    invoke() {
        const args = Array.prototype.slice.call(arguments);
        const ov = this._pick(args);
        return ov.invoke.apply(ov, args);
    }
    get implementation() { throw new Error('use .overload(...).implementation or single-overload assignment'); }
    set implementation(fn) { this._single().implementation = fn; }
    callOriginal() { return this._single().callOriginal.apply(this._single(), arguments); }
}

// =====================================================================
// JClass wrapper (Proxy for lazy property resolution)
// =====================================================================

// Wrap a MethodGroup in a callable Proxy so class-level access matches
// frida: `Klass.method(args)` dispatches static vs instance by argument
// types, `Klass.$new(args)` constructs, `Klass.method.overload(...)()`
// resolves explicitly. Own `call/apply/bind` are shadowed by the group's
// methods so `Klass.method.call(inst)` keeps bridge semantics.
function makeCallable(mg) {
    const f = function () {
        const args = Array.prototype.slice.call(arguments);
        if (mg._ctor) return mg.invoke.apply(mg, args);
        const ov = mg._pick(args);
        if (ov._static) return ov.callStatic.apply(ov, args);
        if (args.length > 0 && args[0] instanceof JObj) return ov.call.apply(ov, args);
        throw new Error(mg._name + ': cannot call instance method without an instance');
    };
    return new Proxy(f, {
        get(t, prop) {
            if (typeof prop === 'string' && (prop in mg)) {
                const v = mg[prop];
                return typeof v === 'function' ? v.bind(mg) : v;
            }
            if (prop in t) {
                const v = t[prop];
                return typeof v === 'function' ? v.bind(t) : v;
            }
            return undefined;
        },
        set(t, prop, value) {
            if (prop === 'implementation') { mg.implementation = value; return true; }
            t[prop] = value;
            return true;
        },
    });
}

function makeJClass(dotName) {
    const clsHandle = findClassHandle(dotName);
    const methods = loadMethods(dotName);
    const fields = loadFields(dotName);
    const methodNames = new Set();
    const staticFields = new Map();
    const instFields = new Map();
    for (const m of methods) if (m.name !== '<clinit>') methodNames.add(m.name);
    for (const f of fields) {
        if (f.static) staticFields.set(f.name, f.sig);
        else instFields.set(f.name, f.sig);
    }

    const target = {
        $className: dotName,
        $handle: clsHandle,
        $new: makeCallable(new MethodGroup(clsHandle, dotName, '<init>', true)),
        $methods: Array.from(methodNames),
        $fields: { static: staticFields, instance: instFields },
    };
    return new Proxy(target, {
        get(t, prop) {
            // Own-property check only â€” `prop in t` would match JS prototype
            // names (toString/valueOf/constructor...) and return natives.
            if (Object.prototype.hasOwnProperty.call(t, prop)) return t[prop];
            if (typeof prop !== 'string') return undefined;
            if (methodNames.has(prop)) return makeCallable(new MethodGroup(clsHandle, dotName, prop, false));
            if (staticFields.has(prop)) {
                const sig = staticFields.get(prop);
                return {
                    get value() {
                        const v = jstr(N.getStaticFieldJson(clsHandle, utf8(prop), utf8(sig)));
                        return unwrap(v, sig.startsWith('L') ? jniTypeToUser(sig) : null);
                    },
                    set value(x) {
                        N.setStaticFieldJson(clsHandle, utf8(prop), utf8(sig), utf8(boxArgFor(x, sig[0])));
                    },
                };
            }
            return undefined;
        },
    });
}

export const Java = {
    _wrappers: new Map(),
    use(name) {
        if (!this._wrappers.has(name)) {
            this._wrappers.set(name, makeJClass(name));
        }
        return this._wrappers.get(name);
    },
    // Wrap an existing native handle (from JSON $h) as a JObj.
    J(handle, className) {
        return new JObj(ptr(handle), className);
    },
    // Java.array("java.lang.String", [...]) -> tracked JObj tagged
    // "java.lang.String[]" so type-dispatch matches array parameters.
    array(type, elements) {
        const json = JSON.stringify((elements || []).map(function (e) {
            if (e instanceof JObj) return { $h: e._h.toString() };
            return e;
        }));
        const h = N.newArrayJson(utf8(type), utf8(json));
        if (h.isNull()) throw new Error('Java.array failed for component ' + type);
        return new JObj(h, type + '[]');
    },
    // Re-tag an object with another class (frida-java-bridge Java.cast).
    // Mutates in place: the handle stays owned by the original JObj, so no
    // second Script.bindWeak release is registered.
    cast(obj, klass) {
        if (!obj) return obj;
        if (klass && klass.$className) obj._cls = klass.$className;
        return obj;
    },
    // The bridge is fully initialized before app scripts run.
    perform(fn) { return fn(); },
};

// Example-style loader lookup. Our bridge uses one wide loader (helper
// loader -> app loader) for every class, so a single factory serves
// everything; validate the class resolves and hand back { use }.
globalThis.findFactoryByClassName = function (className) {
    try {
        findClassHandle(className);
    } catch (e) {
        return null;
    }
    return {
        use: function (name) { return Java.use(name); },
    };
};

// App/user scripts are substituted at APP_SCRIPT_GOES_HERE / USER_SCRIPT_GOES_HERE
// markers inside the compiled global.js bundle and reference Java/SKIP as free
// identifiers. The global.js import of Java/SKIP is unused in that file, so the
// bundler tree-shakes the bindings away -- publish them as globals instead
// (bundle scope resolution falls back to globalThis).
globalThis.Java = Java;
globalThis.SKIP = SKIP;

