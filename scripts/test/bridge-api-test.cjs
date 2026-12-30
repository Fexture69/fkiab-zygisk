'use strict';

// Offline tests for the tier-1 bridge API additions (bridge.js + jb_isSameObject
// / jb_newGlobalRef): feature facts, ACC_* constants, field access (static and
// instance, collision naming), implementation getter / null revert / unhook(),
// hook error mapping, object lifetime ($clone / retain / $dispose / $isSameObject)
// and Java.isMainThread().

const assert = require('assert');
const { createBridgeEnv } = require('./bridge-harness.cjs');

const env = createBridgeEnv();
const { Java, SKIP, counters } = env;

// ---- fake Android / sample classes -------------------------------------
env.registerClass('android.os.Build$VERSION', {
    methods: [],
    fields: [
        { name: 'RELEASE', sig: 'Ljava/lang/String;', static: true },
    ],
    staticValues: { RELEASE: '14' },
});

const looperState = { my: null, main: null };
env.registerClass('android.os.Looper', {
    methods: [
        { name: 'myLooper', sig: '()Landroid/os/Looper;', static: true },
        { name: 'getMainLooper', sig: '()Landroid/os/Looper;', static: true },
    ],
    impls: {
        'myLooper()Landroid/os/Looper;': () => looperState.my,
        'getMainLooper()Landroid/os/Looper;': () => looperState.main,
    },
});

env.registerClass('com.example.Sample', {
    methods: [
        { name: 'foo', sig: '()I', static: false },
        { name: 'bar', sig: '(I)I', static: false },
        { name: 'bar', sig: '(Ljava/lang/String;)I', static: false },
        { name: 'a', sig: '()I', static: false },
    ],
    fields: [
        { name: 'TAG', sig: 'Ljava/lang/String;', static: true },
        { name: 'count', sig: 'I', static: false },
        { name: 'flag', sig: 'Z', static: false },
        { name: 'name', sig: 'Ljava/lang/String;', static: false },
        { name: 'a', sig: 'I', static: false },
        { name: '$weird', sig: 'I', static: false },
    ],
    staticValues: { TAG: 'v1' },
    impls: {
        'foo()I': () => 7,
        'bar(I)I': (x) => x * 10,
        'bar(Ljava/lang/String;)I': (s) => s.length,
        'a()I': function () { return this.data.aMethod; },
    },
});

env.registerClass('com.example.FailHook', {
    methods: [{ name: 'boom', sig: '()V', static: false }],
    hookFails: { 'boom()V': -6 },
});

// inheritance: Base declares `inherited`; Child only declares `own`
env.registerClass('com.example.Base', {
    methods: [{ name: 'baseMethod', sig: '()I', static: false }],
    fields: [
        { name: 'inherited', sig: 'I', static: false },
        { name: 'BASE_CONST', sig: 'I', static: true },
    ],
    staticValues: { BASE_CONST: 11 },
    impls: { 'baseMethod()I': () => 3 },
});
env.registerClass('com.example.Child', {
    superName: 'com.example.Base',
    methods: [{ name: 'childMethod', sig: '()I', static: false }],
    fields: [{ name: 'own', sig: 'I', static: false }],
    impls: { 'childMethod()I': () => 4 },
});

// ---- 1. facts, constants, performNow -----------------------------------
{
    assert.strictEqual(Java.available, true);
    assert.strictEqual(Java.ACC_PUBLIC, 0x0001);
    assert.strictEqual(Java.ACC_PRIVATE, 0x0002);
    assert.strictEqual(Java.ACC_PROTECTED, 0x0004);
    assert.strictEqual(Java.ACC_STATIC, 0x0008);
    assert.strictEqual(Java.ACC_FINAL, 0x0010);
    assert.strictEqual(Java.ACC_SYNCHRONIZED, 0x0020);
    assert.strictEqual(Java.ACC_BRIDGE, 0x0040);
    assert.strictEqual(Java.ACC_VARARGS, 0x0080);
    assert.strictEqual(Java.ACC_NATIVE, 0x0100);
    assert.strictEqual(Java.ACC_ABSTRACT, 0x0400);
    assert.strictEqual(Java.ACC_STRICT, 0x0800);
    assert.strictEqual(Java.ACC_SYNTHETIC, 0x1000);

    assert.strictEqual(Java.androidVersion, '14');
    assert.strictEqual(Java.androidVersion, '14');
    assert.strictEqual(Java.perform(() => 41), 41);
    assert.strictEqual(Java.performNow(() => 42), 42);

    assert.throws(() => Java.scheduleOnMainThread(() => {}), /not supported/);
    assert.throws(() => Java.choose('com.example.Sample', {}), /not supported/);
    // `Java.release` / `Java.heapDump` are not frida API -- stay undefined.
    assert.strictEqual(Java.release, undefined);
    assert.strictEqual(Java.heapDump, undefined);
    console.log('PASS [1/8] facts, ACC_* constants, androidVersion, performNow, unsupported stubs');
}

