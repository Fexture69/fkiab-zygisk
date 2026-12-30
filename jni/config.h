#ifndef GUMJS_CONFIG_H
#define GUMJS_CONFIG_H

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

struct child_gating_config {
    bool enabled;
    std::string mode;
    std::vector<std::string> injected_libraries;
};

struct target_config {
    bool enabled;
    std::string app_name;
    uint64_t start_up_delay_ms;
    bool kernel_assisted_evasion;
    // remap option for user-injected .so files.
    // true  = dlopen then remap (hidden from /proc/self/maps)
    // false = plain dlopen, no remap
    bool remap_libraries;
    // remap option for the MAIN module .so itself (remap_self -- hides the
    // zygisk module binary from /proc/self/maps).
    // DEFAULT FALSE: some integrity checkers crash the process ~20s after a
    // self-remap -- opt in per target via config.json where it is safe.
    bool remap_module;
    // Enable/disable Java billing helper (IabModule) for this target.
    // DEFAULT TRUE for backwards compatibility.
    bool billing_enabled = true;
    std::vector<std::string> injected_libraries;
    child_gating_config child_gating;
};

std::optional<target_config> load_config(std::string const &module_dir, std::string const &app_name);

#endif  // GUMJS_CONFIG_H
