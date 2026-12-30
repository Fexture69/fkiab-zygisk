// description: the module's own script: it runs for every allowlisted app, sets up the java bridge and pulls in each app's own script
// modified-at: 04/12/2026 17:45

(() => {
  // src/bridge.js
  function exp(name) {
    if (typeof __JB_ADDR === "object" && __JB_ADDR !== null) {
      const map = {
        jb_freeStr: "freeStr",
        jb_findClass: "findClass",
        jb_methodsJson: "methodsJson",
        jb_fieldsJson: "fieldsJson",
        jb_hookMethodJs: "hookMethodJs",
        jb_hookConstructorJs: "hookConstructorJs",
        jb_unhook: "unhook",
        jb_argsToJson: "argsToJson",
        jb_setArgJson: "setArgJson",
        jb_callOriginalJson: "callOriginalJson",
        jb_boxJson: "boxJson",
        jb_callStaticJson: "callStaticJson",
        jb_callVirtualJson: "callVirtualJson",
        jb_newObjectJson: "newObjectJson",
        jb_getFieldJson: "getFieldJson",
        jb_setFieldJson: "setFieldJson",
        jb_getStaticFieldJson: "getStaticFieldJson",
        jb_setStaticFieldJson: "setStaticFieldJson",
        jb_newArrayJson: "newArrayJson",
        jb_release: "release",
        jb_sigOf: "sigOf",
        jb_isSameObject: "isSameObject",
        jb_newGlobalRef: "newGlobalRef",
        jb_superclassName: "superclassName",
        jb_arrayLength: "arrayLength",
        jb_arrayGetJson: "arrayGetJson",
        jb_arraySetJson: "arraySetJson",
        jb_callSuperJson: "callSuperJson"
      };
      const k = map[name];
      if (k && __JB_ADDR[k]) return ptr(__JB_ADDR[k]);
    }
    if (typeof Module !== "undefined" && typeof Module.getGlobalExportByName === "function") {
      try {
        const g = Module.getGlobalExportByName(name);
        if (g && !g.isNull()) return g;
      } catch (e) {
      }
    }
    const mods = Process.enumerateModules();
    for (let i = 0; i < mods.length; i++) {
      try {
        const p = mods[i].findExportByName(name);
        if (p && !p.isNull()) return p;
      } catch (e) {
      }
    }
    throw new Error("missing export " + name);
  }
  var N = {
    freeStr: new NativeFunction(exp("jb_freeStr"), "void", ["pointer"]),
    findClass: new NativeFunction(exp("jb_findClass"), "pointer", ["pointer"]),
    methodsJson: new NativeFunction(exp("jb_methodsJson"), "pointer", ["pointer"]),
    fieldsJson: new NativeFunction(exp("jb_fieldsJson"), "pointer", ["pointer"]),
    hookMethod: new NativeFunction(exp("jb_hookMethodJs"), "int", ["pointer", "pointer", "pointer", "pointer"]),
    hookCtor: new NativeFunction(exp("jb_hookConstructorJs"), "int", ["pointer", "pointer", "pointer"]),
    unhook: new NativeFunction(exp("jb_unhook"), "int", ["int"]),
    argsToJson: new NativeFunction(exp("jb_argsToJson"), "pointer", ["int", "pointer"]),
    setArgJson: new NativeFunction(exp("jb_setArgJson"), "int", ["int", "pointer", "int", "char", "pointer"]),
    callOrigJson: new NativeFunction(exp("jb_callOriginalJson"), "pointer", ["int", "pointer"]),
    boxJson: new NativeFunction(exp("jb_boxJson"), "pointer", ["char", "pointer"]),
    callStaticJson: new NativeFunction(exp("jb_callStaticJson"), "pointer", ["pointer", "pointer", "pointer", "pointer"]),
    callVirtualJson: new NativeFunction(exp("jb_callVirtualJson"), "pointer", ["pointer", "pointer", "pointer", "pointer"]),
    newObjectJson: new NativeFunction(exp("jb_newObjectJson"), "pointer", ["pointer", "pointer", "pointer"]),
    getFieldJson: new NativeFunction(exp("jb_getFieldJson"), "pointer", ["pointer", "pointer", "pointer"]),
    setFieldJson: new NativeFunction(exp("jb_setFieldJson"), "int", ["pointer", "pointer", "pointer", "pointer"]),
    getStaticFieldJson: new NativeFunction(exp("jb_getStaticFieldJson"), "pointer", ["pointer", "pointer", "pointer"]),
    setStaticFieldJson: new NativeFunction(exp("jb_setStaticFieldJson"), "int", ["pointer", "pointer", "pointer", "pointer"]),
    newArrayJson: new NativeFunction(exp("jb_newArrayJson"), "pointer", ["pointer", "pointer"]),
    release: new NativeFunction(exp("jb_release"), "void", ["pointer"]),
    isSameObject: new NativeFunction(exp("jb_isSameObject"), "int", ["pointer", "pointer"]),
    newGlobalRef: new NativeFunction(exp("jb_newGlobalRef"), "pointer", ["pointer"]),
    superclassName: new NativeFunction(exp("jb_superclassName"), "pointer", ["pointer"]),
    arrayLength: new NativeFunction(exp("jb_arrayLength"), "int", ["pointer"]),
    arrayGetJson: new NativeFunction(exp("jb_arrayGetJson"), "pointer", ["pointer", "int"]),
    arraySetJson: new NativeFunction(exp("jb_arraySetJson"), "int", ["pointer", "int", "pointer"]),
    callSuperJson: new NativeFunction(exp("jb_callSuperJson"), "pointer", ["pointer", "pointer", "pointer", "pointer", "pointer"])
  };
  var HOOK_ERRORS = {
    "-1": "method not found or invalid argument",
    "-2": "hook runtime not ready",
    "-3": "hook slot table full (256 slots in use)",
    "-4": "hooker callback method missing",
    "-5": "hooker allocation failed",
    "-6": "LSPlant hook failed"
  };
  function hookErrorText(code) {
    return HOOK_ERRORS[String(code)] || "code " + code;
  }
  function utf8(s) {
    return Memory.allocUtf8String(String(s));
  }
  function takeStr(p) {
    if (p.isNull()) return null;
    const s = p.readCString();
    N.freeStr(p);
    return s;
  }
  function jstr(s) {
    return JSON.parse(takeStr(s) || "null");
  }
  var PRIM = {
    int: "I",
    boolean: "Z",
    long: "J",
    float: "F",
    double: "D",
    short: "S",
    byte: "B",
    char: "C",
    void: "V"
  };
  function toSig(t) {
    if (PRIM[t]) return PRIM[t];
    if (t.endsWith("[]")) return "[" + toSig(t.slice(0, -2));
    return "L" + t.replace(/\./g, "/") + ";";
  }
  function sigLabel(sig) {
    if (typeof sig === "string") return '"' + sig + '"';
    if (sig === null) return "null";
    if (sig === void 0) return "undefined";
    try {
      return typeof sig + ": " + String(sig);
    } catch (e) {
      return typeof sig;
    }
  }
  function sigArgs(sig) {
    if (typeof sig !== "string" || sig.charAt(0) !== "(") {
      throw new Error('invalid JNI signature (expected "(<args>)<ret>"): ' + sigLabel(sig));
    }
    const n = sig.length;
    const out = [];
    let i = 1;
    for (; ; ) {
      if (i >= n) {
        throw new Error('invalid JNI signature (missing closing ")"): ' + sigLabel(sig));
      }
      if (sig.charAt(i) === ")") return out;
      const start = i;
      while (i < n && sig.charAt(i) === "[") i++;
      if (i >= n) {
        throw new Error("invalid JNI signature (truncated array type): " + sigLabel(sig));
      }
      const c = sig.charAt(i);
      if (c === "L") {
        let j = i + 1;
        while (j < n && sig.charAt(j) !== ";" && sig.charAt(j) !== ")") j++;
        if (j >= n || sig.charAt(j) === ")") {
          throw new Error("invalid JNI signature (unterminated object type): " + sigLabel(sig));
        }
        i = j + 1;
      } else if (c === ")") {
        throw new Error("invalid JNI signature (array without component type): " + sigLabel(sig));
      } else {
        i++;
      }
      out.push(sig.slice(start, i));
    }
  }
  function sigRet(sig) {
    return sig.slice(sig.lastIndexOf(")") + 1);
  }
  function jniTypeToUser(t) {
    for (const k in PRIM) if (PRIM[k] === t) return k;
    if (t.startsWith("[")) return jniTypeToUser(t.slice(1)) + "[]";
    if (t.startsWith("L") && t.endsWith(";")) return t.slice(1, -1).replace(/\//g, ".");
    return t;
  }
  function objectClassOf(sig) {
    if (!sig) return null;
    if (sig.startsWith("L") && sig.endsWith(";")) return sig.slice(1, -1).replace(/\//g, ".");
    if (sig.startsWith("[")) return jniTypeToUser(sig);
    if (sig in PRIM) return null;
    return sig;
  }
  var NULL_HANDLE = ptr(0);
  var JObj = class _JObj {
    constructor(handle, className) {
      this._h = handle;
      this._cls = className || null;
      this._disposed = false;
      this._wb = null;
      const self = this;
      const wb = Script.bindWeak(this, function() {
        if (!self._disposed && !self._h.isNull()) N.release(self._h);
      });
      this._wb = typeof wb === "number" ? wb : null;
      return new Proxy(this, {
        get(target, prop) {
          if (typeof prop !== "string") return target[prop];
          if (Object.prototype.hasOwnProperty.call(target, prop)) return target[prop];
          if (prop in target) {
            const v = target[prop];
            return typeof v === "function" ? v.bind(target) : v;
          }
          if (/^\d+$/.test(prop) && target._cls && target._cls.endsWith("[]")) {
            const raw = jstr(N.arrayGetJson(target.$getHandle(), parseInt(prop, 10)));
            return unwrapResult(raw, target._cls.slice(0, -2));
          }
          if (target._cls) {
            try {
              const member = resolveMember(target._cls, prop);
              if (member !== null) {
                if (member.kind === "field") {
                  if (member.static) {
                    return makeFieldAccessor(
                      null,
                      findClassHandle(target._cls),
                      member.name,
                      member.sig,
                      true
                    );
                  }
                  return makeFieldAccessor(
                    target,
                    null,
                    member.name,
                    member.sig,
                    false
                  );
                }
                return makeInstMethod(target, member.name);
              }
            } catch (e) {
            }
          }
          return void 0;
        },
        has(target, prop) {
          if (typeof prop !== "string") return prop in target;
          if (prop in target) return true;
          if (/^\d+$/.test(prop) && target._cls && target._cls.endsWith("[]")) {
            try {
              return parseInt(prop, 10) < target.length;
            } catch (e) {
              return false;
            }
          }
          if (!target._cls) return false;
          try {
            return resolveMember(target._cls, prop) !== null;
          } catch (e) {
            return false;
          }
        },
        set(target, prop, value) {
          if (typeof prop === "string" && /^\d+$/.test(prop) && target._cls && target._cls.endsWith("[]")) {
            const json = value instanceof _JObj ? JSON.stringify({ $h: value._h.toString() }) : JSON.stringify(value === void 0 ? null : value);
            const ok = N.arraySetJson(
              target.$getHandle(),
              parseInt(prop, 10),
              utf8(json)
            );
            if (!ok) throw new Error("cannot write array element " + prop);
            return true;
          }
          target[prop] = value;
          return true;
        }
      });
    }
    get handle() {
      return this._h;
    }
    isNull() {
      return this._h.isNull();
    }
    // Length of a Java array, or throws for a non-array wrapper.
    get length() {
      if (this._disposed) throw new Error("Wrapper is disposed");
      const len = N.arrayLength(this.$getHandle());
      if (len < 0) throw new Error("not a Java array: " + (this._cls || "unknown"));
      return len;
    }
    $getHandle() {
      if (this._disposed) {
        throw new Error("Wrapper is disposed; call Java.retain() before keeping it out of a hook");
      }
      return this._h;
    }
    // Eagerly drop this wrapper's global ref (frida: $dispose()).
    $dispose() {
      if (this._disposed) return;
      this._disposed = true;
      if (this._wb !== null && typeof Script.unbindWeak === "function") {
        try {
          Script.unbindWeak(this._wb);
        } catch (e) {
        }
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
      if (!g || g.isNull()) throw new Error("retain failed: NewGlobalRef returned null");
      return new _JObj(ptr(g), this._cls);
    }
    $isSameObject(other) {
      if (this._disposed) return false;
      if (!other || other._h === void 0 || other._h === null) return false;
      if (other._disposed) return false;
      return N.isSameObject(this._h, other._h) !== 0;
    }
    // frida: obj.$super.method(...) calls the superclass implementation
    // non-virtually. Returns a method-dispatch facade bound to this instance
    // whose methods resolve on the superclass.
    get $super() {
      if (this._disposed) throw new Error("Wrapper is disposed");
      const self = this;
      return new Proxy({}, {
        get(_t, prop) {
          if (typeof prop !== "string") return void 0;
          const superName = superclassName(self._cls);
          if (!superName) {
            throw new Error((self._cls || "?") + " has no superclass");
          }
          const mg = getMethodGroup(findClassHandle(superName), superName, prop, false);
          const fn = function() {
            return mg.callNonVirtual.apply(mg, [self].concat(Array.prototype.slice.call(arguments)));
          };
          fn.overload = function() {
            const ov = mg.overload.apply(mg, arguments);
            return {
              sig: ov._sig,
              call: function() {
                return ov.callNonVirtual.apply(
                  ov,
                  [self].concat(Array.prototype.slice.call(arguments))
                );
              }
            };
          };
          return fn;
        }
      });
    }
    toJSON() {
      return { $h: this._h.toString() };
    }
    toString() {
      return this._cls ? this._cls + "@" + this._h : "obj@" + this._h;
    }
  };
  function makeInstMethod(jobj, name) {
    const clsName = jobj._cls;
    const mg = getMethodGroup(findClassHandle(clsName), clsName, name, false);
    const fn = function() {
      const args = Array.prototype.slice.call(arguments);
      return mg.call.apply(mg, [jobj].concat(args));
    };
    fn.overload = function() {
      const ov = mg.overload.apply(mg, arguments);
      const inst = jobj;
      return {
        sig: ov._sig,
        call: function() {
          return ov.call.apply(ov, [inst].concat(Array.prototype.slice.call(arguments)));
        },
        callOriginal: function() {
          return ov.callOriginal.apply(ov, arguments);
        },
        unhook: function() {
          return ov.unhook();
        },
        get implementation() {
          return ov.implementation;
        },
        set implementation(f) {
          ov.implementation = f;
        }
      };
    };
    fn.unhook = function() {
      return mg.unhook();
    };
    return fn;
  }
  var classInfoCache = /* @__PURE__ */ new Map();
  function getClassInfo(dotName) {
    let info = classInfoCache.get(dotName);
    if (info) return info;
    let methods = [];
    let fields = [];
    try {
      methods = loadMethods(dotName) || [];
    } catch (e) {
      methods = [];
    }
    try {
      fields = loadFields(dotName) || [];
    } catch (e) {
      fields = [];
    }
    const members = /* @__PURE__ */ new Map();
    for (const m of methods) {
      if (m.name === "<clinit>" || m.name === "<init>") continue;
      const key = m.name.startsWith("$") ? "_" + m.name : m.name;
      if (!members.has(key)) members.set(key, { kind: "method", name: m.name });
    }
    for (const f of fields) {
      let key = f.name.startsWith("$") ? "_" + f.name : f.name;
      while (members.has(key)) key = "_" + key;
      members.set(key, { kind: "field", name: f.name, sig: f.sig, static: !!f.static });
    }
    info = { methods, fields, members, superName: null, superLoaded: false };
    classInfoCache.set(dotName, info);
    return info;
  }
  function superclassName(dotName) {
    const info = getClassInfo(dotName);
    if (info.superLoaded) return info.superName;
    info.superLoaded = true;
    info.superName = "";
    try {
      const p = N.superclassName(utf8(dotName));
      if (p && !p.isNull()) {
        const s = takeStr(p);
        if (s && s.length > 0 && s !== "java.lang.Object") info.superName = s;
      }
    } catch (e) {
    }
    return info.superName;
  }
  function resolveMember(dotName, prop) {
    let name = dotName;
    let guard = 0;
    while (name && guard++ < 32) {
      const info = getClassInfo(name);
      const hit = info.members.get(prop);
      if (hit !== void 0) {
        if (hit.kind === "method" || name === dotName) return hit;
        if (!hit.static) return hit;
      }
      name = superclassName(name);
    }
    return null;
  }
  function fieldValueJson(v, sig) {
    if (v === null || v === void 0) return "null";
    let handle = null;
    if (v instanceof JObj) handle = v.$getHandle();
    else if (typeof v === "object" && v._h) handle = v._h;
    if (handle !== null) return JSON.stringify({ $h: handle.toString() });
    const t = sig[0];
    if (t === "L" || t === "[") {
      if (typeof v === "string" && t === "L") return JSON.stringify(v);
      throw new TypeError("expected a JObj, string or null for field of type " + jniTypeToUser(sig));
    }
    if (typeof v === "string" && t === "C") return JSON.stringify(v.charCodeAt(0));
    if (typeof v === "number" || typeof v === "boolean") return JSON.stringify(v);
    throw new TypeError("unsupported value for field of type " + jniTypeToUser(sig));
  }
  function makeFieldAccessor(holder, clsHandle, name, sig, isStatic) {
    return {
      get value() {
        let v;
        if (isStatic) {
          v = jstr(N.getStaticFieldJson(clsHandle, utf8(name), utf8(sig)));
        } else {
          if (!holder) throw new Error("Cannot access an instance field without an instance");
          v = jstr(N.getFieldJson(holder.$getHandle(), utf8(name), utf8(sig)));
        }
        return unwrapResult(v, sig);
      },
      set value(x) {
        const json = fieldValueJson(x, sig);
        if (isStatic) {
          if (!N.setStaticFieldJson(clsHandle, utf8(name), utf8(sig), utf8(json)))
            throw new Error("cannot set static field " + name + " (" + sig + ")");
        } else {
          if (!holder) throw new Error("Cannot access an instance field without an instance");
          if (!N.setFieldJson(holder.$getHandle(), utf8(name), utf8(sig), utf8(json)))
            throw new Error("cannot set field " + name + " (" + sig + ")");
        }
      },
      get fieldType() {
        return jniTypeToUser(sig);
      },
      get holder() {
        return holder;
      }
    };
  }
  function unwrap(v, className) {
    if (v === null || v === void 0) return null;
    if (typeof v === "object" && v.$h) return new JObj(ptr(v.$h), className);
    return v;
  }
  var JavaException = class extends Error {
    constructor(info) {
      const cls = info && info.class || "java.lang.Throwable";
      const msg = info && info.message || "";
      super(msg || cls);
      this.name = "JavaException";
      this.javaClass = cls;
      this.$h = info && info.$h ? new JObj(ptr(info.$h), cls) : null;
    }
    toString() {
      return this.message || this.javaClass;
    }
  };
  function unwrapResult(raw, sig) {
    if (raw === null || raw === void 0) return null;
    if (typeof raw !== "object" || !Object.prototype.hasOwnProperty.call(raw, "ok")) {
      return unwrap(raw, objectClassOf(sig));
    }
    if (raw.ok !== true) throw new JavaException(raw.error);
    return unwrap(raw.value, objectClassOf(sig));
  }
  function boxArgFor(v, jniType) {
    if (v === null || v === void 0) return "null";
    if (v instanceof JObj) return JSON.stringify({ $h: v._h.toString() });
    if (typeof v === "boolean" || typeof v === "number") return JSON.stringify(v);
    if (typeof v === "string") {
      if (jniType === "C") return JSON.stringify(v.charCodeAt(0));
      return JSON.stringify(v);
    }
    if (v._h) return JSON.stringify({ $h: v._h.toString() });
    return "null";
  }
  function argMatchLevel(jt, v) {
    if (jt === "V") return 0;
    if (jt === "C") {
      if (typeof v === "number") return 1;
      if (typeof v === "string" && v.length === 1) return 1;
      if (v instanceof JObj) return -1;
      return 0;
    }
    if (jt === "I" || jt === "J" || jt === "F" || jt === "D" || jt === "B" || jt === "S" || jt === "Z") {
      if (typeof v === "number" || typeof v === "boolean") return 1;
      if (v instanceof JObj) return -1;
      return 0;
    }
    const userType = jniTypeToUser(jt);
    if (v === null || v === void 0) return 1;
    if (typeof v === "string") return userType === "java.lang.String" ? 1 : -1;
    if (v instanceof JObj) return v._cls === userType ? 1 : -1;
    if (typeof v === "object" && v.$h) return -1;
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
  function canSkipArgsMarshal(fn, isStatic, isCtor, argCount) {
    if (typeof fn !== "function") return false;
    if (fn.noArgs === true) return true;
    if (isStatic && !isCtor && argCount === 0) return true;
    if (fn.length !== 0) return false;
    const src = Function.prototype.toString.call(fn);
    if (src.indexOf("[native code]") !== -1) return false;
    if (!/^\s*(?:function(?:\s+[\w$]+)?\s*)?\(\s*\)/.test(src)) return false;
    if (/\b(?:this|arguments|eval)\b/.test(src)) return false;
    return true;
  }
  var cbStack = [];
  var SKIP = Object.freeze({ __hook_skip: true });
  var activeHooks = /* @__PURE__ */ new Map();
  var classCache = /* @__PURE__ */ new Map();
  var methodsCache = /* @__PURE__ */ new Map();
  var fieldsCache = /* @__PURE__ */ new Map();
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
      if (h.isNull()) throw new Error("class not found: " + dotName);
      classCache.set(dotName, h);
    }
    return classCache.get(dotName);
  }
  var Overload = class {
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
    get sig() {
      return this._sig;
    }
    get methodName() {
      return this._name;
    }
    get holder() {
      return Java.use(this._clsName);
    }
    get returnType() {
      return jniTypeToUser(sigRet(this._sig));
    }
    get argumentTypes() {
      return sigArgs(this._sig).map(jniTypeToUser);
    }
    get type() {
      return this._ctor ? 1 : this._static ? 2 : 3;
    }
    // --- static call ---
    callStatic() {
      const args = Array.prototype.slice.call(arguments);
      const types = sigArgs(this._sig);
      if (args.length !== types.length)
        throw new Error("callStatic arity: expected " + types.length);
      const arr = args.map((a, i) => boxArgFor(a, types[i]));
      const r = jstr(N.callStaticJson(
        this._cls,
        utf8(this._name),
        utf8(this._sig),
        utf8("[" + arr.join(",") + "]")
      ));
      return unwrapResult(r, sigRet(this._sig));
    }
    // --- instance call ---
    call(inst) {
      const args = Array.prototype.slice.call(arguments, 1);
      const obj = inst instanceof JObj ? inst._h : inst && inst._h ? inst._h : ptr(inst);
      const types = sigArgs(this._sig);
      if (args.length !== types.length)
        throw new Error("call arity: expected " + types.length);
      const arr = args.map((a, i) => boxArgFor(a, types[i]));
      const r = jstr(N.callVirtualJson(
        obj,
        utf8(this._name),
        utf8(this._sig),
        utf8("[" + arr.join(",") + "]")
      ));
      return unwrapResult(r, sigRet(this._sig));
    }
    // --- non-virtual call (JNI CallNonvirtual*MethodA) ---
    // Runs the implementation of `name+sig` as resolved on `clsName`, ignoring
    // the receiver's actual class, so a subclass override is bypassed. This is
    // the primitive behind both `obj.$super.m()` and an explicit super call.
    _nonVirtual(clsName, inst, args) {
      if (!clsName) {
        throw new Error(this._clsName + ": no target class for a non-virtual " + this._name + " call");
      }
      const obj = inst instanceof JObj ? inst.$getHandle() : inst && inst._h ? inst._h : ptr(inst);
      const types = sigArgs(this._sig);
      if (args.length !== types.length)
        throw new Error("nonVirtual arity: expected " + types.length);
      const arr = args.map((a, i) => boxArgFor(a, types[i]));
      const r = jstr(N.callSuperJson(
        obj,
        utf8(clsName),
        utf8(this._name),
        utf8(this._sig),
        utf8("[" + arr.join(",") + "]")
      ));
      return unwrapResult(r, sigRet(this._sig));
    }
    // Non-virtual call against this overload's own defining class. Used by
    // JObj.$super, which resolves the method group on the superclass and then
    // calls this: a 3-level chain A->B->C must hit B's body from a C
    // instance, not A's, so the class has to be passed in rather than
    // re-derived here.
    callNonVirtual(inst) {
      return this._nonVirtual(
        this._clsName,
        inst,
        Array.prototype.slice.call(arguments, 1)
      );
    }
    // Non-virtual call on the superclass of this overload's holder
    // (`Java.use('C').m.overload(...).callSuper(obj, ...)`).
    callSuper(inst) {
      const superName = superclassName(this._clsName);
      if (!superName) {
        throw new Error(this._clsName + " has no superclass to call " + this._name + " on (or it is java.lang.Object)");
      }
      return this._nonVirtual(
        superName,
        inst,
        Array.prototype.slice.call(arguments, 1)
      );
    }
    // --- constructor invoke ---
    invoke() {
      const args = Array.prototype.slice.call(arguments);
      const types = sigArgs(this._sig);
      if (args.length !== types.length)
        throw new Error("invoke arity: expected " + types.length);
      const arr = args.map((a, i) => boxArgFor(a, types[i]));
      const r = jstr(N.newObjectJson(
        this._cls,
        utf8(this._sig),
        utf8("[" + arr.join(",") + "]")
      ));
      return unwrapResult(r, this._clsName);
    }
    // --- call original (only valid inside a hooked implementation) ---
    callOriginal() {
      if (cbStack.length === 0) throw new Error("callOriginal outside hook callback");
      const ctx = cbStack[cbStack.length - 1];
      const args = Array.prototype.slice.call(arguments);
      const types = sigArgs(this._sig);
      const start = this._static ? 0 : 1;
      if (args.length !== types.length)
        throw new Error("callOriginal arity: expected " + types.length);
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
    get implementation() {
      return this._impl || null;
    }
    // --- install hook ---
    set implementation(fn) {
      if (fn === null || fn === void 0) {
        if (this._hookId >= 0) this.unhook();
        return;
      }
      if (typeof fn !== "function") throw new Error("implementation must be a function or null");
      if (this._hookId >= 0) this.unhook();
      const self = this;
      const retT = sigRet(this._sig);
      const types = sigArgs(this._sig);
      const skipArgs = canSkipArgsMarshal(fn, this._static, this._ctor, types.length);
      const cb = new NativeCallback(function(thisObj, argsPtr, outSlot) {
        const ctx = { hookId: self._hookId, argsPtr, calledOriginal: false };
        let result;
        if (skipArgs) {
          cbStack.push(ctx);
          try {
            result = fn.call(null);
          } catch (e) {
            console.log("hook impl threw: " + e);
            cbStack.pop();
            return ctx.calledOriginal ? 1 : 0;
          }
          cbStack.pop();
        } else {
          let parsed;
          try {
            parsed = jstr(N.argsToJson(self._hookId, argsPtr)) || [];
          } catch (e) {
            console.log("argsToJson failed: " + e);
            return 0;
          }
          let userThis = null;
          let userArgs = parsed;
          if (!self._static) {
            userThis = unwrap(parsed[0], self._clsName);
            userArgs = parsed.slice(1);
          }
          userArgs = userArgs.map(function(a, i) {
            const t = types[i];
            const cn = objectClassOf(t);
            return unwrap(a, cn);
          });
          cbStack.push(ctx);
          try {
            result = fn.apply(userThis, userArgs);
          } catch (e) {
            console.log("hook impl threw: " + e);
            cbStack.pop();
            return ctx.calledOriginal ? 1 : 0;
          }
          cbStack.pop();
        }
        if (result === SKIP) return 1;
        if (retT === "V") return ctx.calledOriginal ? 1 : 0;
        if (result === void 0) return ctx.calledOriginal ? 1 : 0;
        if (result === null) {
          ptr(outSlot).writePointer(ptr(0));
          return 1;
        }
        let json;
        if (result instanceof JObj || result && result._h) {
          json = JSON.stringify({ $h: (result._h || result).toString() });
        } else if (typeof result === "string") {
          json = JSON.stringify(result);
        } else if (typeof result === "number" || typeof result === "boolean") {
          json = JSON.stringify(result);
        } else {
          console.log("unsupported return value, running original");
          return ctx.calledOriginal ? 1 : 0;
        }
        const boxed = N.boxJson(retT.charCodeAt(0), utf8(json));
        if (boxed.isNull()) return ctx.calledOriginal ? 1 : 0;
        ptr(outSlot).writePointer(boxed);
        return 1;
      }, "int", ["pointer", "pointer", "pointer"]);
      let id;
      if (this._ctor) {
        id = N.hookCtor(this._cls, utf8(this._sig), cb);
      } else {
        id = N.hookMethod(this._cls, utf8(this._name), utf8(this._sig), cb);
      }
      if (id < 0) {
        throw new Error("hook install failed (" + hookErrorText(id) + "): " + this._clsName + "." + this._name + this._sig);
      }
      this._hookId = id;
      this._cb = cb;
      this._impl = fn;
      activeHooks.set(id, this);
      console.log("hooked[" + id + "] " + this._clsName + "." + (this._ctor ? "<init>" : this._name) + this._sig);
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
  };
  var MethodGroup = class {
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
        if (this._ctor ? m.name === "<init>" : m.name === this._name) {
          list.push(new Overload(
            this._cls,
            this._clsName,
            m.name,
            m.sig,
            m.static,
            this._ctor
          ));
        }
      }
      if (list.length === 0)
        throw new Error("no method " + (this._ctor ? "<init>" : this._name) + " on " + this._clsName);
      this._overloads = list;
      return list;
    }
    overload() {
      const types = Array.prototype.slice.call(arguments).map(toSig);
      const want = "(" + types.join("") + ")";
      for (const o of this._ensure()) {
        if (o.sig.startsWith(want)) return o;
      }
      throw new Error("no overload " + this._name + want + " on " + this._clsName);
    }
    // Single-overload convenience: resolve directly.
    _single() {
      const list = this._ensure();
      if (list.length !== 1)
        throw new Error(this._name + " has " + list.length + " overloads - use .overload(...)");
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
        if (lvl < 0) {
          lenient = o;
          lenientN++;
        }
      }
      const hint = list.map((o) => o.sig).join(" ");
      if (lenientN === 1) return lenient;
      if (lenientN === 0)
        throw new Error(this._name + ": argument types do not match any of: " + hint);
      throw new Error(this._name + ": ambiguous argument types, use .overload(...): " + hint);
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
    get implementation() {
      return this._single().implementation;
    }
    set implementation(fn) {
      this._single().implementation = fn;
    }
    callOriginal() {
      return this._single().callOriginal.apply(this._single(), arguments);
    }
    // Revert every overload's hook (frida uses `impl = null`; both work).
    unhook() {
      let ok = false;
      for (const o of this._ensure()) {
        if (o.unhook()) ok = true;
      }
      return ok;
    }
    get overloads() {
      return this._ensure().slice();
    }
  };
  var methodGroupCache = /* @__PURE__ */ new Map();
  function getMethodGroup(clsHandle, dotName, name, isCtor) {
    const key = dotName + "#" + (isCtor ? "<init>" : name);
    let mg = methodGroupCache.get(key);
    if (!mg) {
      mg = new MethodGroup(clsHandle, dotName, isCtor ? "<init>" : name, isCtor);
      methodGroupCache.set(key, mg);
    }
    return mg;
  }
  function makeCallable(mg) {
    const f = function() {
      const args = Array.prototype.slice.call(arguments);
      if (mg._ctor) return mg.invoke.apply(mg, args);
      const ov = mg._pick(args);
      if (ov._static) return ov.callStatic.apply(ov, args);
      if (args.length > 0 && args[0] instanceof JObj) return ov.call.apply(ov, args);
      throw new Error(mg._name + ": cannot call instance method without an instance");
    };
    return new Proxy(f, {
      get(t, prop) {
        if (typeof prop === "string" && prop in mg) {
          const v = mg[prop];
          if (prop === "implementation") return v;
          return typeof v === "function" ? v.bind(mg) : v;
        }
        if (prop in t) {
          const v = t[prop];
          return typeof v === "function" ? v.bind(t) : v;
        }
        return void 0;
      },
      set(t, prop, value) {
        if (prop === "implementation") {
          mg.implementation = value;
          return true;
        }
        t[prop] = value;
        return true;
      }
    });
  }
  function makeJClass(dotName) {
    const clsHandle = findClassHandle(dotName);
    const info = getClassInfo(dotName);
    const methodNames = /* @__PURE__ */ new Set();
    const staticFields = /* @__PURE__ */ new Map();
    const instFields = /* @__PURE__ */ new Map();
    for (const m of info.methods) if (m.name !== "<clinit>") methodNames.add(m.name);
    for (const f of info.fields) {
      if (f.static) staticFields.set(f.name, f.sig);
      else instFields.set(f.name, f.sig);
    }
    const target = {
      $className: dotName,
      $handle: clsHandle,
      $new: makeCallable(getMethodGroup(clsHandle, dotName, "<init>", true)),
      $methods: Array.from(methodNames),
      $fields: { static: staticFields, instance: instFields }
    };
    return new Proxy(target, {
      get(t, prop) {
        if (Object.prototype.hasOwnProperty.call(t, prop)) return t[prop];
        if (typeof prop !== "string") return void 0;
        if (prop === "$alloc" || prop === "$init") {
          throw new Error("Java " + prop + " is not supported in the fkiab bridge; hook constructors with $new.overload(...).implementation");
        }
        let member = null;
        try {
          member = resolveMember(dotName, prop);
        } catch (e) {
          member = null;
        }
        if (member === null) return void 0;
        if (member.kind === "method") {
          return makeCallable(getMethodGroup(clsHandle, dotName, member.name, false));
        }
        if (member.static) {
          return makeFieldAccessor(null, clsHandle, member.name, member.sig, true);
        }
        return makeFieldAccessor(null, clsHandle, member.name, member.sig, false);
      },
      has(t, prop) {
        if (typeof prop !== "string") return prop in t;
        if (Object.prototype.hasOwnProperty.call(t, prop)) return true;
        try {
          return resolveMember(dotName, prop) !== null;
        } catch (e) {
          return false;
        }
      }
    });
  }
  var androidVersionCache;
  var Java = {
    _wrappers: /* @__PURE__ */ new Map(),
    // frida feature-detection surface: the bridge is present iff the module
    // injected it (it is, before any script unit runs).
    get available() {
      return true;
    },
    // Android release string, e.g. "14" (frida reads ro.build.version.release;
    // here it comes from android.os.Build$VERSION.RELEASE).
    get androidVersion() {
      if (androidVersionCache === void 0) {
        try {
          const V = this.use("android.os.Build$VERSION");
          const v = V.RELEASE.value;
          androidVersionCache = v === void 0 ? null : v;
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
      const json = JSON.stringify((elements || []).map(function(e) {
        if (e instanceof JObj) return { $h: e._h.toString() };
        return e;
      }));
      const h = N.newArrayJson(utf8(type), utf8(json));
      if (h.isNull()) throw new Error("Java.array failed for component " + type);
      return new JObj(h, type + "[]");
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
      if (!obj || typeof obj.$clone !== "function")
        throw new TypeError("Java.retain expects a JObj");
      return obj.$clone();
    },
    isMainThread() {
      try {
        const Looper = this.use("android.os.Looper");
        const my = Looper.myLooper();
        if (my === null || my === void 0) return false;
        const main = Looper.getMainLooper();
        if (main === null || main === void 0) return false;
        return my.$isSameObject(main);
      } catch (e) {
        return false;
      }
    },
    // Same semantics as frida's ACC_* method-access flags (index.js).
    ACC_PUBLIC: 1,
    ACC_PRIVATE: 2,
    ACC_PROTECTED: 4,
    ACC_STATIC: 8,
    ACC_FINAL: 16,
    ACC_SYNCHRONIZED: 32,
    ACC_BRIDGE: 64,
    ACC_VARARGS: 128,
    ACC_NATIVE: 256,
    ACC_ABSTRACT: 1024,
    ACC_STRICT: 2048,
    ACC_SYNTHETIC: 4096,
    // Explicitly mark a hook implementation as needing neither `this` nor
    // arguments so dispatch skips argument marshalling.
    noArgs(fn) {
      if (typeof fn !== "function") throw new TypeError("noArgs expects a function");
      fn.noArgs = true;
      return fn;
    },
    _canSkipArgsMarshal: canSkipArgsMarshal,
    _sigArgs: sigArgs,
    // The bridge is fully initialized before app scripts run.
    perform(fn) {
      return fn();
    },
    performNow(fn) {
      return fn();
    }
  };
  function unsupportedMember(label, hint) {
    const fn = function() {
      throw new Error(label + " is not supported in the fkiab bridge" + (hint ? "; " + hint : ""));
    };
    Object.defineProperty(fn, "name", { value: label });
    return fn;
  }
  var NOT_SUPPORTED = [
    "choose",
    "enumerateLoadedClasses",
    "enumerateLoadedClassesSync",
    "enumerateClassLoaders",
    "enumerateClassLoadersSync",
    "enumerateMethods",
    "registerClass",
    "openClassFile",
    "backtrace",
    "synchronized",
    "deoptimizeAll",
    "deoptimizeMethod",
    "deoptimizeBootImage",
    "scheduleOnMainThread"
  ];
  for (const name of NOT_SUPPORTED) {
    if (!(name in Java)) {
      Java[name] = unsupportedMember("Java." + name);
    }
  }
  globalThis.findFactoryByClassName = function(className) {
    try {
      findClassHandle(className);
    } catch (e) {
      return null;
    }
    return {
      use: function(name) {
        return Java.use(name);
      }
    };
  };
  globalThis.Java = Java;
  globalThis.SKIP = SKIP;

  // src/global.js
  globalThis.Java = Java;
  globalThis.SKIP = SKIP;
  function runIsolatedScript(label, code) {
    if (typeof code !== "string" || code.trim().length === 0) return;
    try {
      const runner = new Function("Java", "SKIP", code);
      runner(Java, SKIP);
    } catch (e) {
      console.error(`[${label}] ${e && e.stack ? e.stack : e}`);
    }
  }
  var fkiabScripts = typeof __FKIAB_SCRIPTS === "object" && __FKIAB_SCRIPTS !== null ? __FKIAB_SCRIPTS : {};
  if (fkiabScripts.il2cpp) {
    runIsolatedScript("il2cpp", fkiabScripts.il2cpp);
  }
  runIsolatedScript("app", fkiabScripts.app);
  runIsolatedScript("user", fkiabScripts.user);
  runIsolatedScript("user_script", fkiabScripts.every);
  send("ready");
})();