// ---- 2. fields ----------------------------------------------------------
{
    const Sample = Java.use('com.example.Sample');

    // static field
    assert.strictEqual(Sample.TAG.value, 'v1');
    Sample.TAG.value = 'v2';
    assert.strictEqual(Sample.TAG.value, 'v2');

    // instance field through the class wrapper throws, as in frida
    assert.throws(() => Sample.count.value, /instance field without an instance/);

    const obj = Java.J(env.allocObject('com.example.Sample', {
        count: 5, flag: true, name: 'bob', a: 42, aMethod: 111, $weird: 77,
    }), 'com.example.Sample');

    assert.strictEqual(obj.count.value, 5);
    obj.count.value = 9;
    assert.strictEqual(obj.count.value, 9);
    assert.strictEqual(env.objects.get(obj.handle._addr).data.count, 9);

    assert.strictEqual(obj.flag.value, true);
    assert.strictEqual(obj.name.value, 'bob');
    obj.name.value = 'alice';
    assert.strictEqual(obj.name.value, 'alice');

    // method keeps the bare name; colliding field is exposed as `_a`
    assert.strictEqual(typeof obj.a, 'function');
    assert.strictEqual(obj.a(), 111);
    assert.strictEqual(obj._a.value, 42);
    obj._a.value = 43;
    assert.strictEqual(obj._a.value, 43);

    // '$'-prefixed field renamed to `_$name` (same prefix rule as frida)
    assert.strictEqual(obj._$weird.value, 77);

    // has trap
    assert.ok('count' in obj);
    assert.ok('_a' in obj);
    assert.ok('bar' in Sample);
    assert.strictEqual('nope' in obj, false);

    // nonexistent frida members fail with a reason
    assert.throws(() => Sample.$init, /not supported/);
    assert.throws(() => Sample.$alloc, /not supported/);

    // method and field metadata
    assert.strictEqual(obj.count.fieldType, 'int');
    assert.strictEqual(Sample.TAG.fieldType, 'java.lang.String');

    // inherited instance fields resolve through the superclass chain;
    // inherited static fields do not (they belong to their declaring class)
    const child = Java.J(env.allocObject('com.example.Child', {
        own: 1, inherited: 2,
    }), 'com.example.Child');
    assert.strictEqual(child.own.value, 1);
    assert.strictEqual(child.inherited.value, 2);
    child.inherited.value = 5;
    assert.strictEqual(child.inherited.value, 5);
    assert.ok('inherited' in child);
    assert.strictEqual('BASE_CONST' in Java.use('com.example.Child'), false);
    assert.strictEqual(Java.use('com.example.Base').BASE_CONST.value, 11);
    assert.strictEqual(child.childMethod(), 4);
    assert.strictEqual(child.baseMethod(), 3);

    // type validation on writes; null clears a reference field
    assert.throws(() => { obj.count.value = {}; }, /unsupported value for field/);
    assert.throws(() => { obj.name.value = 5; }, /expected a JObj, string or null/);
    obj.name.value = null;
    assert.strictEqual(obj.name.value, null);
    console.log('PASS [2/8] static + instance fields, collision naming, validation');
}

