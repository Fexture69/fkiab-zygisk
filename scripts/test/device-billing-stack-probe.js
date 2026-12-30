// name: Device Billing Stack Probe
// description: Stress-tests tight-loop ArrayList, BillingResult, and ProductDetails allocations inside a billing hook
//
// Deployment & verification (replace <pkg> with an allowlisted Play Billing app):
//   adb push scripts/test/device-billing-stack-probe.js /data/local/tmp/device-billing-stack-probe.js
//   adb shell su -c "mkdir -p /data/local/fkiab/scripts/user && mv /data/local/tmp/device-billing-stack-probe.js /data/local/fkiab/scripts/user/<pkg>.js && chmod 644 /data/local/fkiab/scripts/user/<pkg>.js"
//   adb logcat -c
//   adb shell am force-stop <pkg>
//   adb shell monkey -p <pkg> -c android.intent.category.LAUNCHER 1
//   adb logcat -s FKIAB-JS
//
// Cleanup:
//   adb shell su -c "rm -f /data/local/fkiab/scripts/user/<pkg>.js"

"use strict";

Java.perform(function () {
    const TAG = "FKIAB-JS";
    let AndroidLog = null;
    try {
        AndroidLog = Java.use("android.util.Log");
    } catch (_) {
        AndroidLog = null;
    }

    function log(msg) {
        const line = "[billing-stack-probe] " + msg;
        console.log(line);
        if (AndroidLog) {
            try {
                AndroidLog.i(TAG, line);
            } catch (_) { /* ignore */ }
        }
    }

    const ITERATIONS = 200;
    const PROBE_PRODUCT_JSON = JSON.stringify({
        productId: "fkiab_probe_sku",
        type: "inapp",
        title: "FKIAB Probe Item",
        name: "FKIAB Probe Item",
        description: "Stack stress probe item",
        skuDetailsToken: "probe-token",
        oneTimePurchaseOfferDetails: {
            priceAmountMicros: 990000,
            priceCurrencyCode: "USD",
            formattedPrice: "$0.99",
        },
    });

    function runBillingAllocLoop(triggerName) {
        const ArrayList = Java.use("java.util.ArrayList");
        const BillingResult = Java.use("com.android.billingclient.api.BillingResult");
        const ProductDetails = Java.use("com.android.billingclient.api.ProductDetails");

        const t0 = Date.now();
        let builtCount = 0;
        for (let i = 0; i < ITERATIONS; i++) {
            const list = ArrayList.$new();
            const result = BillingResult.newBuilder()
                .setResponseCode(0)
                .setDebugMessage("OK")
                .build();
            const details = ProductDetails.$new(PROBE_PRODUCT_JSON);
            list.add(details);
            if (list.size() !== 1 || result.getResponseCode() !== 0) {
                throw new Error("unexpected allocation state at iteration " + i);
            }
            builtCount++;
        }
        const elapsedMs = Date.now() - t0;
        log(
            "COMPLETE trigger=" + triggerName +
            " iterations=" + builtCount + "/" + ITERATIONS +
            " elapsedMs=" + elapsedMs
        );
    }

    try {
        const BillingClientImpl = Java.use("com.android.billingclient.api.BillingClientImpl");
        const isReadyOv = BillingClientImpl.isReady.overload();
        let probed = false;

        isReadyOv.implementation = function () {
            if (!probed) {
                probed = true;
                try {
                    runBillingAllocLoop("BillingClientImpl.isReady");
                } catch (e) {
                    log("ERROR in probe loop: " + (e && e.stack ? e.stack : e));
                }
            }
            // Safe original dispatch: bridge.js preserves `this` implicitly.
            return isReadyOv.callOriginal();
        };

        log("armed on BillingClientImpl.isReady() (iterations=" + ITERATIONS + ")");
    } catch (e) {
        log("failed to arm BillingClientImpl hook: " + (e && e.stack ? e.stack : e));
    }
});
