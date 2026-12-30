'use strict';

// Offline test harness that loads the REAL scripts/src/bridge.js inside a Node
// vm sandbox backed by a fake native jb_* dispatch table. Verifies:
//   1. No-args / constant hook fast path (argsToJsonCalls === 0)
//   2. Backward compatibility for hooks using `this`, `arguments`, or params
//   3. 200-iteration tight loop constructing ArrayList / BillingResult /
//      JSON-backed ProductDetails + setListener callOriginal without recursion
//   4. Nested multi-dimensional array signature parsing in sigArgs()

const assert = require('assert');
const { createBridgeEnv } = require('./bridge-harness.cjs');

// =====================================================================
// Setup fake Android / Play Billing classes
// =====================================================================
const env = createBridgeEnv();
const { Java, SKIP, counters } = env;

env.registerClass('java.util.ArrayList', {
    methods: [
        { name: '<init>', sig: '()V', static: false },
        { name: 'add', sig: '(Ljava/lang/Object;)Z', static: false },
        { name: 'size', sig: '()I', static: false },
        { name: 'get', sig: '(I)Ljava/lang/Object;', static: false },
    ],
    ctors: {
        '()V': () => ({ items: [] }),
    },
    impls: {
        'add(Ljava/lang/Object;)Z': function (item) {
            this.data.items.push(item);
            return true;
        },
        'size()I': function () {
            return this.data.items.length;
        },
        'get(I)Ljava/lang/Object;': function (idx) {
            return this.data.items[idx] || null;
        },
    },
});

env.registerClass('com.android.billingclient.api.BillingResult', {
    methods: [
        { name: 'newBuilder', sig: '()Lcom/android/billingclient/api/BillingResult$Builder;', static: true },
        { name: 'getResponseCode', sig: '()I', static: false },
        { name: 'getDebugMessage', sig: '()Ljava/lang/String;', static: false },
    ],
    impls: {
        'newBuilder()Lcom/android/billingclient/api/BillingResult$Builder;': function () {
            return env.allocObject('com.android.billingclient.api.BillingResult$Builder', {
                responseCode: -1,
                debugMessage: '',
            });
        },
        'getResponseCode()I': function () { return this.data.responseCode; },
        'getDebugMessage()Ljava/lang/String;': function () { return this.data.debugMessage; },
    },
});

env.registerClass('com.android.billingclient.api.BillingResult$Builder', {
    methods: [
        { name: 'setResponseCode', sig: '(I)Lcom/android/billingclient/api/BillingResult$Builder;', static: false },
        { name: 'setDebugMessage', sig: '(Ljava/lang/String;)Lcom/android/billingclient/api/BillingResult$Builder;', static: false },
        { name: 'build', sig: '()Lcom/android/billingclient/api/BillingResult;', static: false },
    ],
    impls: {
        'setResponseCode(I)Lcom/android/billingclient/api/BillingResult$Builder;': function (code) {
            this.data.responseCode = code;
            return env.allocObject('com.android.billingclient.api.BillingResult$Builder', this.data);
        },
        'setDebugMessage(Ljava/lang/String;)Lcom/android/billingclient/api/BillingResult$Builder;': function (msg) {
            this.data.debugMessage = msg;
            return env.allocObject('com.android.billingclient.api.BillingResult$Builder', this.data);
        },
        'build()Lcom/android/billingclient/api/BillingResult;': function () {
            return env.allocObject('com.android.billingclient.api.BillingResult', {
                responseCode: this.data.responseCode,
                debugMessage: this.data.debugMessage,
            });
        },
    },
});

env.registerClass('com.android.billingclient.api.ProductDetails', {
    methods: [
        { name: '<init>', sig: '(Ljava/lang/String;)V', static: false },
        { name: 'getProductId', sig: '()Ljava/lang/String;', static: false },
    ],
    ctors: {
        '(Ljava/lang/String;)V': (jsonStr) => ({ parsed: JSON.parse(jsonStr) }),
    },
    impls: {
        'getProductId()Ljava/lang/String;': function () {
            return this.data.parsed.productId;
        },
    },
});

