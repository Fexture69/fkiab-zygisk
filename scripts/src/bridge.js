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
            jb_isSameObject: 'isSameObject', jb_newGlobalRef: 'newGlobalRef',
            jb_superclassName: 'superclassName',
            jb_arrayLength: 'arrayLength', jb_arrayGetJson: 'arrayGetJson',
            jb_arraySetJson: 'arraySetJson', jb_callSuperJson: 'callSuperJson',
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
    fieldsJson: new NativeFunction(exp('jb_fieldsJson'), 'pointer', ['pointer']),    hookMethod: new NativeFunction(exp('jb_hookMethodJs'), 'int', ['pointer','pointer','pointer','pointer']),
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
    isSameObject: new NativeFunction(exp('jb_isSameObject'), 'int', ['pointer','pointer']),
    newGlobalRef: new NativeFunction(exp('jb_newGlobalRef'), 'pointer', ['pointer']),
    superclassName: new NativeFunction(exp('jb_superclassName'), 'pointer', ['pointer']),
    arrayLength: new NativeFunction(exp('jb_arrayLength'), 'int', ['pointer']),
    arrayGetJson: new NativeFunction(exp('jb_arrayGetJson'), 'pointer', ['pointer','int']),
    arraySetJson: new NativeFunction(exp('jb_arraySetJson'), 'int', ['pointer','int','pointer']),
    callSuperJson: new NativeFunction(exp('jb_callSuperJson'), 'pointer', ['pointer','pointer','pointer','pointer','pointer']),
};

// Negative returns from the native hook installers (see java_bridge.cpp).
const HOOK_ERRORS = {
    '-1': 'method not found or invalid argument',
    '-2': 'hook runtime not ready',
    '-3': 'hook slot table full (256 slots in use)',
    '-4': 'hooker callback method missing',
    '-5': 'hooker allocation failed',
    '-6': 'LSPlant hook failed',
};
function hookErrorText(code) {
    return HOOK_ERRORS[String(code)] || ('code ' + code);
}