// ---- 3. hooks: getter, null revert, unhook, error codes ----------------
{
    const Sample = Java.use('com.example.Sample');
    const inst = env.allocObject('com.example.Sample', {});

    // multi-overload dispatcher: implementation getter/setter both refuse
    assert.throws(() => { Sample.bar.implementation = function () { return 1; }; }, /overloads/);
    assert.throws(() => Sample.bar.implementation, /overloads/);

    // single-overload: install, getter returns fn, memoised across accesses
    const implFn = function () { return 123; };
    Sample.foo.implementation = implFn;
    assert.strictEqual(Sample.foo.implementation, implFn);
    assert.strictEqual(env.hooks.size, 1);
    assert.strictEqual(env.invokeJavaMethod('com.example.Sample', 'foo', '()I', inst, []), 123);

    // null reverts
    Sample.foo.implementation = null;
    assert.strictEqual(env.hooks.size, 0);
    assert.strictEqual(Sample.foo.implementation, null);
    assert.strictEqual(env.invokeJavaMethod('com.example.Sample', 'foo', '()I', inst, []), 7);

    // overloaded method: explicit overload + unhook(), same Overload object
    const ov = Sample.bar.overload('int');
    ov.implementation = function (x) { return x + 1; };
    assert.strictEqual(env.hooks.size, 1);
    assert.strictEqual(env.invokeJavaMethod('com.example.Sample', 'bar', '(I)I', inst, [4]), 5);
    assert.strictEqual(Sample.bar.overload('int'), ov);
    assert.notStrictEqual(ov.implementation, null);
    assert.strictEqual(ov.unhook(), true);
    assert.strictEqual(env.hooks.size, 0);
    assert.strictEqual(ov.implementation, null);

    // MethodGroup.unhook() reverts every overload
    Sample.bar.overload('int').implementation = function (x) { return 1; };
    Sample.bar.overload('java.lang.String').implementation = function (s) { return 2; };
    assert.strictEqual(env.hooks.size, 2);
    assert.strictEqual(Sample.bar.unhook(), true);
    assert.strictEqual(env.hooks.size, 0);

    // metadata
    assert.strictEqual(ov.methodName, 'bar');
    assert.strictEqual(ov.holder.$className, 'com.example.Sample');
    assert.strictEqual(ov.type, 3);
    assert.deepStrictEqual(Array.from(ov.argumentTypes), ['int']);
    assert.strictEqual(ov.returnType, 'int');
    assert.strictEqual(Sample.bar.overloads.length, 2);

    // native failure codes map to readable errors
    const Fail = Java.use('com.example.FailHook');
    assert.throws(() => { Fail.boom.implementation = function () {}; }, /LSPlant hook failed/);
    assert.strictEqual(Fail.boom.implementation, null);
    console.log('PASS [3/8] implementation getter / null revert / unhook + failure text');
}

// ---- 4. lifetime: retain / $clone / $dispose / $isSameObject -----------
{
    const h = env.allocObject('com.example.Sample', { count: 3 });
    const obj = Java.J(h, 'com.example.Sample');
    const other = Java.J(env.allocObject('com.example.Sample', { count: 4 }), 'com.example.Sample');

    const beforeGlobal = counters.newGlobalRefs;
    const kept = Java.retain(obj);            // $clone -> second NewGlobalRef
    assert.strictEqual(counters.newGlobalRefs, beforeGlobal + 1);
    assert.notStrictEqual(kept.handle.toString(), obj.handle.toString());
    assert.strictEqual(obj.$isSameObject(kept), true);
    assert.strictEqual(kept.$isSameObject(obj), true);
    assert.strictEqual(obj.$isSameObject(other), false);
    assert.strictEqual(obj.$isSameObject(null), false);
    assert.ok(counters.isSameObjectCalls >= 3);

    const beforeRel = counters.released;
    const beforeUnbind = counters.weakUnbinds;
    obj.$dispose();
    assert.strictEqual(counters.released, beforeRel + 1);
    assert.strictEqual(counters.weakUnbinds, beforeUnbind + 1);
    assert.throws(() => obj.$getHandle(), /disposed/);
    assert.throws(() => obj.count.value, /disposed/);
    assert.strictEqual(obj.$isSameObject(kept), false);

    obj.$dispose(); // idempotent
    assert.strictEqual(counters.released, beforeRel + 1);

    // the retained clone is an independent lifetime
    assert.strictEqual(kept.count.value, 3);
    assert.strictEqual(kept.$getHandle().toString(), kept.handle.toString());

    assert.throws(() => Java.retain(null), /Java.retain expects a JObj/);
    assert.throws(() => Java.retain(Java.use('com.example.Sample')), /Java.retain expects a JObj/);
    console.log('PASS [4/8] Java.retain / $clone / $dispose / $isSameObject');
}

// ---- 5. Java.isMainThread ----------------------------------------------
{
    const mainLooper = env.allocObject('android.os.Looper', {});
    const otherLooper = env.allocObject('android.os.Looper', {});

    looperState.my = mainLooper;
    looperState.main = mainLooper;
    assert.strictEqual(Java.isMainThread(), true);

    looperState.main = otherLooper;
    assert.strictEqual(Java.isMainThread(), false);

    looperState.my = null;
    assert.strictEqual(Java.isMainThread(), false);

    // back to the main thread
    looperState.my = mainLooper;
    looperState.main = mainLooper;
    assert.strictEqual(Java.isMainThread(), true);
    console.log('PASS [5/8] Java.isMainThread');
}