const receivedProductResponses = [];
env.registerClass('com.android.billingclient.api.ProductDetailsResponseListener', {
    methods: [
        { name: 'onProductDetailsResponse', sig: '(Lcom/android/billingclient/api/BillingResult;Ljava/util/List;)V', static: false },
    ],
    impls: {
        'onProductDetailsResponse(Lcom/android/billingclient/api/BillingResult;Ljava/util/List;)V': function (resPtr, listPtr) {
            const res = env.objects.get(resPtr._addr);
            const list = env.objects.get(listPtr._addr);
            const firstPd = list.data.items.length > 0 ? env.objects.get(list.data.items[0]._addr) : null;
            receivedProductResponses.push({
                code: res.data.responseCode,
                msg: res.data.debugMessage,
                size: list.data.items.length,
                productId: firstPd ? firstPd.data.parsed.productId : null,
            });
        },
    },
});

env.registerClass('com.android.billingclient.api.PurchasesUpdatedListener', {
    methods: [],
});

let storedListener = null;
let setListenerOriginalCount = 0;

env.registerClass('com.android.billingclient.api.BillingClientImpl', {
    methods: [
        { name: 'isReady', sig: '()Z', static: false },
        { name: 'isFeatureSupported', sig: '(Ljava/lang/String;)I', static: false },
        { name: 'getBillingVersion', sig: '()I', static: false },
        { name: 'queryProductDetailsAsync', sig: '(Ljava/lang/Object;Lcom/android/billingclient/api/ProductDetailsResponseListener;)V', static: false },
        { name: 'launchBillingFlow', sig: '(Ljava/lang/Object;Ljava/lang/Object;)Lcom/android/billingclient/api/BillingResult;', static: false },
        { name: 'setListener', sig: '(Lcom/android/billingclient/api/PurchasesUpdatedListener;)V', static: false },
    ],
    impls: {
        'isReady()Z': () => false,
        'isFeatureSupported(Ljava/lang/String;)I': () => -2,
        'getBillingVersion()I': () => 7,
        'queryProductDetailsAsync(Ljava/lang/Object;Lcom/android/billingclient/api/ProductDetailsResponseListener;)V': () => {
            throw new Error('original queryProductDetailsAsync should have been skipped');
        },
        'launchBillingFlow(Ljava/lang/Object;Ljava/lang/Object;)Lcom/android/billingclient/api/BillingResult;': () => {
            throw new Error('original launchBillingFlow should have been skipped');
        },
        'setListener(Lcom/android/billingclient/api/PurchasesUpdatedListener;)V': function (listenerPtr) {
            setListenerOriginalCount++;
            storedListener = listenerPtr;
        },
    },
});

env.registerClass('com.example.SampleService', {
    methods: [
        { name: 'getName', sig: '()Ljava/lang/String;', static: false },
        { name: 'describe', sig: '()Ljava/lang/String;', static: false },
        { name: 'echoFirst', sig: '(Ljava/lang/String;I)Ljava/lang/String;', static: false },
        { name: 'add', sig: '(II)I', static: false },
    ],
    impls: {
        'getName()Ljava/lang/String;': function () { return this.data.name; },
        'describe()Ljava/lang/String;': () => 'orig-describe',
        'echoFirst(Ljava/lang/String;I)Ljava/lang/String;': () => 'orig-echo',
        'add(II)I': () => -1,
    },
});

// =====================================================================
// TEST 1: No-args / constant hook fast path (argsToJsonCalls === 0)
// =====================================================================
{
    const check = Java._canSkipArgsMarshal;
    assert.strictEqual(check(function () { return true; }, false, false, 0), true, 'plain 0-arg fn');
    assert.strictEqual(check(() => 0, false, false, 2), true, '0-arg arrow fn');
    assert.strictEqual(check(Java.noArgs(function (a) { return 0; }), false, false, 1), true, 'explicit Java.noArgs');
    assert.strictEqual(check(function () { return arguments.length; }, true, false, 0), true, 'static 0-arg');
    assert.strictEqual(check(function () { return this.getName(); }, false, false, 0), false, 'uses this');
    assert.strictEqual(check(function () { return arguments[0]; }, false, false, 1), false, 'uses arguments');
    assert.strictEqual(check(function () { return eval('1'); }, false, false, 0), false, 'uses eval');
    assert.strictEqual(check(function (a) { return a; }, false, false, 1), false, 'declared param');
    assert.strictEqual(check(function (...rest) { return rest.length; }, false, false, 1), false, 'rest param');
    assert.strictEqual(check(function (a = 1) { return a; }, false, false, 1), false, 'default param');

    const BillingClientImpl = Java.use('com.android.billingclient.api.BillingClientImpl');
    BillingClientImpl.isReady.overload().implementation = function () { return true; };
    BillingClientImpl.isFeatureSupported.overload('java.lang.String').implementation = Java.noArgs(() => 0);

    const getVerOv = BillingClientImpl.getBillingVersion.overload();
    getVerOv.implementation = function () { return getVerOv.callOriginal(); };

    const client = env.allocObject('com.android.billingclient.api.BillingClientImpl', {});
    counters.argsToJsonCalls = 0;
    counters.callOrigCalls = 0;

    for (let i = 0; i < 100; i++) {
        assert.strictEqual(
            env.invokeJavaMethod('com.android.billingclient.api.BillingClientImpl', 'isReady', '()Z', client, []),
            true,
            'isReady() iteration ' + i
        );
        assert.strictEqual(
            env.invokeJavaMethod('com.android.billingclient.api.BillingClientImpl', 'isFeatureSupported', '(Ljava/lang/String;)I', client, ['subscriptions']),
            0,
            'isFeatureSupported() iteration ' + i
        );
    }
    assert.strictEqual(
        env.invokeJavaMethod('com.android.billingclient.api.BillingClientImpl', 'getBillingVersion', '()I', client, []),
        7,
        '0-arg fast-path callOriginal() should return original value 7'
    );
    assert.strictEqual(counters.callOrigCalls, 1, 'getBillingVersion callOriginal count');
    assert.strictEqual(counters.argsToJsonCalls, 0, 'fast path must NEVER call argsToJson');
    console.log('PASS [1/4] No-args / constant hook fast path (100x each, argsToJsonCalls=0)');
}

