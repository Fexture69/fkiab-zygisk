'use strict';

// Shared offline test harness: loads the REAL scripts/src/bridge.js inside a
// Node vm sandbox backed by a fake native jb_* dispatch table (the same shape
// the zygisk-injected __JB_ADDR table has on device).

const fs = require('fs');
const vm = require('vm');
const path = require('path');

function createBridgeEnv() {
    let nextAddr = 0x10000n;
    const allocAddr = () => {
        const a = nextAddr;
        nextAddr += 8n;
        return a;
    };

    const memStrings = new Map();     // addrBigInt -> string
    const ptrSlots = new Map();       // addrBigInt -> FakePtr
    const nativeFns = new Map();      // addrBigInt -> fn
    const callbacks = new Map();      // addrBigInt -> fn
    const objects = new Map();        // addrBigInt -> { className, data }
    const classHandles = new Map();   // addrBigInt -> className
    const classNameToHandle = new Map();
    const callFrames = new Map();     // addrBigInt -> rawArgsArray
    const boxedValues = new Map();    // addrBigInt -> jsValue
    const hooks = new Map();          // hookId -> { id, clsName, name, sig, cbFn, isCtor }
    const hookByKey = new Map();      // "clsName#name#sig" -> hook
    const weakCallbacks = new Map();  // weak id -> callback
    let nextHookId = 0;
    let nextWeakId = 1;

    const counters = {
        argsToJsonCalls: 0,
        callOrigCalls: 0,
        boxJsonCalls: 0,
        newObjectCalls: 0,
        weakBindings: 0,
        weakUnbinds: 0,
        released: 0,
        newGlobalRefs: 0,
        isSameObjectCalls: 0,
    };
    const logs = [];
    const classes = new Map(); // dotName -> { methods: [...], fields: [...], impls, ctors, staticFields }
    const recursionDepth = new Map();

    class FakePtr {
        constructor(v) {
            if (v instanceof FakePtr) this._addr = v._addr;
            else if (typeof v === 'bigint') this._addr = v;
            else if (typeof v === 'number') this._addr = BigInt(v);
            else if (typeof v === 'string') this._addr = BigInt(v);
            else if (v == null) this._addr = 0n;
            else throw new Error('unsupported ptr value: ' + v);
        }
        isNull() { return this._addr === 0n; }
        toString() { return '0x' + this._addr.toString(16); }
        readCString() {
            if (!memStrings.has(this._addr)) {
                throw new Error('readCString on unknown addr ' + this.toString());
            }
            return memStrings.get(this._addr);
        }
        writePointer(p) {
            ptrSlots.set(this._addr, ptr(p));
        }
        readPointer() {
            return ptrSlots.get(this._addr) || ptr(0);
        }
    }

    function ptr(v) { return new FakePtr(v); }

    function allocUtf8(str) {
        const a = allocAddr();
        memStrings.set(a, String(str));
        return ptr(a);
    }

    function allocObject(className, data) {
        const a = allocAddr();
        objects.set(a, { className, data: data || {} });
        return ptr(a);
    }

    function toWireJsonValue(v) {
        if (v === null || v === undefined) return null;
        if (v instanceof FakePtr) return { $h: v.toString() };
        if (typeof v === 'object' && v.$h) return { $h: String(v.$h) };
        return v;
    }

    // Envelope helpers: the native call entry points wrap results as
    // {ok:true,value} or {ok:false,error}. Scripts may throw a JavaThrow to
    // emulate a Java method throwing.
    class JavaThrow { constructor(cls, msg) { this.cls = cls; this.msg = msg; } }
    function okEnv(value) { return { ok: true, value: toWireJsonValue(value) }; }
    function errEnv(e) {
        if (e instanceof JavaThrow) {
            return { ok: false, error: { class: e.cls, message: e.msg, '$h': null } };
        }
        return { ok: false, error: { class: 'java.lang.RuntimeException',
                                     message: String(e && e.message ? e.message : e), '$h': null } };
    }
    function runEnveloped(fn) {
        try { return allocUtf8(JSON.stringify(okEnv(fn()))); }
        catch (e) { return allocUtf8(JSON.stringify(errEnv(e))); }
    }

    function fromWireJsonValue(v) {
        if (v && typeof v === 'object' && typeof v.$h === 'string') {
            return ptr(v.$h);
        }
        return v;
    }

    function registerClass(dotName, spec) {
        const cls = {
            methods: spec.methods || [],
            fields: spec.fields || [],
            impls: new Map(),
            ctors: new Map(),
            staticFields: new Map(Object.entries(spec.staticValues || {})),
            hookFails: spec.hookFails || {},
            superName: spec.superName || '',
        };
        for (const [k, fn] of Object.entries(spec.impls || {})) {
            cls.impls.set(k, fn);
        }
        for (const [sig, fn] of Object.entries(spec.ctors || {})) {
            cls.ctors.set(sig, fn);
        }
        classes.set(dotName, cls);
        const h = allocAddr();
        classHandles.set(h, dotName);
        classNameToHandle.set(dotName, ptr(h));
        return cls;
    }

    function lookupOriginal(clsName, name, sig) {
        // Walk the super chain like JNI CallVirtual does (the defining class
        // supplies the implementation).
        let cur = clsName;
        let guard = 0;
        while (cur && guard++ < 32) {
            const cls = classes.get(cur);
            if (!cls) break;
            if (name === '<init>') {
                const ctor = cls.ctors.get(sig);
                if (ctor) return ctor;
            }
            const fn = cls.impls.get(name + sig) || cls.impls.get(name);
            if (fn) return fn;
            cur = cls.superName || null;
        }
        return null;
    }

    // Invoke a Java method as ART would (goes through LSPlant hook if hooked).
    function invokeJavaMethod(clsName, name, sig, thisHandle, args) {
        const key = clsName + '#' + name + '#' + sig;
        const depth = (recursionDepth.get(key) || 0) + 1;
        if (depth > 8) {
            throw new Error('ART self-recursion detected in ' + key);
        }
        recursionDepth.set(key, depth);
        try {
            const hook = hookByKey.get(key);
            const cls = classes.get(clsName);
            const meta = cls && cls.methods.find((m) => m.name === name && m.sig === sig);
            const isStatic = !!(meta && meta.static);
            const isVoid = sig.endsWith(')V');

            if (hook) {
                const rawArgs = isStatic
                    ? args.map(toWireJsonValue)
                    : [toWireJsonValue(thisHandle)].concat(args.map(toWireJsonValue));
                const argsAddr = allocAddr();
                callFrames.set(argsAddr, rawArgs);
                const outAddr = allocAddr();
                ptrSlots.set(outAddr, ptr(0));

                try {
                    const replaced = hook.cbFn(
                        isStatic ? ptr(0) : ptr(thisHandle),
                        ptr(argsAddr),
                        ptr(outAddr)
                    );
                    if (replaced === 1) {
                        if (isVoid) return undefined;
                        const retPtr = ptrSlots.get(outAddr);
                        if (!retPtr || retPtr.isNull()) return null;
                        if (boxedValues.has(retPtr._addr)) {
                            return boxedValues.get(retPtr._addr);
                        }
                        return retPtr;
                    }
                    // replaced === 0 -> run original with possibly updated args
                    const orig = lookupOriginal(clsName, name, sig);
                    if (!orig) return undefined;
                    const finalArgs = callFrames.get(argsAddr).map(fromWireJsonValue);
                    if (isStatic) return orig.apply(null, finalArgs);
                    return orig.apply(objects.get(finalArgs[0]._addr), finalArgs.slice(1));
                } finally {
                    callFrames.delete(argsAddr);
                    ptrSlots.delete(outAddr);
                }
            }

            const orig = lookupOriginal(clsName, name, sig);
            if (!orig) throw new Error('missing original for ' + key);
            if (isStatic) return orig.apply(null, args);
            return orig.apply(objects.get(ptr(thisHandle)._addr), args);        } finally {
            recursionDepth.set(key, depth - 1);
        }
    }

    // Register fake native jb_* exports.
    const jbTable = {};
    function regNative(key, fn) {
        const a = allocAddr();
        nativeFns.set(a, fn);
        jbTable[key] = '0x' + a.toString(16);
    }

    regNative('freeStr', (p) => {
        if (p && !p.isNull()) memStrings.delete(p._addr);
    });
    regNative('findClass', (namePtr) => {
        const name = namePtr.readCString();
        return classNameToHandle.get(name) || ptr(0);
    });
    regNative('methodsJson', (namePtr) => {
        const name = namePtr.readCString();
        // Mirrors jb_methodsJson: breadth-first over supers/interfaces, own
        // class first, deduplicated by (name, sig); <init> only for the class
        // itself. The harness has no interface graph, so it walks superName.
        const out = [];
        const seen = new Set();
        const chain = [];
        let cur = name;
        let guard = 0;
        while (cur && guard++ < 32) {
            chain.push(cur);
            const c = classes.get(cur);
            cur = c && c.superName ? c.superName : null;
        }
        chain.forEach((cn, idx) => {
            const c = classes.get(cn);
            if (!c) return;
            for (const m of c.methods) {
                if (m.name === '<init>' && idx !== 0) continue;
                const key = m.name + '#' + m.sig;
                if (seen.has(key)) continue;
                seen.add(key);
                out.push(m);
            }
        });
        return allocUtf8(JSON.stringify(out));
    });
    regNative('fieldsJson', (namePtr) => {
        const name = namePtr.readCString();
        const cls = classes.get(name);
        return allocUtf8(JSON.stringify(cls ? cls.fields : []));
    });
    regNative('hookMethodJs', (clsPtr, namePtr, sigPtr, cbPtr) => {
        const clsName = classHandles.get(clsPtr._addr);
        const name = namePtr.readCString();
        const sig = sigPtr.readCString();
        const cbFn = callbacks.get(cbPtr._addr);
        if (!clsName || !cbFn) return -1;
        const cls = classes.get(clsName);
        if (cls && cls.hookFails[name + sig] !== undefined) return cls.hookFails[name + sig];
        const id = nextHookId++;
        const rec = { id, clsName, name, sig, cbFn, isCtor: false };
        hooks.set(id, rec);
        hookByKey.set(clsName + '#' + name + '#' + sig, rec);
        return id;
    });
    regNative('hookConstructorJs', (clsPtr, sigPtr, cbPtr) => {
        const clsName = classHandles.get(clsPtr._addr);
        const sig = sigPtr.readCString();
        const cbFn = callbacks.get(cbPtr._addr);
        if (!clsName || !cbFn) return -1;
        const id = nextHookId++;
        const rec = { id, clsName, name: '<init>', sig, cbFn, isCtor: true };
        hooks.set(id, rec);
        hookByKey.set(clsName + '#<init>#' + sig, rec);
        return id;
    });
    regNative('unhook', (id) => {
        const rec = hooks.get(id);
        if (!rec) return 0;
        hooks.delete(id);
        hookByKey.delete(rec.clsName + '#' + rec.name + '#' + rec.sig);
        return 1;
    });
    regNative('argsToJson', (hookId, argsPtr) => {
        counters.argsToJsonCalls++;
        const raw = callFrames.get(argsPtr._addr) || [];
        return allocUtf8(JSON.stringify(raw));
    });
    regNative('setArgJson', (hookId, argsPtr, idx, typeChar, jsonPtr) => {
        const raw = callFrames.get(argsPtr._addr);
        if (!raw) return 0;
        raw[idx] = JSON.parse(jsonPtr.readCString());
        return 1;
    });
    regNative('callOriginalJson', (hookId, argsPtr) => {
        counters.callOrigCalls++;
        const rec = hooks.get(hookId);
        if (!rec) throw new Error('callOriginalJson: unknown hookId ' + hookId);
        const cls = classes.get(rec.clsName);
        const meta = cls.methods.find((m) => m.name === rec.name && m.sig === rec.sig);
        const isStatic = !!(meta && meta.static);
        const raw = (callFrames.get(argsPtr._addr) || []).map(fromWireJsonValue);
        const orig = lookupOriginal(rec.clsName, rec.name, rec.sig);
        let ret = null;
        if (orig) {
            ret = isStatic
                ? orig.apply(null, raw)
                : orig.apply(objects.get(raw[0]._addr), raw.slice(1));
            // A constructor mutates the object it is called on; reflect that.
            if (rec.isCtor && ret && typeof ret === 'object') {
                const rec0 = objects.get(raw[0]._addr);
                if (rec0) rec0.data = ret;
            }
        }
        return allocUtf8(JSON.stringify(okEnv(ret)));
    });
    regNative('boxJson', (typeChar, jsonPtr) => {
        counters.boxJsonCalls++;
        const val = fromWireJsonValue(JSON.parse(jsonPtr.readCString()));
        const a = allocAddr();
        boxedValues.set(a, val);
        return ptr(a);
    });
    regNative('callStaticJson', (clsPtr, namePtr, sigPtr, argsJsonPtr) => {
        const clsName = classHandles.get(clsPtr._addr);
        const name = namePtr.readCString();
        const sig = sigPtr.readCString();
        const args = JSON.parse(argsJsonPtr.readCString()).map(fromWireJsonValue);
        return runEnveloped(() => invokeJavaMethod(clsName, name, sig, null, args));
    });
    regNative('callVirtualJson', (objPtr, namePtr, sigPtr, argsJsonPtr) => {
        const obj = objects.get(objPtr._addr);
        if (!obj) return allocUtf8(JSON.stringify(errEnv(new JavaThrow(
            'java.lang.NullPointerException', 'null receiver'))));
        const name = namePtr.readCString();
        const sig = sigPtr.readCString();
        const args = JSON.parse(argsJsonPtr.readCString()).map(fromWireJsonValue);
        return runEnveloped(() => invokeJavaMethod(obj.className, name, sig, objPtr, args));
    });
    regNative('newObjectJson', (clsPtr, sigPtr, argsJsonPtr) => {
        counters.newObjectCalls++;
        const clsName = classHandles.get(clsPtr._addr);
        const sig = sigPtr.readCString();
        const args = JSON.parse(argsJsonPtr.readCString()).map(fromWireJsonValue);
        const cls = classes.get(clsName);
        const ctor = cls && cls.ctors.get(sig);
        if (!ctor) {
            const h0 = allocObject(clsName, {});
            return allocUtf8(JSON.stringify({ ok: true, value: { $h: h0.toString() } }));
        }
        // Register the "this" object up front so a constructor hook (which
        // runs before the object exists in ART terms) can reach it, then run
        // the <init> through the hook path exactly like ART would.
        const h = allocObject(clsName, {});
        const meta = { name: '<init>', sig };
        const hook = hookByKey.get(clsName + '#<init>#' + sig);
        if (!hook) {
            const data = ctor.apply(null, args);
            objects.set(h._addr, { className: clsName, data: data || {} });
            return allocUtf8(JSON.stringify({ ok: true, value: { $h: h.toString() } }));
        }
        const rawArgs = [toWireJsonValue(h)].concat(args.map(toWireJsonValue));
        const argsAddr = allocAddr();
        callFrames.set(argsAddr, rawArgs);
        const outAddr = allocAddr();
        ptrSlots.set(outAddr, ptr(0));
        try {
            const replaced = hook.cbFn(ptr(h), ptr(argsAddr), ptr(outAddr));
            if (replaced !== 1) {
                const finalArgs = callFrames.get(argsAddr).map(fromWireJsonValue);
                const data = ctor.apply(null, finalArgs.slice(1));
                objects.set(h._addr, { className: clsName, data: data || {} });
            }
            return allocUtf8(JSON.stringify({ ok: true, value: { $h: h.toString() } }));
        } catch (e) {
            // A throwing <init> must surface as a JavaException, not a crash.
            return allocUtf8(JSON.stringify(errEnv(e)));
        } finally {
            callFrames.delete(argsAddr);
            ptrSlots.delete(outAddr);
        }
    });
    // Instance fields live in obj.data[name]; static fields in cls.staticFields.
    regNative('getFieldJson', (objPtr, namePtr, sigPtr) => {
        const obj = objects.get(objPtr._addr);
        const name = namePtr.readCString();
        if (!obj) return allocUtf8('null');
        const v = obj.data[name];
        return allocUtf8(JSON.stringify(okEnv(v === undefined ? null : v)));
    });
    regNative('setFieldJson', (objPtr, namePtr, sigPtr, jsonPtr) => {
        const obj = objects.get(objPtr._addr);
        const name = namePtr.readCString();
        if (!obj) return 0;
        obj.data[name] = fromWireJsonValue(JSON.parse(jsonPtr.readCString()));
        return 1;
    });
    regNative('getStaticFieldJson', (clsPtr, namePtr, sigPtr) => {
        const clsName = classHandles.get(clsPtr._addr);
        const cls = classes.get(clsName);
        const name = namePtr.readCString();
        if (!cls) return allocUtf8('null');
        const v = cls.staticFields.has(name) ? cls.staticFields.get(name) : null;
        return allocUtf8(JSON.stringify(okEnv(v)));
    });
    regNative('setStaticFieldJson', (clsPtr, namePtr, sigPtr, jsonPtr) => {
        const clsName = classHandles.get(clsPtr._addr);
        const cls = classes.get(clsName);
        if (!cls) return 0;
        const name = namePtr.readCString();
        cls.staticFields.set(name, fromWireJsonValue(JSON.parse(jsonPtr.readCString())));
        return 1;
    });
    regNative('newArrayJson', (typePtr, jsonPtr) => {
        const elements = JSON.parse(jsonPtr.readCString()).map(fromWireJsonValue);
        return allocObject(typePtr.readCString() + '[]', { elements });
    });
    regNative('release', (p) => {
        counters.released++;
        if (p && !p.isNull()) objects.delete(p._addr);
    });
    regNative('sigOf', () => allocUtf8(''));
    regNative('superclassName', (namePtr) => {
        const name = namePtr.readCString();
        const cls = classes.get(name);
        return allocUtf8((cls && cls.superName) || '');
    });
    // Array element access, mirroring jb_arrayGetJson/jb_arraySetJson: the
    // component type comes from the array's own class, and primitives are
    // returned as plain JSON scalars (not boxed handles) just like native.
    function arrayElemType(o) {
        const sig = javaArraySig(o.className);
        if (!sig) return 'L';
        return sig[1] === 'L' ? 'L' : sig[1];
    }
    regNative('arrayLength', (arrPtr) => {
        const o = objects.get(arrPtr._addr);
        if (!o || !javaArraySig(o.className)) return -1;
        return (o.data.elements || []).length;
    });
    regNative('arrayGetJson', (arrPtr, idx) => {
        const o = objects.get(arrPtr._addr);
        if (!o) return allocUtf8('{"ok":false,"error":{"class":"java.lang.NullPointerException","message":"array is null","$h":null}}');
        const els = o.data.elements || [];
        if (idx < 0 || idx >= els.length) {
            return allocUtf8(JSON.stringify({ ok: false, error: {
                class: 'java.lang.ArrayIndexOutOfBoundsException',
                message: 'index ' + idx + ' out of bounds for length ' + els.length,
                $h: null } }));
        }
        return allocUtf8(JSON.stringify(okEnv(els[idx])));
    });
    regNative('arraySetJson', (arrPtr, idx, jsonPtr) => {
        const o = objects.get(arrPtr._addr);
        if (!o) return 0;
        const els = o.data.elements;
        if (!els || idx < 0 || idx >= els.length) return 0;
        els[idx] = fromWireJsonValue(JSON.parse(jsonPtr.readCString()));
        return 1;
    });
    // java.lang.Class.getName() format used by the native array accessors to
    // infer the component type: "[I", "[Ljava.lang.String;". The harness
    // tags arrays with the dotted form ("int[]", "java.lang.String[]"), so
    // both shapes are accepted here.
    function javaArraySig(className) {
        if (/^\[/.test(className)) return className;
        if (!className.endsWith('[]')) return null;
        const comp = className.slice(0, -2);
        if (comp === 'int') return '[I';
        if (comp === 'boolean') return '[Z';
        if (comp === 'byte') return '[B';
        if (comp === 'short') return '[S';
        if (comp === 'char') return '[C';
        if (comp === 'long') return '[J';
        if (comp === 'float') return '[F';
        if (comp === 'double') return '[D';
        return '[L' + comp + ';';
    }

    // Non-virtual (superclass) call: resolve the implementation on the named
    // class itself, ignoring the receiver's runtime class. That is what JNI's
    // CallNonvirtual*MethodA does, and it is what makes a 3-level chain
    // A->B->C call B's body from a C instance via $super.
    regNative('callSuperJson', (objPtr, superPtr, namePtr, sigPtr, argsJsonPtr) => {
        const obj = objects.get(objPtr._addr);
        const superName = superPtr.readCString();
        if (!obj) return allocUtf8('{"ok":false,"error":{"class":"java.lang.NullPointerException","message":"null receiver","$h":null}}');
        const name = namePtr.readCString();
        const sig = sigPtr.readCString();
        const args = JSON.parse(argsJsonPtr.readCString()).map(fromWireJsonValue);
        // Exact (name, sig) on superName, then its super chain, but never the
        // receiver's own overrides: only the receiver's ancestry below the
        // named class is considered.
        let fn = null;
        let cur = superName;
        let guard = 0;
        while (cur && guard++ < 32) {
            const c = classes.get(cur);
            if (!c) break;
            const f = c.impls.get(name + sig) ||
                      c.impls.get(name) ||
                      (name === '<init>' ? c.ctors.get(sig) : null);
            if (f) { fn = f; break; }
            cur = c.superName || null;
        }
        if (!fn) {
            return allocUtf8(JSON.stringify({ ok: false, error: {
                class: 'java.lang.NoSuchMethodError',
                message: name + sig + ' not found on ' + superName, $h: null } }));
        }
        try {
            // JNI CallNonvirtual*MethodA still enters the method through ART, so
            // a hook installed on that class's method DOES run. Route the call
            // through the hook-aware invocation path, exactly as a virtual call
            // to the same class would be. A plain fn.apply() would hide the hook
            // and make an installed $super hook look dead.
            const ret = invokeJavaMethod(superName, name, sig, objPtr, args);
            return allocUtf8(JSON.stringify(okEnv(ret)));
        } catch (e) {
            return allocUtf8(JSON.stringify(errEnv(e)));
        }
    });
    regNative('isSameObject', (a, b) => {
        counters.isSameObjectCalls++;
        if (a.isNull() || b.isNull()) return a.isNull() && b.isNull() ? 1 : 0;
        if (a._addr === b._addr) return 1;
        const oa = objects.get(a._addr);
        const ob = objects.get(b._addr);
        return (oa && oa === ob) ? 1 : 0;
    });
    // Clone handle: a fresh address pointing at the SAME object record (like a
    // second NewGlobalRef); releasing one alias leaves the other alive.
    regNative('newGlobalRef', (h) => {
        counters.newGlobalRefs++;
        if (!h || h.isNull()) return ptr(0);
        const obj = objects.get(h._addr);
        if (!obj) return ptr(0);
        const a = allocAddr();
        objects.set(a, obj);
        return ptr(a);
    });

    // Build vm sandbox and evaluate the real scripts/src/bridge.js
    const sandbox = {
        __JB_ADDR: jbTable,
        ptr,
        Memory: { allocUtf8String: allocUtf8 },
        NativeFunction: function (addrPtr) {
            const fn = nativeFns.get(ptr(addrPtr)._addr);
            if (!fn) throw new Error('missing fake native fn at ' + addrPtr);
            return fn;
        },
        NativeCallback: function (fn) {
            const a = allocAddr();
            callbacks.set(a, fn);
            return ptr(a);
        },
        Script: {
            bindWeak: function (target, cb) {
                counters.weakBindings++;
                const id = nextWeakId++;
                weakCallbacks.set(id, cb);
                return id;
            },
            unbindWeak: function (id) {
                counters.weakUnbinds++;
                weakCallbacks.delete(id);
            },
        },
        console: {
            log: (...parts) => logs.push(parts.join(' ')),
            error: (...parts) => logs.push('ERR: ' + parts.join(' ')),
        },
        globalThis: null,
    };
    sandbox.globalThis = sandbox;

    const bridgePath = path.join(__dirname, '..', 'src', 'bridge.js');
    // Strip ESM `export ` keywords so bridge.js runs directly in Node's vm sandbox
    const bridgeSrc = fs.readFileSync(bridgePath, 'utf8')
        .replace(/^export\s+(?=(?:const|let|var|function|class)\b)/gm, '');
    vm.runInNewContext(bridgeSrc, sandbox, { filename: bridgePath });

    return {
        Java: sandbox.Java,
        SKIP: sandbox.SKIP,
        counters,
        logs,
        objects,
        hooks,
        registerClass,
        allocObject,
        invokeJavaMethod,
        ptr,
        jbTable,
        JavaThrow,
    };
}

module.exports = { createBridgeEnv };