// ---- 6. backwards compatibility of the default return contract ---------
{
    const Sample = Java.use('com.example.Sample');
    const inst = env.allocObject('com.example.Sample', { count: 1 });
    const ov = Sample.foo.overload();

    ov.implementation = function () { return undefined; }; // run original
    assert.strictEqual(env.invokeJavaMethod('com.example.Sample', 'foo', '()I', inst, []), 7);

    ov.implementation = function () { return SKIP; };      // block (null/0)
    assert.strictEqual(env.invokeJavaMethod('com.example.Sample', 'foo', '()I', inst, []), null);

    ov.implementation = function () { return 55; };
    assert.strictEqual(env.invokeJavaMethod('com.example.Sample', 'foo', '()I', inst, []), 55);

    ov.implementation = null;
    console.log('PASS [6/8] undefined -> original, SKIP -> block, value -> replace');
}

// ---- 7. constructor hooks through $new --------------------------------
{
    const Sample = Java.use('com.example.Sample');
    // Sample declares no ctor in the harness, so add one and reload the wrapper
    env.registerClass('com.example.Ctor', {
        methods: [{ name: '<init>', sig: '(I)V', static: false }],
        ctors: { '(I)V': (n) => ({ value: n }) },
        impls: {},
        fields: [{ name: 'value', sig: 'I', static: false }],
    });
    const Ctor = Java.use('com.example.Ctor');
    const ctorOv = Ctor.$new.overload('int');
    assert.strictEqual(ctorOv.sig, '(I)V');
    assert.strictEqual(ctorOv.type, 1);

    const seen = [];
    ctorOv.implementation = function (n) {
        seen.push(n);
        return ctorOv.callOriginal(n + 1);
    };
    assert.strictEqual(env.hooks.size, 1);
    const inst = Ctor.$new(41);
    assert.deepStrictEqual(seen, [41]);
    assert.strictEqual(inst.value.value, 42);
    assert.strictEqual(ctorOv.unhook(), true);

    const plain = Ctor.$new(7);
    assert.strictEqual(plain.value.value, 7);
    console.log('PASS [7/8] constructor hook via $new.overload(...).implementation');
}

// ---- 8. sigArgs hardening: malformed signatures must throw, not hang ----
{
    // each malformed input must throw quickly (no unbounded scan)
    const throwing = [
        { sig: '(I', re: /invalid JNI signature/ },
        { sig: '(Ljava/lang/String;', re: /invalid JNI signature/ },
        { sig: '([', re: /invalid JNI signature/ },
        { sig: '(', re: /invalid JNI signature/ },
        { sig: '', re: /invalid JNI signature/ },
        { sig: 'I', re: /invalid JNI signature/ },
        { sig: null, re: /invalid JNI signature/ },
        { sig: undefined, re: /invalid JNI signature/ },
    ];
    for (const tc of throwing) {
        const started = Date.now();
        assert.throws(() => Java._sigArgs(tc.sig), tc.re,
            'expected a throw for ' + JSON.stringify(tc.sig));
        const elapsed = Date.now() - started;
        assert.ok(elapsed < 100,
            'sigArgs(' + JSON.stringify(tc.sig) + ') took ' + elapsed + ' ms (must be < 100)');
    }

    // the error must name the offending signature
    assert.throws(() => Java._sigArgs('(Ljava/lang/String;'), /\(Ljava\/lang\/String;/);
    assert.throws(() => Java._sigArgs(null), /null/);
    assert.throws(() => Java._sigArgs(undefined), /undefined/);

    // valid signatures keep their exact previous behaviour
    const valid = [
        ['([[I[[[Ljava/lang/String;J)V', ['[[I', '[[[Ljava/lang/String;', 'J']],
        ['([B[[[Z[Ljava/lang/Object;)V', ['[B', '[[[Z', '[Ljava/lang/Object;']],
        ['()V', []],
        ['(I)V', ['I']],
        ['(Ljava/lang/String;I)Z', ['Ljava/lang/String;', 'I']],
    ];
    for (const [sig, expected] of valid) {
        assert.deepStrictEqual(Array.from(Java._sigArgs(sig)), expected,
            'sigArgs(' + sig + ')');
    }

    // the returned value is still a plain array
    assert.ok(Array.isArray(Java._sigArgs('(I)V')));
    console.log('PASS [8/8] sigArgs rejects malformed input fast, keeps valid output');
}

console.log('ALL BRIDGE API TESTS PASSED');
