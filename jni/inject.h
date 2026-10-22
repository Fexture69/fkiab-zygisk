#ifndef GUMJS_INJECT_H
#define GUMJS_INJECT_H

#include <string>

// Load a library into THIS process via dlopen (xdl_open first, dlopen
// fallback). remap=true hides the mapping from /proc/self/maps afterwards
// (runtime boolean option); remap=false is a plain load with no remap.
void inject_lib(std::string const &lib_path, std::string const &logContext,
                bool remap = true);

// Stage a module-shipped .so into the app's code_cache, open it (xdl_open,
// dlopen fallback), optionally hide it from /proc/self/maps and unlink the
// staged copy. Returns the load handle, or nullptr. used_xdl (optional) is
// set to which API produced the handle — xdl_sym() must be used for xdl
// handles, dlsym() for dlopen handles. Used for helper libraries such as
// DexKit's libdexkit.so, which must never go through System.load*.
void *stage_and_open(std::string const &src_lib_path, std::string const &logContext,
                     bool remap = true, bool *used_xdl = nullptr);

bool check_and_inject(std::string const &app_name);

// Activation gate (checked before ANY init for this package):
//  - app_name must be listed in the runtime allowlist file (opt-in:
//    nothing runs for an unlisted app -- no hide, no LSPlant, no
//    inject, no gum)
// <device_base>/scripts/global.js is NOT an activation gate: if it is
// missing the module still fully activates and only the JS script is
// skipped at load time.
bool gum_should_activate(std::string const &app_name);

#endif  // GUMJS_INJECT_H
