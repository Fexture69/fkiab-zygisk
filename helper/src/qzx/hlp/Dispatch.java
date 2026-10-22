package qzx.hlp;

import android.app.Application;
import android.content.ComponentName;
import android.os.IBinder;
import android.content.SharedPreferences;

import org.json.JSONObject;

import java.util.HashMap;
import java.util.Map;

// Every lsplant callback for the Java port lands here. The bridge calls
// `handler.<cbName>(Object[])` and interprets the result exactly like
// Hooker.callback: returning Hooker.ORIG runs the original (with args
// possibly mutated in place), anything else replaces the result.
//
// For instance methods args[0] is `this`; static methods have no `this`.
// Each method derives its parameter base from args.length so it works for
// either case.
public final class Dispatch {

    public static final Dispatch INSTANCE = new Dispatch();

    /** Application instance captured from Application.onCreate. */
    public static volatile Application app;

    private Dispatch() {}

    // void onServiceConnected(ComponentName, IBinder)
    public Object onServiceConnected(Object[] args) {
        if (args == null || args.length < 2) return Hooker.ORIG;
        int base = args.length - 2;
        if (base < 0) return Hooker.ORIG;

        if (!(args[base] instanceof ComponentName) || !(args[base + 1] instanceof IBinder)) {
            return Hooker.ORIG;
        }
        ComponentName componentName = (ComponentName) args[base];
        IBinder realBinder = (IBinder) args[base + 1];

        String pkg = componentName.getPackageName();
        String cls = componentName.getClassName();
        Hooker.log("onServiceConnected pkg=" + pkg + " cls=" + cls
                + " binder=" + realBinder.getClass().getName());

        boolean isGoogle = Strings.com_android_vending().equals(pkg)
                && Strings.com_google_android_finsky_billing_iab_InAppBillingService().equals(cls);
        boolean isBazaar = !isGoogle
                && Strings.com_farsitel_bazaar().equals(pkg)
                && Strings.com_farsitel_bazaar_inappbilling_service_InAppBillingService().equals(cls);
        boolean isMyket = !isGoogle && !isBazaar
                && Strings.ir_mservices_market().equals(pkg)
                && Strings.ir_mservices_market_service_InAppBillingService().equals(cls);

        if (!isGoogle && !isBazaar && !isMyket) return Hooker.ORIG;

        Application application = app;
        if (application == null) {
            Hooker.log("onServiceConnected: Application not captured yet, passing through");
            return Hooker.ORIG;
        }

        args[base + 1] = new FakeBinder(realBinder, application, isGoogle);
        return Hooker.ORIG;
    }

    // boolean verification hooks
    public Object retTrue(Object[] args) {
        return Boolean.TRUE;
    }

    // Boolean verification hooks
    public Object retBooleanTrue(Object[] args) {
        return java.lang.Boolean.TRUE;
    }

    // getError(): Exception
    public Object retNull(Object[] args) {
        return null;
    }

    // getConfigValueAsString(String): String
    public Object getConfigValueAsString(Object[] args) {
        if (args == null || args.length < 1) return Hooker.ORIG;
        Object key = args[args.length - 1];
        if (Strings.com_ea_nimble_mtx_enableVerification().equals(key)) return Strings._false();
        if (Strings.com_ea_nimble_mtx_reportingEnabled().equals(key)) return Strings._false();
        return Hooker.ORIG;
    }

    // UnityPlayer.UnitySendMessage(String, String, String)
    public Object unitySendMessage(Object[] args) {
        if (args == null || args.length < 3) return Hooker.ORIG;
        int base = args.length - 3;
        if (base < 0) return Hooker.ORIG;

        if (!(args[base] instanceof String) || !(args[base + 1] instanceof String)
                || !(args[base + 2] instanceof String)) {
            return Hooker.ORIG;
        }
        String arg1 = (String) args[base];
        String arg2 = (String) args[base + 1];
        String arg3 = (String) args[base + 2];

        if (!Strings.Appsflyer().equals(arg1)
                || !Strings.didReceivePurchaseRevenueValidationInfo().equals(arg2)) {
            return Hooker.ORIG;
        }

        try {
            JSONObject json = new JSONObject(arg3);
            String success = json.getString(Strings.success());
            String token = json.getString(Strings.token());
            if (!Strings._false().equals(success)) return Hooker.ORIG;

            Application application = app;
            if (application == null) return Hooker.ORIG;
            SharedPreferences prefs =
                    application.getSharedPreferences(Strings.fuck_iab(),
                            Application.MODE_PRIVATE);
            String stored = prefs.getString(token, "");
            if (stored == null || stored.isEmpty()) return Hooker.ORIG;

            JSONObject storedJson;
            try {
                storedJson = new JSONObject(stored);
            } catch (Exception e) {
                return Hooker.ORIG;
            }

            Map<String, Object> map = new HashMap<>();
            Map<String, Object> map2 = new HashMap<>();
            map.put(Strings.token(), token);
            map.put(Strings.success(), Strings._true());

            map2.put(Strings.productId(), storedJson.getString(Strings.productId()));
            map2.put(Strings.purchaseState(), storedJson.getInt(Strings.purchaseState()));
            map2.put(Strings.kind(), Strings.inapp());
            try {
                map2.put(Strings.purchaseTimeMillis(),
                        storedJson.getString(Strings.purchaseTime()));
            } catch (Exception e) {
                map2.put(Strings.purchaseTimeMillis(),
                        String.valueOf(System.currentTimeMillis()));
            }
            map2.put(Strings.consumptionState(), 0);
            try {
                map2.put(Strings.developerPayload(),
                        storedJson.getString(Strings.developerPayload()));
            } catch (Exception e) {
                map2.put(Strings.developerPayload(), Strings.developerPayload());
            }
            map2.put(Strings.orderId(), storedJson.getString(Strings.orderId()));
            map2.put(Strings.purchaseType(), 0);
            map2.put(Strings.acknowledgementState(), 1);
            map2.put(Strings.purchaseToken(), token);
            map2.put(Strings.quantity(), 1);
            map2.put(Strings.obfuscatedExternalAccountId(), Strings.obfuscatedExternalAccountId());
            map2.put(Strings.obfuscatedExternalProfileId(), Strings.obfuscatedExternalProfileId());
            map2.put(Strings.regionCode(), Strings.regionCode());
            map.put(Strings.productPurchase(), map2);

            args[base + 2] = new JSONObject(map).toString();
            return Hooker.ORIG;
        } catch (Exception e) {
            Hooker.log("unitySendMessage: " + e);
            return Hooker.ORIG;
        }
    }
}
