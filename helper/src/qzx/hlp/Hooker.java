package qzx.hlp;

import java.lang.reflect.InvocationTargetException;
import java.lang.reflect.Method;

public class Hooker {
    public static final Object ORIG = new Object();
    public Method backup;
    public int hookId;
    public boolean isStatic;

    public static native Object onCall(int hookId, Object[] args);

    // Registered by the bridge as qzx.hlp.Hooker.hook / .log.
    public static native int hook(Method target, Object handler, String cbName);

    public static native void log(String msg);

    // Native entry point (the bridge only ever has to reach qzx.hlp.Hooker,
    // which it already holds a class ref for).
    public static void startBilling(String[] apkPaths, ClassLoader appCl,
                                    android.app.Application app) {
        IabModule.start(apkPaths, appCl, app);
    }

    public Object callback(Object[] args) throws Throwable {
        Object r = onCall(hookId, args);
        if (r != ORIG) return r;
        Method b = backup;
        // The hook trampoline can become live an instant before the bridge
        // stores the backup Method on this instance; spin briefly so we
        // never observe backup==null after onCall returned ORIG.
        for (int i = 0; b == null && i < 100000; i++) {
            Thread.yield();
            b = backup;
        }
        if (b == null) return null;
        try {
            if (isStatic) return b.invoke(null, args);
            Object recv = args[0];
            Object[] rest = new Object[args.length - 1];
            System.arraycopy(args, 1, rest, 0, rest.length);
            return b.invoke(recv, rest);
        } catch (InvocationTargetException e) {
            throw e.getCause();
        }
    }
}