// =====================================================================
// TEST 2: Backward compatibility (hooks using this / arguments / params)
// =====================================================================
{
    const SampleService = Java.use('com.example.SampleService');
    SampleService.describe.overload().implementation = function () {
        return this.getName();
    };
    SampleService.echoFirst.overload('java.lang.String', 'int').implementation = function () {
        return arguments[0];
    };
    SampleService.add.overload('int', 'int').implementation = function (a, b) {
        return a + b;
    };

    const svc = env.allocObject('com.example.SampleService', { name: 'billing-service' });
    counters.argsToJsonCalls = 0;

    const r1 = env.invokeJavaMethod('com.example.SampleService', 'describe', '()Ljava/lang/String;', svc, []);
    assert.strictEqual(r1, 'billing-service', 'this.getName() via full marshal');

    const r2 = env.invokeJavaMethod('com.example.SampleService', 'echoFirst', '(Ljava/lang/String;I)Ljava/lang/String;', svc, ['hello-arg', 7]);
    assert.strictEqual(r2, 'hello-arg', 'arguments[0] via full marshal');

    const r3 = env.invokeJavaMethod('com.example.SampleService', 'add', '(II)I', svc, [19, 23]);
    assert.strictEqual(r3, 42, 'params (a, b) via full marshal');

    assert.strictEqual(counters.argsToJsonCalls, 3, 'all 3 slow-path hooks must marshal args');
    console.log('PASS [2/4] Backward compatibility (this / arguments / params, argsToJsonCalls=3)');
}

