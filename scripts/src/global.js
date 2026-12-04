// description: the module's own script: it runs for every allowlisted app, sets up the java bridge and pulls in each app's own script
// url: https://github.com/staleroot/fkiab-zygisk
// modified-at: 22/10/2026 19:03
import "frida-il2cpp-bridge";

import { Java, SKIP } from "./bridge.js";

try { APP_SCRIPT_GOES_HERE } catch(e) { console.log(e) }

try { USER_SCRIPT_GOES_HERE } catch(e) { console.log(e) }

// Step-3 latch: the oncreate hook (Instrumentation.callApplicationOnCreate)
// blocks for up to 3s waiting for this, then releases the original call.
send("ready");