function utf8(s) { return Memory.allocUtf8String(String(s)); }
function takeStr(p) {
    if (p.isNull()) return null;
    const s = p.readCString();
    N.freeStr(p);
    return s;
}
// Parse a native string result. A null pointer means the native side could not
// answer (not "Java returned null" -- that arrives as the JSON token `null`),
// so it is worth saying so when the bridge is being debugged rather than
// silently degrading to null and looking like a legitimate result.
let g_reportNativeNull = false;
function jstr(s) {
    const text = takeStr(s);
    if (text === null) {
        if (g_reportNativeNull) console.log('bridge: native returned a null string');
        return null;
    }
    return JSON.parse(text);
}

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
// Describe a signature (or whatever the caller passed) for an error message.
function sigLabel(sig) {
    if (typeof sig === 'string') return '"' + sig + '"';
    if (sig === null) return 'null';
    if (sig === undefined) return 'undefined';
    try { return typeof sig + ': ' + String(sig); } catch (e) { return typeof sig; }
}
// Split a JNI method signature into its parameter type descriptors.
// Every scan stays inside the string, so a truncated or malformed signature
// throws a descriptive Error instead of looping forever:
//   '([[I[[[Ljava/lang/String;J)V' -> ['[[I', '[[[Ljava/lang/String;', 'J']
export function sigArgs(sig) {
    if (typeof sig !== 'string' || sig.charAt(0) !== '(') {
        throw new Error('invalid JNI signature (expected "(<args>)<ret>"): ' + sigLabel(sig));
    }
    const n = sig.length;
    const out = [];
    let i = 1;
    for (;;) {
        if (i >= n) {
            throw new Error('invalid JNI signature (missing closing ")"): ' + sigLabel(sig));
        }
        if (sig.charAt(i) === ')') return out;
        const start = i;
        while (i < n && sig.charAt(i) === '[') i++;
        if (i >= n) {
            throw new Error('invalid JNI signature (truncated array type): ' + sigLabel(sig));
        }
        const c = sig.charAt(i);
        if (c === 'L') {
            let j = i + 1;
            while (j < n && sig.charAt(j) !== ';' && sig.charAt(j) !== ')') j++;
            if (j >= n || sig.charAt(j) === ')') {
                throw new Error('invalid JNI signature (unterminated object type): ' + sigLabel(sig));
            }
            i = j + 1;
        } else if (c === ')') {
            throw new Error('invalid JNI signature (array without component type): ' + sigLabel(sig));
        } else {
            i++;
        }
        out.push(sig.slice(start, i));
    }
}
function sigRet(sig) { return sig.slice(sig.lastIndexOf(')') + 1); }
function jniTypeToUser(t) {
    for (const k in PRIM) if (PRIM[k] === t) return k;
    if (t.startsWith('[')) return jniTypeToUser(t.slice(1)) + '[]';
    if (t.startsWith('L') && t.endsWith(';')) return t.slice(1, -1).replace(/\//g, '.');
    return t;
}
// Class tag for a JObj created from a value of JNI type `sig`: object and
// array types get their class name, primitives get null.
//
// Accepts either a JNI signature ('Lcom/example/Foo;', '[I') or an
// already-user-facing dotted name ('com.example.Foo', 'int[]'), because the
// constructor path passes the class name it was created from.
function objectClassOf(sig) {
    if (!sig) return null;
    if (sig.startsWith('L') && sig.endsWith(';')) return sig.slice(1, -1).replace(/\//g, '.');
    if (sig.startsWith('[')) return jniTypeToUser(sig);
    if (sig in PRIM) return null;
    // Anything else is a dotted class name like 'com.example.Foo' or
    // 'java.lang.String[]' (from Java.array), which is already what we want.
    return sig;
}

// A Java array index as text: digits only, no leading zero (so "01" is not
// silently index 1). Only reached when the wrapper is tagged as an array.
const ARRAY_INDEX = /^(0|[1-9]\d*)$/;
function isArrayWrapper(t) { return !!(t._cls && t._cls.endsWith('[]')); }
// ---- JObj wrapper ----
const NULL_HANDLE = ptr(0);

class JObj {
    constructor(handle, className) {
        this._h = handle;
        this._cls = className || null;
        this._disposed = false;
        this._wb = null;
        const self = this;
        const wb = Script.bindWeak(this, function () {
            if (!self._disposed && !self._h.isNull()) N.release(self._h);
        });
        this._wb = (typeof wb === 'number') ? wb : null;
        // Instance-method / field forwarding (frida-java-bridge style):
        // returned objects are proxies so `results.size()`, `md.getClassName()`
        // and `obj.field.value` work.
        return new Proxy(this, {
            get(target, prop) {
                if (typeof prop !== 'string') return target[prop];
                if (Object.prototype.hasOwnProperty.call(target, prop)) return target[prop];
                if (prop in target) {
                    const v = target[prop];
                    return typeof v === 'function' ? v.bind(target) : v;
                }
                // Numeric index on a Java array: arr[0], arr[1], ...
                // Non-array wrappers fall through to member resolution below,
                // so `obj.length` on a normal object is unaffected.
                if (ARRAY_INDEX.test(prop) && isArrayWrapper(target)) {
                    const raw = jstr(N.arrayGetJson(target.$getHandle(), parseInt(prop, 10)));
                    return unwrapResult(raw, target._cls.slice(0, -2));
                }
                if (target._cls) {
                    try {
                        const member = resolveMember(target._cls, prop);
                        if (member !== null) {
                            if (member.kind === 'field') {
                                if (member.static) {
                                    return makeFieldAccessor(null, findClassHandle(target._cls),
                                        member.name, member.sig, true);
                                }
                                return makeFieldAccessor(target, null,
                                    member.name, member.sig, false);
                            }
                            return makeInstMethod(target, member.name);
                        }
                    } catch (e) { /* not resolvable */ }
                }
                return undefined;
            },
            has(target, prop) {
                if (typeof prop !== 'string') return prop in target;
                if (prop in target) return true;
                if (ARRAY_INDEX.test(prop) && isArrayWrapper(target)) {
                    // length is only a valid getter for an array wrapper (checked above),
                    // so a throw here would be a real fault, not a normal miss.
                    return parseInt(prop, 10) < target.length;
                }
                if (!target._cls) return false;
                try { return resolveMember(target._cls, prop) !== null; } catch (e) { return false; }
            },
            set(target, prop, value) {
                // arr[0] = x on a Java array; everything else behaves as before
                // (a plain property shadow, never a Java field write).
                if (typeof prop === 'string' && ARRAY_INDEX.test(prop) &&
                    isArrayWrapper(target)) {
                    // Native infers the component type from the array itself,
                    // so pass a plain JSON value rather than a typed wire form.
                    const json = (value instanceof JObj)
                        ? JSON.stringify({ $h: value._h.toString() })
                        : JSON.stringify(value === undefined ? null : value);
                    const ok = N.arraySetJson(target.$getHandle(), parseInt(prop, 10),
                                              utf8(json));
                    if (!ok) throw new Error('cannot write array element ' + prop);
                    return true;
                }
                target[prop] = value;
                return true;
            },
        });
    }
    get handle() { return this._h; }
    isNull() { return this._h.isNull(); }
    // Length of a Java array, or throws for a non-array wrapper.
    get length() {
        if (this._disposed) throw new Error('Wrapper is disposed');
        const len = N.arrayLength(this.$getHandle());
        if (len < 0) throw new Error('not a Java array: ' + (this._cls || 'unknown'));
        return len;
    }
    $getHandle() {
        if (this._disposed) {
            throw new Error('Wrapper is disposed; call Java.retain() before keeping it out of a hook');
        }
        return this._h;
    }
    // Eagerly drop this wrapper's global ref (frida: $dispose()).
    $dispose() {
        if (this._disposed) return;
        this._disposed = true;
        if (this._wb !== null && typeof Script.unbindWeak === 'function') {
            try { Script.unbindWeak(this._wb); } catch (e) { /* already unbound */ }
        }
        this._wb = null;
        if (!this._h.isNull()) {
            N.release(this._h);
            this._h = NULL_HANDLE;
        }
    }
    // Shallow copy that owns its own global ref (frida: $clone / Java.retain).
    $clone() {
        const g = N.newGlobalRef(this.$getHandle());
        if (!g || g.isNull()) throw new Error('retain failed: NewGlobalRef returned null');
        return new JObj(ptr(g), this._cls);
    }
    $isSameObject(other) {
        if (this._disposed) return false;
        if (!other || other._h === undefined || other._h === null) return false;
        if (other._disposed) return false;
        return N.isSameObject(this._h, other._h) !== 0;
    }
    // frida: obj.$super.method(...) calls the superclass implementation
    // non-virtually. Returns a method-dispatch facade bound to this instance
    // whose methods resolve on the superclass.
    get $super() {
        if (this._disposed) throw new Error('Wrapper is disposed');
        const self = this;
        return new Proxy({}, {
            get(_t, prop) {
                if (typeof prop !== 'string') return undefined;
                const superName = superclassName(self._cls);
                if (!superName) {
                    throw new Error((self._cls || '?') + ' has no superclass');
                }
                const mg = getMethodGroup(findClassHandle(superName), superName, prop, false);
                const fn = function () {
                    return mg.callNonVirtual.apply(mg, [self].concat(Array.prototype.slice.call(arguments)));
                };
                // Same facade shape as makeInstMethod: `implementation` and
                // `unhook` must forward to the Overload, or assigning
                // `.implementation` would silently store a function and install
                // nothing.
                fn.overload = function () {
                    const ov = mg.overload.apply(mg, arguments);
                    return overloadFacade(ov, self, 'callNonVirtual');
                };
                return fn;
            },
        });
    }
    toJSON() { return { $h: this._h.toString() }; }
    toString() { return this._cls ? (this._cls + '@' + this._h) : ('obj@' + this._h); }
}

// The object `.overload(...)` hands back. Both the instance dispatcher and
// `$super` need it, so it lives in one place: `callMethod` names the Overload
// method that performs the call ('call' or 'callNonVirtual').
function overloadFacade(ov, inst, callMethod) {
    return {
        sig: ov._sig,
        call: function () {
            return ov[callMethod].apply(ov, [inst].concat(Array.prototype.slice.call(arguments)));
        },
        callOriginal: function () {
            return ov.callOriginal.apply(ov, arguments);
        },
        unhook: function () { return ov.unhook(); },
        get implementation() { return ov.implementation; },
        set implementation(f) { ov.implementation = f; },
    };
}

// Callable method group bound to a JObj instance: `jobj.method(args)` and
// `jobj.method.overload(...)(args)`. The member was already resolved by the
// caller (JObj proxy `get`); `name` is the Java-declared method name.
function makeInstMethod(jobj, name) {
    const clsName = jobj._cls;
    const mg = getMethodGroup(findClassHandle(clsName), clsName, name, false);
    const fn = function () {
        const args = Array.prototype.slice.call(arguments);
        return mg.call.apply(mg, [jobj].concat(args));
    };
    fn.overload = function () {
        return overloadFacade(mg.overload.apply(mg, arguments), jobj, 'call');
    };
    fn.unhook = function () { return mg.unhook(); };
    return fn;
}

// ---- Member resolution (frida-compatible naming) ----
// Methods are populated first and keep their own names; a field whose name
// collides with an existing member (or starts with '$') is exposed under a
// '_'-prefixed alias, repeating the prefix until unique -- the same rule as
// frida-java-bridge lib/class-model.js model_add_method/model_add_field.
// Both Java and field access use raw JNI types; only the exposed JS key is
// renamed.
const classInfoCache = new Map();

function getClassInfo(dotName) {
    let info = classInfoCache.get(dotName);
    if (info) return info;
    let methods = [];
    let fields = [];
    try { methods = loadMethods(dotName) || []; } catch (e) { methods = []; }
    try { fields = loadFields(dotName) || []; } catch (e) { fields = []; }
    const members = new Map();
    for (const m of methods) {
        if (m.name === '<clinit>' || m.name === '<init>') continue;
        const key = m.name.startsWith('$') ? '_' + m.name : m.name;
        if (!members.has(key)) members.set(key, { kind: 'method', name: m.name });
    }
    for (const f of fields) {
        let key = f.name.startsWith('$') ? '_' + f.name : f.name;
        while (members.has(key)) key = '_' + key;
        members.set(key, { kind: 'field', name: f.name, sig: f.sig, static: !!f.static });
    }
    info = { methods, fields, members, superName: null, superLoaded: false };
    classInfoCache.set(dotName, info);
    return info;
}

// Superclass dot-name (cached; "" when java.lang.Object / unresolved).
function superclassName(dotName) {
    const info = getClassInfo(dotName);
    if (info.superLoaded) return info.superName;
    info.superLoaded = true;
    info.superName = '';
    try {
        const p = N.superclassName(utf8(dotName));
        if (p && !p.isNull()) {
            const s = takeStr(p);
            if (s && s.length > 0 && s !== 'java.lang.Object') info.superName = s;
        }
    } catch (e) { /* no superclass lookup available */ }
    return info.superName;
}

// Resolve a member the way frida does: a member declared by the class itself
// wins, then inherited instance fields, then nothing. Static fields are not
// inherited (they belong to their declaring class), and methods already come
// from jb_methodsJson, which walks supers itself.
function resolveMember(dotName, prop) {
    let name = dotName;
    let guard = 0;
    while (name && guard++ < 32) {
        const info = getClassInfo(name);
        const hit = info.members.get(prop);
        if (hit !== undefined) {
            if (hit.kind === 'method' || name === dotName) return hit;
            if (!hit.static) return hit;   // inherited instance field
            // inherited static field: not visible through the subclass
        }
        name = superclassName(name);
    }
    return null;
}

// JSON encoding for a value written into a field of JNI type `sig`. Unlike
// boxArgFor(), object/array fields reject numbers/booleans loudly instead of
// letting the native side silently store null.
function fieldValueJson(v, sig) {
    if (v === null || v === undefined) return 'null';
    let handle = null;
    if (v instanceof JObj) handle = v.$getHandle();
    else if (typeof v === 'object' && v._h) handle = v._h;
    if (handle !== null) return JSON.stringify({ $h: handle.toString() });
    const t = sig[0];
    if (t === 'L' || t === '[') {
        if (typeof v === 'string' && t === 'L') return JSON.stringify(v);
        throw new TypeError('expected a JObj, string or null for field of type ' + jniTypeToUser(sig));
    }
    if (typeof v === 'string' && t === 'C') return JSON.stringify(v.charCodeAt(0));
    if (typeof v === 'number' || typeof v === 'boolean') return JSON.stringify(v);
    throw new TypeError('unsupported value for field of type ' + jniTypeToUser(sig));
}

// Field accessor object: `Klass.STATIC_FIELD.value` or `obj.field.value`.
// `holder` is the JObj for an instance field and null for a static field
// (reading an instance field through the class wrapper throws, as in frida).
function makeFieldAccessor(holder, clsHandle, name, sig, isStatic) {
    return {
        get value() {
            let v;
            if (isStatic) {
                v = jstr(N.getStaticFieldJson(clsHandle, utf8(name), utf8(sig)));
            } else {
                if (!holder) throw new Error('Cannot access an instance field without an instance');
                v = jstr(N.getFieldJson(holder.$getHandle(), utf8(name), utf8(sig)));
            }
            return unwrapResult(v, sig);
        },
        set value(x) {
            const json = fieldValueJson(x, sig);
            if (isStatic) {
                if (!N.setStaticFieldJson(clsHandle, utf8(name), utf8(sig), utf8(json)))
                    throw new Error('cannot set static field ' + name + ' (' + sig + ')');
            } else {
                if (!holder) throw new Error('Cannot access an instance field without an instance');
                if (!N.setFieldJson(holder.$getHandle(), utf8(name), utf8(sig), utf8(json)))
                    throw new Error('cannot set field ' + name + ' (' + sig + ')');
            }
        },
        get fieldType() { return jniTypeToUser(sig); },
        get holder() { return holder; },
    };
}

// A parsed JSON value -> JS value (JObj for handles).
function unwrap(v, className) {
    if (v === null || v === undefined) return null;
    if (typeof v === 'object' && v.$h) return new JObj(ptr(v.$h), className);
    return v;
}

// ---- Java exception surfacing -----------------------------------------
// The native call entry points return {"ok":true,"value":...} or
// {"ok":false,"error":{class,message,$h}}. A Java throw therefore becomes a
// real JS Error, with the Throwable still reachable as `err.$h`, so a script
// can log it, inspect it, or hand it back to Java.
class JavaException extends Error {
    constructor(info) {
        const cls = (info && info.class) || 'java.lang.Throwable';
        const msg = (info && info.message) || '';
        super(msg || cls);
        this.name = 'JavaException';
        this.javaClass = cls;
        this.$h = (info && info.$h) ? new JObj(ptr(info.$h), cls) : null;
    }
    toString() { return this.message || this.javaClass; }
}

// Unwrap one native envelope: returns the value, or throws JavaException.
// `sig` is the declared JNI return type, used to tag object handles.
function unwrapResult(raw, sig) {
    if (raw === null || raw === undefined) return null;
    if (typeof raw !== 'object' || !Object.prototype.hasOwnProperty.call(raw, 'ok')) {
        // Older native layer without the envelope: keep the old behaviour.
        return unwrap(raw, objectClassOf(sig));
    }
    if (raw.ok !== true) throw new JavaException(raw.error);
    return unwrap(raw.value, objectClassOf(sig));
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

// ---- Fast-path eligibility for hook implementations ----
// Skip argsToJson + JSON.parse + JObj/Proxy allocation when the hook body
// needs neither `this` nor any arguments.
export function canSkipArgsMarshal(fn, isStatic, isCtor, argCount) {
    if (typeof fn !== 'function') return false;
    if (fn.noArgs === true) return true;
    if (isStatic && !isCtor && argCount === 0) return true;
    if (fn.length !== 0) return false;
    const src = Function.prototype.toString.call(fn);
    if (src.indexOf('[native code]') !== -1) return false;
    if (!/^\s*(?:function(?:\s+[\w$]+)?\s*)?\(\s*\)/.test(src)) return false;
    if (/\b(?:this|arguments|eval)\b/.test(src)) return false;
    return true;
}

// ---- Callback context stack (for callOriginal during a hook) ----
const cbStack = [];

// Return SKIP from an implementation to block the original entirely
// (void-safe: the Java caller receives null instead of a re-run original).
export const SKIP = Object.freeze({ __hook_skip: true });

// Active NativeCallbacks, keyed by hookId - kept strongly referenced so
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
        this._impl = null;
    }
    get sig() { return this._sig; }
    get methodName() { return this._name; }
    get holder() { return Java.use(this._clsName); }
    get returnType() { return jniTypeToUser(sigRet(this._sig)); }
    get argumentTypes() { return sigArgs(this._sig).map(jniTypeToUser); }
    get type() { return this._ctor ? 1 : (this._static ? 2 : 3); }

    // --- static call ---
    callStatic() {
        const args = Array.prototype.slice.call(arguments);
        const types = sigArgs(this._sig);
        if (args.length !== types.length)
            throw new Error('callStatic arity: expected ' + types.length);
        const arr = args.map((a, i) => boxArgFor(a, types[i]));
        const r = jstr(N.callStaticJson(this._cls, utf8(this._name), utf8(this._sig),
                                        utf8('[' + arr.join(',') + ']')));
        return unwrapResult(r, sigRet(this._sig));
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
        return unwrapResult(r, sigRet(this._sig));
    }

    // --- non-virtual call (JNI CallNonvirtual*MethodA) ---
    // Runs the implementation of `name+sig` as resolved on `clsName`, ignoring
    // the receiver's actual class, so a subclass override is bypassed. This is
    // the primitive behind both `obj.$super.m()` and an explicit super call.
    _nonVirtual(clsName, inst, args) {
        if (!clsName) {
            throw new Error(this._clsName + ': no target class for a non-virtual ' +
                            this._name + ' call');
        }
        const obj = (inst instanceof JObj) ? inst.$getHandle()
                  : (inst && inst._h) ? inst._h : ptr(inst);
        const types = sigArgs(this._sig);
        if (args.length !== types.length)
            throw new Error('nonVirtual arity: expected ' + types.length);
        const arr = args.map((a, i) => boxArgFor(a, types[i]));
        const r = jstr(N.callSuperJson(obj, utf8(clsName), utf8(this._name),
                                       utf8(this._sig),
                                       utf8('[' + arr.join(',') + ']')));
        return unwrapResult(r, sigRet(this._sig));
    }

    // Non-virtual call against this overload's own defining class. Used by
    // JObj.$super, which resolves the method group on the superclass and then
    // calls this: a 3-level chain A->B->C must hit B's body from a C
    // instance, not A's, so the class has to be passed in rather than
    // re-derived here.
    callNonVirtual(inst) {
        return this._nonVirtual(this._clsName, inst,
                                Array.prototype.slice.call(arguments, 1));
    }

    // Non-virtual call on the superclass of this overload's holder
    // (`Java.use('C').m.overload(...).callSuper(obj, ...)`).
    callSuper(inst) {
        const superName = superclassName(this._clsName);
        if (!superName) {
            throw new Error(this._clsName + ' has no superclass to call ' + this._name +
                            ' on (or it is java.lang.Object)');
        }
        return this._nonVirtual(superName, inst,
                                Array.prototype.slice.call(arguments, 1));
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
        return unwrapResult(r, this._clsName);
    }

    // --- call original (only valid inside a hooked implementation) ---
    callOriginal() {
        if (cbStack.length === 0) throw new Error('callOriginal outside hook callback');
        const ctx = cbStack[cbStack.length - 1];
        const args = Array.prototype.slice.call(arguments);
        const types = sigArgs(this._sig);
        // Raw frame layout (LSPlant): parameter 0 is the receiver for every
        // non-static hook, constructors included, then the declared params.
        const start = this._static ? 0 : 1;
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
        return unwrapResult(r, sigRet(this._sig));
    }

    // --- hook implementation (getter returns the installed fn or null) ---
    get implementation() { return this._impl || null; }

    // --- install hook ---
    set implementation(fn) {
        if (fn === null || fn === undefined) {
            // frida idiom: impl = null reverts the hook.
            if (this._hookId >= 0) this.unhook();
            return;
        }
        if (typeof fn !== 'function') throw new Error('implementation must be a function or null');
        if (this._hookId >= 0) this.unhook();

        const self = this;
        const retT = sigRet(this._sig);
        const types = sigArgs(this._sig);
        const skipArgs = canSkipArgsMarshal(fn, this._static, this._ctor, types.length);

        // NativeCallback: int fn(void* thisObj, void* argsArray, void* outRetSlot)
        // return 0 = run original, 1 = replacement written to out slot.
        const cb = new NativeCallback(function (thisObj, argsPtr, outSlot) {
            const ctx = { hookId: self._hookId, argsPtr: argsPtr, calledOriginal: false };
            let result;
            if (skipArgs) {
                cbStack.push(ctx);
                try {
                    result = fn.call(null);
                } catch (e) {
                    console.log('hook impl threw: ' + e);
                    cbStack.pop();
                    return ctx.calledOriginal ? 1 : 0;
                }
                cbStack.pop();
            } else {
                let parsed;
                try {
                    parsed = jstr(N.argsToJson(self._hookId, argsPtr)) || [];
                } catch (e) {
                    console.log('argsToJson failed: ' + e);
                    return 0;
                }
                let userThis = null;
                let userArgs = parsed;
                // LSPlant always puts the receiver at parameter 0 for every
                // non-static hook, and `<init>` is an instance method, so a
                // constructor hook gets `this` there too (see
                // external/lsplant/lsplant/src/main/jni/lsplant.cc:42,
                // "if (!is_static) parameter_types.push_back(this object)").
                if (!self._static) {
                    userThis = unwrap(parsed[0], self._clsName);
                    userArgs = parsed.slice(1);
                }
                userArgs = userArgs.map(function (a, i) {
                    const t = types[i];
                    const cn = objectClassOf(t);
                    return unwrap(a, cn);
                });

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
            }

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
            throw new Error('hook install failed (' + hookErrorText(id) + '): ' +
                            this._clsName + '.' + this._name + this._sig);
        }
        this._hookId = id;
        this._cb = cb;
        this._impl = fn;
        activeHooks.set(id, this);
        console.log('hooked[' + id + '] ' + this._clsName + '.' +
            (this._ctor ? '<init>' : this._name) + this._sig);
    }

    unhook() {
        if (this._hookId < 0) return false;
        const id = this._hookId;
        const ok = N.unhook(id) !== 0;
        activeHooks.delete(id);
        this._hookId = -1;
        this._cb = null;
        this._impl = null;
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
                            ' overloads - use .overload(...)');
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
    // Non-virtual (superclass) dispatch: used by JObj.$super.
    callSuper() {
        const args = Array.prototype.slice.call(arguments);
        const inst = args.shift();
        const ov = this._pick(args);
        return ov.callSuper.apply(ov, [inst].concat(args));
    }
    // Non-virtual dispatch against this group's own class: JObj.$super
    // resolves the group on the superclass, so no further derivation is
    // wanted (otherwise a 3-level chain would skip a generation).
    callNonVirtual() {
        const args = Array.prototype.slice.call(arguments);
        const inst = args.shift();
        const ov = this._pick(args);
        return ov.callNonVirtual.apply(ov, [inst].concat(args));
    }
    invoke() {
        const args = Array.prototype.slice.call(arguments);
        const ov = this._pick(args);
        return ov.invoke.apply(ov, args);
    }
    get implementation() { return this._single().implementation; }
    set implementation(fn) { this._single().implementation = fn; }
    callOriginal() { return this._single().callOriginal.apply(this._single(), arguments); }
    // Revert every overload's hook (frida uses `impl = null`; both work).
    unhook() {
        let ok = false;
        for (const o of this._ensure()) {
            if (o.unhook()) ok = true;
        }
        return ok;
    }
    get overloads() { return this._ensure().slice(); }
}

// MethodGroups are memoised per (class, method name) so that hook state
// (`implementation`, `unhook()`) survives across repeated property accesses
// (`Klass.foo.implementation` then `Klass.foo.implementation = ...`).
const methodGroupCache = new Map();

function getMethodGroup(clsHandle, dotName, name, isCtor) {
    const key = dotName + '#' + (isCtor ? '<init>' : name);
    let mg = methodGroupCache.get(key);
    if (!mg) {
        mg = new MethodGroup(clsHandle, dotName, isCtor ? '<init>' : name, isCtor);
        methodGroupCache.set(key, mg);
    }
    return mg;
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
                // `implementation` is the user's function, not a method on mg:
                // binding it would break identity (`Klass.foo.impl === fn`).
                if (prop === 'implementation') return v;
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
    const info = getClassInfo(dotName);
    const methodNames = new Set();
    const staticFields = new Map();
    const instFields = new Map();
    for (const m of info.methods) if (m.name !== '<clinit>') methodNames.add(m.name);
    for (const f of info.fields) {
        if (f.static) staticFields.set(f.name, f.sig);
        else instFields.set(f.name, f.sig);
    }

    const target = {
        $className: dotName,
        $handle: clsHandle,
        $new: makeCallable(getMethodGroup(clsHandle, dotName, '<init>', true)),
        $methods: Array.from(methodNames),
        $fields: { static: staticFields, instance: instFields },
    };
    return new Proxy(target, {
        get(t, prop) {
            // Own-property check only - `prop in t` would match JS prototype
            // names (toString/valueOf/constructor...) and return natives.
            if (Object.prototype.hasOwnProperty.call(t, prop)) return t[prop];
            if (typeof prop !== 'string') return undefined;
            if (prop === '$alloc' || prop === '$init') {
                throw new Error('Java ' + prop + ' is not supported in the fkiab bridge; ' +
                                'hook constructors with $new.overload(...).implementation');
            }            let member = null;
            try { member = resolveMember(dotName, prop); } catch (e) { member = null; }
            if (member === null) return undefined;
            if (member.kind === 'method') {
                return makeCallable(getMethodGroup(clsHandle, dotName, member.name, false));
            }
            if (member.static) {
                return makeFieldAccessor(null, clsHandle, member.name, member.sig, true);
            }
            // Instance field looked up on the class wrapper: frida returns a
            // Field whose value access throws until you use an instance.
            return makeFieldAccessor(null, clsHandle, member.name, member.sig, false);
        },
        has(t, prop) {
            if (typeof prop !== 'string') return prop in t;
            if (Object.prototype.hasOwnProperty.call(t, prop)) return true;
            try { return resolveMember(dotName, prop) !== null; } catch (e) { return false; }
        },
    });
}

let androidVersionCache;

export const Java = {
    _wrappers: new Map(),
    // frida feature-detection surface: the bridge is present iff the module
    // injected it (it is, before any script unit runs).
    get available() { return true; },
    // Android release string, e.g. "14" (frida reads ro.build.version.release;
    // here it comes from android.os.Build$VERSION.RELEASE).
    get androidVersion() {
        if (androidVersionCache === undefined) {
            try {
                const V = this.use('android.os.Build$VERSION');
                const v = V.RELEASE.value;
                androidVersionCache = (v === undefined) ? null : v;
            } catch (e) {
                androidVersionCache = null;
            }
        }
        return androidVersionCache;
    },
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
    // "java.lang.String[]" so type-dispatch matches array parameters and the
    // wrapper is indexable (arr[i], arr.length, arr[i] = x).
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
    // New wrapper over the same object with its own global ref, so it stays
    // valid after the hook callback that produced it returns (frida: retain).
    retain(obj) {
        if (!obj || typeof obj.$clone !== 'function')
            throw new TypeError('Java.retain expects a JObj');
        return obj.$clone();
    },
    isMainThread() {
        try {
            const Looper = this.use('android.os.Looper');
            const my = Looper.myLooper();
            if (my === null || my === undefined) return false;
            const main = Looper.getMainLooper();
            if (main === null || main === undefined) return false;
            return my.$isSameObject(main);
        } catch (e) {
            return false;
        }
    },
    // Same semantics as frida's ACC_* method-access flags (index.js).
    ACC_PUBLIC: 0x0001, ACC_PRIVATE: 0x0002, ACC_PROTECTED: 0x0004,
    ACC_STATIC: 0x0008, ACC_FINAL: 0x0010, ACC_SYNCHRONIZED: 0x0020,
    ACC_BRIDGE: 0x0040, ACC_VARARGS: 0x0080, ACC_NATIVE: 0x0100,
    ACC_ABSTRACT: 0x0400, ACC_STRICT: 0x0800, ACC_SYNTHETIC: 0x1000,
    // Explicitly mark a hook implementation as needing neither `this` nor
    // arguments so dispatch skips argument marshalling.
    noArgs(fn) {
        if (typeof fn !== 'function') throw new TypeError('noArgs expects a function');
        fn.noArgs = true;
        return fn;
    },
    _canSkipArgsMarshal: canSkipArgsMarshal,
    _sigArgs: sigArgs,
    // The bridge is fully initialized before app scripts run.
    perform(fn) { return fn(); },
    performNow(fn) { return fn(); },
};

// Known frida-java-bridge entry points this bridge deliberately does not
// provide: a clear error beats a bare "not a function" when porting a script.
// Only names frida really has -- `Java.release`/`Java.heapDump` are not frida
// API, so they stay undefined rather than getting a stub.
function unsupportedMember(label, hint) {
    const fn = function () {
        throw new Error(label + ' is not supported in the fkiab bridge' +
                        (hint ? '; ' + hint : ''));
    };
    Object.defineProperty(fn, 'name', { value: label });
    return fn;
}
const NOT_SUPPORTED = [
    'choose', 'enumerateLoadedClasses', 'enumerateLoadedClassesSync',
    'enumerateClassLoaders', 'enumerateClassLoadersSync', 'enumerateMethods',
    'registerClass', 'openClassFile', 'backtrace', 'synchronized',
    'deoptimizeAll', 'deoptimizeMethod', 'deoptimizeBootImage',
    'scheduleOnMainThread',
];
for (const name of NOT_SUPPORTED) {
    if (!(name in Java)) {
        Java[name] = unsupportedMember('Java.' + name);
    }
}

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

