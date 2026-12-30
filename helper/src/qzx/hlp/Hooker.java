package qzx.hlp;

import java.lang.reflect.InvocationTargetException;
import java.lang.reflect.Method;

public class Hooker {
    public static final Object ORIG = new Object();
    public volatile Method backup;
    public int hookId;
    public boolean isStatic;
    public char returnType = 'V';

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

    private Object defaultReturnValue() {
        switch (returnType) {
            case 'Z': return Boolean.FALSE;
            case 'B': return (byte) 0;
            case 'C': return (char) 0;
            case 'S': return (short) 0;
            case 'I': return 0;
            case 'J': return 0L;
            case 'F': return 0.0f;
            case 'D': return 0.0d;
            default:  return null;
        }
    }

    public Object callback(Object[] args) throws Throwable {
        // Native side guarantee (jni/java_bridge.cpp, Hooker_onCall): onCall
        // does not return ORIG until entry->backup is published AND the
        // Hooker.backup field has been set, so `backup` is non-null here.
        // The install latch is why the old spin-wait is gone: an early call
        // blocks in onCall and then runs the real original, instead of
        // falling through to a fabricated default return.
        Object r = onCall(hookId, args);
        if (r != ORIG) return r;

        Method b = backup;
        if (b == null) {
            // Unreachable by construction. If it ever happens, run the app's
            // method as a no-op would be wrong, but so would recursing into a
            // null Method; log once and return the type's zero/null so the
            // app at least sees a defined value.
            log("Hooker[" + hookId + "]: INVARIANT BROKEN, backup null after onCall returned ORIG");
            return defaultReturnValue();
        }
        try {
            if (isStatic) return b.invoke(null, args);
            if (args == null || args.length == 0) {
                // Unreachable: a non-static hook frame always carries `this`
                // at slot 0 (lsplant.cc pushes the receiver for every
                // !is_static target). Guard anyway so a bug there becomes a
                // log line instead of an ArrayIndexOutOfBoundsException thrown
                // out of a hooked ART frame.
                log("Hooker[" + hookId + "]: instance hook with empty args array");
                return defaultReturnValue();
            }
            Object recv = args[0];
            Object[] rest = new Object[args.length - 1];
            System.arraycopy(args, 1, rest, 0, rest.length);
            return b.invoke(recv, rest);
        } catch (InvocationTargetException e) {
            throw e.getCause();
        }
    }
}
