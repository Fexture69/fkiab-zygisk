// demo app script: com.gamestar.perfectpiano hooks (test target)

function getContext() {
    var ActivityThread = Java.use('android.app.ActivityThread');
    var app = ActivityThread.currentApplication.callStatic();
    if (!app) throw new Error('currentApplication is null');
    // methodsJson is declared-only; getApplicationContext is declared on
    // ContextWrapper. Instance call resolves via GetObjectClass runtime lookup.
    return Java.use('android.content.ContextWrapper').getApplicationContext.call(app);
}

function toast(text, ctx) {
    var Toast = Java.use('android.widget.Toast');
    var c = ctx || getContext();
    var t = Toast.makeText.overload('android.content.Context', 'java.lang.CharSequence', 'int')
        .callStatic(c, text, Toast.LENGTH_SHORT.value);
    Toast.show.call(t);
    console.log('toast shown: ' + text);
}

try {
    const LearnMode = Java.use('com.gamestar.perfectpiano.learn.LearnModeActivity');
    const onCreate = LearnMode.onCreate.overload('android.os.Bundle');
    onCreate.implementation = function (bundle) {
        console.log('HOOK LearnModeActivity.onCreate fired, this=' + this);
        toast('hello world!', this);
        try {
            const AT = Java.use('android.app.ActivityThread');
            console.log('probe currentApplication=' + AT.currentApplication.callStatic());
        } catch (pe) {
            console.log('probe currentApplication threw: ' + pe);
        }
        return onCreate.callOriginal(bundle);
    };
} catch (e) {
    console.log('LearnMode hook setup failed: ' + e);
}

try {
    const SpriteImageCache = Java.use('com.gamestar.opengl.components.SpriteImageCache');
    const addImageCache = SpriteImageCache.addImageCache
        .overload('android.content.Context', 'java.lang.String');
    addImageCache.implementation = function (context, str) {
        console.log('HOOK SpriteImageCache.addImageCache fired, str=' + str + ' this=' + this);
        return addImageCache.callOriginal(context, str);
    };
} catch (e) {
    console.log('SpriteImageCache hook setup failed: ' + e);
}

try {
    const Log = Java.use('android.util.Log');
    const ov = Log.d.overload('java.lang.String', 'java.lang.String');
    const r = ov.callStatic('GJ', 'static call ok');
    console.log('static Log.d -> ' + r);
} catch (e) {
    console.log('static call test failed: ' + e);
}

// DexKit-from-JS example/test: drives the Kotlin API through the
// bridge exactly like the frida-java-bridge example scripts: factory lookup,
// query building with Java.array varargs, result iteration via forwarded
// List methods, overload resolution from MethodData. Creates its own
// DexKitBridge for the apk and closes it when done.
try {
    const FKIAB = findFactoryByClassName('org.luckypray.dexkit.result.MethodData');
    if (!FKIAB) throw new Error('dexkit classes not visible via bridge loader');
    const MethodData = FKIAB.use('org.luckypray.dexkit.result.MethodData');

    const ctx = getContext();
    const path = Java.use('android.content.ContextWrapper').getPackageCodePath.call(ctx);
    console.log('dexkit apk: ' + path);

    const DexKitBridge = FKIAB.use('org.luckypray.dexkit.DexKitBridge');
    const bridge = DexKitBridge.create(path);
    if (!bridge) throw new Error('DexKitBridge.create failed');

    // FindClass: known class must be discoverable.
    const ClassMatcher = FKIAB.use('org.luckypray.dexkit.query.matchers.ClassMatcher');
    const FindClass = FKIAB.use('org.luckypray.dexkit.query.FindClass');
    const cm = ClassMatcher.create()
        .className('com.gamestar.perfectpiano.learn.LearnModeActivity');
    const classResults = bridge.findClass(FindClass.create().matcher(cm));
    const nClasses = classResults.size();
    if (nClasses < 1) throw new Error('FindClass found ' + nClasses + ' classes');
    const classData = Java.cast(classResults.get(0),
        FKIAB.use('org.luckypray.dexkit.result.ClassData'));
    const foundCls = classData.getName();
    if (foundCls !== 'com.gamestar.perfectpiano.learn.LearnModeActivity')
        throw new Error('FindClass wrong result: ' + foundCls);
    console.log('dexkit FindClass ok: ' + foundCls);

    // FindMethod: discover the known onCreate and verify its data.
    const MethodMatcher = FKIAB.use('org.luckypray.dexkit.query.matchers.MethodMatcher');
    const FindMethod = FKIAB.use('org.luckypray.dexkit.query.FindMethod');
    const mm = MethodMatcher.create()
        .declaredClass('com.gamestar.perfectpiano.learn.LearnModeActivity')
        .name('onCreate');
    const results = bridge.findMethod(FindMethod.create().matcher(mm));
    const n = results.size();
    if (n < 1) throw new Error('FindMethod found ' + n + ' methods');
    let methodData = null;
    let wantSign = null;
    for (let i = 0; i < n; i++) {
        const md = Java.cast(results.get(i), MethodData);
        const sign = md.getMethodSign();
        console.log('dexkit hit: ' + md.getClassName() + '.' + md.getMethodName() + sign);
        if (sign === '(Landroid/os/Bundle;)V') { methodData = md; wantSign = sign; }
    }
    if (!methodData) throw new Error('onCreate(Bundle) not among ' + n + ' hits');

    // Resolve the overload the example way: MethodData -> Java.use(...).overload(...)
    const paramNames = methodData.getParamTypeNames();
    const types = [];
    for (let i = 0; i < paramNames.size(); i++) types.push(paramNames.get(i));
    const targetCls = Java.use(methodData.getClassName());
    const group = targetCls[methodData.getMethodName()];
    const resolved = group.overload.apply(group, types);
    if (resolved.sig !== wantSign)
        throw new Error('overload sig mismatch: ' + resolved.sig + ' != ' + wantSign);
    console.log('dexkit overload resolved: ' + methodData.getClassName() + '.' +
        methodData.getMethodName() + resolved.sig);
    // No second hook here: onCreate is already hooked by the demo above.

    // usingStrings probe (example-style varargs via Java.array).
    const strings = Java.array('java.lang.String', ['LearnModeActivity']);
    const sm = MethodMatcher.create().usingStrings(strings);
    const strResults = bridge.findMethod(FindMethod.create().matcher(sm));
    console.log('dexkit usingStrings(LearnModeActivity) -> ' + strResults.size() + ' methods');

    bridge.close();
    console.log('dexkit test ok');
} catch (e) {
    console.log('dexkit test failed: ' + e);
}

console.log('perfectpiano app script loaded');