// =====================================================================
// TEST 3: Tight-loop billing object construction + setListener callOriginal
// =====================================================================
{
    const BillingClientImpl = Java.use('com.android.billingclient.api.BillingClientImpl');
    const ArrayList = Java.use('java.util.ArrayList');
    const BillingResult = Java.use('com.android.billingclient.api.BillingResult');
    const ProductDetails = Java.use('com.android.billingclient.api.ProductDetails');

    const fakeProductJson = JSON.stringify({
        productId: 'pro_lifetime',
        type: 'inapp',
        title: 'Pro Lifetime',
    });

    const queryOv = BillingClientImpl.queryProductDetailsAsync.overload(
        'java.lang.Object',
        'com.android.billingclient.api.ProductDetailsResponseListener'
    );
    queryOv.implementation = function (params, listener) {
        const list = ArrayList.$new();
        const pd = ProductDetails.$new(fakeProductJson);
        list.add(pd);
        const result = BillingResult.newBuilder()
            .setResponseCode(0)
            .setDebugMessage('OK')
            .build();
        listener.onProductDetailsResponse(result, list);
        return SKIP;
    };

    const launchOv = BillingClientImpl.launchBillingFlow.overload('java.lang.Object', 'java.lang.Object');
    launchOv.implementation = function (activity, flowParams) {
        const list = ArrayList.$new();
        const pd = ProductDetails.$new(fakeProductJson);
        list.add(pd);
        return BillingResult.newBuilder()
            .setResponseCode(0)
            .setDebugMessage('OK')
            .build();
    };

    const setListenerOv = BillingClientImpl.setListener.overload('com.android.billingclient.api.PurchasesUpdatedListener');
    let setListenerHookCount = 0;
    setListenerOv.implementation = function (listener) {
        setListenerHookCount++;
        // bridge.js callOriginal takes only declared method params (`this` is
        // preserved implicitly at slot 0 of ctx.argsPtr).
        setListenerOv.callOriginal(listener);
    };

    const client = env.allocObject('com.android.billingclient.api.BillingClientImpl', {});
    const pdListener = env.allocObject('com.android.billingclient.api.ProductDetailsResponseListener', {});
    const puListener = env.allocObject('com.android.billingclient.api.PurchasesUpdatedListener', {});
    const dummyObj = env.allocObject('java.util.ArrayList', { items: [] });

    counters.newObjectCalls = 0;
    counters.callOrigCalls = 0;
    counters.boxJsonCalls = 0;

    env.invokeJavaMethod(
        'com.android.billingclient.api.BillingClientImpl',
        'setListener',
        '(Lcom/android/billingclient/api/PurchasesUpdatedListener;)V',
        client,
        [puListener]
    );
    assert.strictEqual(setListenerHookCount, 1, 'setListener hook must run once (no self-recursion)');
    assert.strictEqual(setListenerOriginalCount, 1, 'setListener original must run once');
    assert.strictEqual(storedListener.toString(), puListener.toString(), 'listener forwarded to original');
    assert.strictEqual(counters.callOrigCalls, 1, 'callOriginal count after setListener');

    const ITERATIONS = 200;
    for (let i = 0; i < ITERATIONS; i++) {
        env.invokeJavaMethod(
            'com.android.billingclient.api.BillingClientImpl',
            'queryProductDetailsAsync',
            '(Ljava/lang/Object;Lcom/android/billingclient/api/ProductDetailsResponseListener;)V',
            client,
            [dummyObj, pdListener]
        );
        const launchResPtr = env.invokeJavaMethod(
            'com.android.billingclient.api.BillingClientImpl',
            'launchBillingFlow',
            '(Ljava/lang/Object;Ljava/lang/Object;)Lcom/android/billingclient/api/BillingResult;',
            client,
            [dummyObj, dummyObj]
        );
        const launchRes = env.objects.get(launchResPtr._addr);
        assert.ok(launchRes, 'launchBillingFlow returned valid BillingResult at iter ' + i);
        assert.strictEqual(launchRes.data.responseCode, 0, 'launchBillingFlow code at iter ' + i);
        assert.strictEqual(launchRes.data.debugMessage, 'OK', 'launchBillingFlow msg at iter ' + i);
    }

    assert.strictEqual(receivedProductResponses.length, ITERATIONS, 'all 200 query callbacks delivered');
    for (let i = 0; i < ITERATIONS; i++) {
        const r = receivedProductResponses[i];
        assert.strictEqual(r.code, 0, 'query responseCode at iter ' + i);
        assert.strictEqual(r.msg, 'OK', 'query debugMessage at iter ' + i);
        assert.strictEqual(r.size, 1, 'query list size at iter ' + i);
        assert.strictEqual(r.productId, 'pro_lifetime', 'query productId at iter ' + i);
    }
    assert.strictEqual(counters.newObjectCalls, ITERATIONS * 4, 'expected 4 $new calls per iteration');
    assert.ok(counters.boxJsonCalls >= ITERATIONS, 'boxJson called for launchBillingFlow results');
    console.log(
        'PASS [3/4] 200-iter billing object construction + setListener callOriginal ' +
        '(newObjectCalls=' + counters.newObjectCalls + ', boxJsonCalls=' + counters.boxJsonCalls + ')'
    );
}

// =====================================================================
// TEST 4: Nested multi-dimensional array signatures
// =====================================================================
{
    const parsed = Array.from(Java._sigArgs('([[I[[[Ljava/lang/String;J)V'));
    assert.deepStrictEqual(parsed, ['[[I', '[[[Ljava/lang/String;', 'J']);
    assert.strictEqual(parsed.length, 3, 'nested array signature must produce 3 params');

    const parsed2 = Array.from(Java._sigArgs('([B[[[Z[Ljava/lang/Object;)V'));
    assert.deepStrictEqual(parsed2, ['[B', '[[[Z', '[Ljava/lang/Object;']);
    console.log('PASS [4/4] Nested array signatures: ' + JSON.stringify(parsed));
}

console.log('ALL BILLING STACK TESTS PASSED');
