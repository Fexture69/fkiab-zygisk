package qzx.hlp;

import org.luckypray.dexkit.DexKitBridge;
import org.luckypray.dexkit.query.FindClass;
import org.luckypray.dexkit.query.FindMethod;
import org.luckypray.dexkit.query.matchers.ClassMatcher;
import org.luckypray.dexkit.query.matchers.MethodMatcher;
import org.luckypray.dexkit.query.matchers.MethodsMatcher;
import org.luckypray.dexkit.result.ClassData;
import org.luckypray.dexkit.result.ClassDataList;
import org.luckypray.dexkit.result.MethodData;
import org.luckypray.dexkit.result.MethodDataList;

import java.lang.reflect.Method;
import java.security.PublicKey;

// Port of MainModule's DexKit discovery + hook installation.
// Native calls Hooker.startBilling(apkPaths, appCl) -> this.
public final class IabModule {

    private static boolean sStarted;

    private IabModule() {}

    public static synchronized void start(String[] apkPaths, ClassLoader appCl,
                                          android.app.Application app) {
        if (sStarted) {
            Hooker.log("IabModule: already started");
            return;
        }
        sStarted = true;
        Hooker.log("IabModule start apks=" + (apkPaths == null ? 0 : apkPaths.length)
                + " app=" + app);

        // The reference captured this from its Application.onCreate hook; the
        // bridge already waited for ActivityThread.currentApplication(), so we
        // are handed the instance directly (no hook to race with).
        Dispatch.app = app;

        DexKitBridge bridge = null;
        try {
            bridge = DexKitBridge.create(pickApk(apkPaths));
        } catch (Throwable t) {
            Hooker.log("IabModule: DexKitBridge.create failed: " + t);
        }
        if (bridge == null) {
            Hooker.log("IabModule: no bridge, aborting");
            return;
        }
        Hooker.log("IabModule: dex files=" + bridge.getDexNum());

        try {
            hookOnServiceConnected(appCl, bridge);
        } catch (Throwable t) {
            Hooker.log("IabModule: hookOnServiceConnected failed: " + t);
        }
        try {
            hookPurchaseVerificationMethods(appCl, bridge);
        } catch (Throwable t) {
            Hooker.log("IabModule: hookPurchaseVerificationMethods failed: " + t);
        }
        Hooker.log("IabModule done");
    }

    private static String pickApk(String[] apkPaths) {
        if (apkPaths == null || apkPaths.length == 0) return null;
        for (String p : apkPaths) {
            if (p != null && p.endsWith("base.apk")) return p;
        }
        return apkPaths[0];
    }

    private static void hookOnServiceConnected(ClassLoader appCl, DexKitBridge bridge) {
        FindClass query = FindClass.create().matcher(
                ClassMatcher.create()
                        .addInterface(Strings.android_content_ServiceConnection()));
        ClassDataList classes = bridge.findClass(query);
        Hooker.log("IabModule: " + classes.size() + " ServiceConnection classes");

        for (ClassData cd : classes) {
            for (MethodData md : cd.getMethods()) {
                if (!Strings.onServiceConnected().equals(md.getMethodName())) continue;
                try {
                    Method m = md.getMethodInstance(appCl);
                    int id = Hooker.hook(m, Dispatch.INSTANCE, "onServiceConnected");
                    Hooker.log("IabModule: hook " + cd.getName() + "." + md.getMethodSign()
                            + " id=" + id);
                } catch (Throwable t) {
                    Hooker.log("IabModule: hook failed " + cd.getName() + ": " + t);
                }
            }
        }
    }

    private static void hookPurchaseVerificationMethods(ClassLoader appCl,
                                                        DexKitBridge bridge) {
        // 1
        hookAll(appCl, bridge.findMethod(FindMethod.create().matcher(
                MethodMatcher.create()
                        .returnType(Strings.boolean_())
                        .usingStrings(Strings.Purchase_verification_failed(),
                                      Strings.Base64_decoding_failed()))),
                "retTrue");

        // 2
        hookAll(appCl, bridge.findMethod(FindMethod.create().matcher(
                MethodMatcher.create()
                        .returnType(Strings.boolean_())
                        .paramTypes(PublicKey.class, String.class, String.class)
                        .invokeMethods(MethodsMatcher.create().add(
                                MethodMatcher.create()
                                        .name(Strings.getInstance())
                                        .paramTypes(String.class))))),
                "retTrue");

        // 3
        hookAll(appCl, bridge.findMethod(FindMethod.create().matcher(
                MethodMatcher.create()
                        .returnType(Strings.java_lang_Boolean())
                        .paramTypes(PublicKey.class, String.class, String.class)
                        .invokeMethods(MethodsMatcher.create().add(
                                MethodMatcher.create()
                                        .name(Strings.getInstance())
                                        .paramTypes(String.class))))),
                "retBooleanTrue");

        // 4 — plain reflection, the class only exists in the Bazaar SDK.
        try {
            Class<?> verifier = Class.forName(
                    Strings.ir_cafebazaar_poolakey_security_PurchaseVerifier(), false, appCl);
            Method verify = verifier.getDeclaredMethod(Strings.verify(),
                    PublicKey.class, String.class, String.class);
            int id = Hooker.hook(verify, Dispatch.INSTANCE, "retTrue");
            Hooker.log("IabModule: poolakey verify hook id=" + id);
        } catch (Throwable ignored) {
        }

        // 5
        hookFirst(appCl, bridge, MethodMatcher.create()
                .name(Strings.getError())
                .returnType(Strings.java_lang_Exception())
                .paramCount(0)
                .declaredClass(Strings.com_ea_nimble_mtx_googleplay_GooglePlayTransaction()),
                "retNull");

        // 6
        hookFirst(appCl, bridge, MethodMatcher.create()
                .name(Strings.getConfigValueAsString())
                .returnType(Strings.java_lang_String())
                .paramTypes(Strings.java_lang_String())
                .declaredClass(Strings.com_ea_nimble_NimbleApplicationConfiguration()),
                "getConfigValueAsString");

        // 7
        hookFirst(appCl, bridge, MethodMatcher.create()
                .name(Strings.UnitySendMessage())
                .returnType(Strings.void_())
                .paramTypes(Strings.java_lang_String(), Strings.java_lang_String(),
                            Strings.java_lang_String())
                .declaredClass(Strings.com_unity3d_player_UnityPlayer()),
                "unitySendMessage");
    }

    private static void hookAll(ClassLoader appCl, MethodDataList methods, String cbName) {
        for (MethodData md : methods) {
            try {
                Method m = md.getMethodInstance(appCl);
                int id = Hooker.hook(m, Dispatch.INSTANCE, cbName);
                Hooker.log("IabModule: hook " + md.getClassName() + "." + md.getMethodSign()
                        + " cb=" + cbName + " id=" + id);
            } catch (Throwable t) {
                Hooker.log("IabModule: hook failed " + md.getName() + ": " + t);
            }
        }
    }

    // Reference uses `.singleOrNull()` — only hook when the query is unambiguous.
    private static void hookFirst(ClassLoader appCl, DexKitBridge bridge,
                                  MethodMatcher matcher, String cbName) {
        MethodDataList found = bridge.findMethod(FindMethod.create().matcher(matcher));
        if (found.size() != 1) {
            Hooker.log("IabModule: query for " + cbName + " matched " + found.size());
            return;
        }
        hookAll(appCl, found, cbName);
    }
}
