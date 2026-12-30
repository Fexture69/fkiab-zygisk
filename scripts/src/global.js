// description: the module's own script: it runs for every allowlisted app, sets up the java bridge and pulls in each app's own script
// modified-at: 04/12/2026 17:45

import { Java, SKIP } from "./bridge.js";

// Expose Java and SKIP globally as well as injecting them into each isolated
// script unit, so both bundled and user scripts keep full compatibility.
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

const fkiabScripts =
    typeof __FKIAB_SCRIPTS === "object" && __FKIAB_SCRIPTS !== null
        ? __FKIAB_SCRIPTS
        : {};

if (fkiabScripts.il2cpp) {
    runIsolatedScript("il2cpp", fkiabScripts.il2cpp);
}
runIsolatedScript("app", fkiabScripts.app);
runIsolatedScript("user", fkiabScripts.user);
runIsolatedScript("user_script", fkiabScripts.every);

// Step-3 latch: the oncreate hook (Instrumentation.callApplicationOnCreate)
// blocks briefly waiting for this, then releases the original call.
send("ready");
