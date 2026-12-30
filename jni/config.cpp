#include "config.h"

#include <fstream>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

#include "rapidjson/document.h"
#include "rapidjson/istreamwrapper.h"
#include "rapidjson/error/en.h"
#include "log.h"

static std::optional<std::vector<std::string>> deserialize_libraries(const rapidjson::Value &doc) {
    if (!doc.IsArray()) {
        LOGE("invalid config: expected injected_libraries to be an array");
        return std::nullopt;
    }

    std::vector<std::string> result;

    for (rapidjson::SizeType i = 0; i < doc.Size(); i++) {
        auto &library = doc[i];
        if (!library.IsObject()) {
            LOGE("invalid config: expected injected_libraries members to be objects");
            return std::nullopt;
        }

        if (!library.HasMember("path") || !library["path"].IsString()) {
            LOGE("invalid config: expected injected_libraries.path to be a string");
            return std::nullopt;
        }

        result.emplace_back(library["path"].GetString());
    }

    return result;
}

static std::optional<child_gating_config> deserialize_child_gating_config(const rapidjson::Value &doc) {
    if (!doc.IsObject()) {
        return std::nullopt;
    }

    child_gating_config result = {};

    if (!doc.HasMember("enabled") || !doc["enabled"].IsBool()) {
        LOGE("invalid config: expected child_gating.enabled members to be a bool");
        return std::nullopt;
    }
    result.enabled = doc["enabled"].GetBool();

    if (!doc.HasMember("mode") || !doc["mode"].IsString()) {
        LOGE("invalid config: expected child_gating.mode members to be a string");
        return std::nullopt;
    }
    result.mode = doc["mode"].GetString();

    if (doc.HasMember("injected_libraries")) {
        auto injected_libraries = deserialize_libraries(doc["injected_libraries"]);
        if (!injected_libraries.has_value()) {
            return std::nullopt;
        }
        result.injected_libraries = injected_libraries.value();
    }

    return result;
}

static std::optional<target_config> deserialize_target_config(const rapidjson::Value &doc) {
    if (!doc.IsObject()) {
        LOGE("expected config targets array to contain objects");
        return std::nullopt;
    }

    target_config result = {};

    if (!doc.HasMember("app_name") || !doc["app_name"].IsString()) {
        LOGE("expected config target to have a valid app_name");
        return std::nullopt;
    }
    result.app_name = doc["app_name"].GetString();

    if (!doc.HasMember("enabled") || !doc["enabled"].IsBool()) {
        LOGE("invalid config: expected targets.enabled members to be a bool");
        return std::nullopt;
    }
    result.enabled = doc["enabled"].GetBool();

    if (!doc.HasMember("kernel_assisted_evasion") || !doc["kernel_assisted_evasion"].IsBool()) {
        LOGE("invalid config: expected kernel_assisted_evasion members to be a bool");
        return std::nullopt;
    }
    result.kernel_assisted_evasion = doc["kernel_assisted_evasion"].GetBool();

    if (!doc.HasMember("start_up_delay_ms") || !doc["start_up_delay_ms"].IsUint64()) {
        LOGE("expected config target start_up_delay_ms to be an uint64");
        return std::nullopt;
    }
    result.start_up_delay_ms = doc["start_up_delay_ms"].GetUint64();

    if (!doc.HasMember("injected_libraries")) {
        LOGE("invalid config: missing injected_libraries");
        return std::nullopt;
    }
    auto deserialized_libraries = deserialize_libraries(doc["injected_libraries"]);
    if (!deserialized_libraries.has_value()) {
        return std::nullopt;
    }
    result.injected_libraries = deserialized_libraries.value();

    // OPTIONAL boolean, default true (dlopen + remap).
    result.remap_libraries = true;
    if (doc.HasMember("remap_libraries")) {
        auto &remap = doc["remap_libraries"];
        if (!remap.IsBool()) {
            LOGE("invalid config: remap_libraries must be a bool");
            return std::nullopt;
        }
        result.remap_libraries = remap.GetBool();
    }

    // OPTIONAL boolean for remapping the module's OWN .so.
    // default false (some targets crash on self-remap; opt in per target).
    result.remap_module = false;
    if (doc.HasMember("remap_module")) {
        auto &remap = doc["remap_module"];
        if (!remap.IsBool()) {
            LOGE("invalid config: remap_module must be a bool");
            return std::nullopt;
        }
        result.remap_module = remap.GetBool();
    }

    // OPTIONAL boolean for Java billing helper (IabModule).
    // default true for backwards compatibility.
    result.billing_enabled = true;
    if (doc.HasMember("billing_enabled")) {
        auto &billing = doc["billing_enabled"];
        if (!billing.IsBool()) {
            LOGE("invalid config: billing_enabled must be a bool");
            return std::nullopt;
        }
        result.billing_enabled = billing.GetBool();
    }

    if (doc.HasMember("child_gating")) {
        auto child_gating = deserialize_child_gating_config(doc["child_gating"]);
        if (!child_gating.has_value()) {
            return std::nullopt;
        }
        result.child_gating = child_gating.value();
    }

    return result;
}

static std::vector<std::string> parse_injected_libraries(std::string const &module_dir) {
    auto config_file_path = module_dir + "/injected_libraries";

    std::ifstream config_file(config_file_path);
    if (!config_file.is_open()) {
        return {};
    }

    std::vector<std::string> injected_libraries;

    std::string libpath;
    while (getline(config_file, libpath)) {
        if (!libpath.empty()) {
            injected_libraries.push_back(libpath);
        }
    }

    config_file.close();

    return injected_libraries;
}

// Optional boolean option files in <module_dir>.
// First line 0/false/no/off (case-insensitive, trimmed) -> false.
// Anything else, or the file absent -> default_when_missing.
static bool parse_bool_option(std::string const &module_dir, std::string const &file_name,
                              bool default_when_missing) {
    std::ifstream config_file(module_dir + "/" + file_name);
    if (!config_file.is_open()) {
        return default_when_missing;
    }
    std::string line;
    if (!std::getline(config_file, line)) return default_when_missing;
    while (!line.empty() && (line.back() == '\r' || line.back() == ' ' || line.back() == '\t'))
        line.pop_back();
    for (auto &c : line) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    if (line == "0" || line == "false" || line == "no" || line == "off") return false;
    if (line == "1" || line == "true" || line == "yes" || line == "on") return true;
    return default_when_missing;
}

// Every user app activates with full defaults. There is NO per-app list
// file; config.json (load_advanced_config) is the only override source.
static std::optional<target_config> load_simple_config(std::string const &module_dir, std::string const &app_name) {
    target_config cfg = {};
    cfg.app_name = app_name;
    cfg.enabled = true;
    cfg.kernel_assisted_evasion = true;
    cfg.remap_libraries = parse_bool_option(module_dir, "remap_libraries", true);
    cfg.remap_module = parse_bool_option(module_dir, "remap_module", false);
    cfg.billing_enabled = parse_bool_option(module_dir, "billing_enabled", true);
    cfg.injected_libraries = parse_injected_libraries(module_dir);

    return cfg;
}

enum class AdvancedConfigStatus {
    Found,
    NotFound,
    Invalid,
    TargetNotFound,
};

struct AdvancedConfigResult {
    AdvancedConfigStatus status;
    std::optional<target_config> config;
};

static AdvancedConfigResult load_advanced_config(std::string const &module_dir, std::string const &app_name) {
    std::ifstream config_file(module_dir + "/config.json");
    if (!config_file.is_open()) {
        return {AdvancedConfigStatus::NotFound, std::nullopt};
    }

    rapidjson::IStreamWrapper config_stream{config_file};

    rapidjson::Document doc;
    doc.ParseStream(config_stream);
    config_file.close();

    if (doc.HasParseError()) {
        LOGE("config is not a valid json file offset %u: %s",
             (unsigned) doc.GetErrorOffset(),
             GetParseError_En(doc.GetParseError()));
        return {AdvancedConfigStatus::Invalid, std::nullopt};
    }

    if (!doc.IsObject()) {
        LOGE("config expected a json root object");
        return {AdvancedConfigStatus::Invalid, std::nullopt};
    }

    if (!doc.HasMember("targets") || !doc["targets"].IsArray()) {
        LOGE("expected config targets to be an array");
        return {AdvancedConfigStatus::Invalid, std::nullopt};
    }
    auto &targets = doc["targets"];

    for (rapidjson::SizeType i = 0; i < targets.Size(); i++) {
        auto deserialized_target = deserialize_target_config(targets[i]);
        if (!deserialized_target.has_value()) {
            return {AdvancedConfigStatus::Invalid, std::nullopt};
        }

        auto target = deserialized_target.value();
        if (target.app_name == app_name) {
            return {AdvancedConfigStatus::Found, target};
        }
    }

    return {AdvancedConfigStatus::TargetNotFound, std::nullopt};
}

std::optional<target_config> load_config(std::string const &module_dir, std::string const &app_name) {
    auto adv = load_advanced_config(module_dir, app_name);
    if (adv.status == AdvancedConfigStatus::Found) {
        return adv.config;
    }
    if (adv.status == AdvancedConfigStatus::NotFound) {
        return load_simple_config(module_dir, app_name);
    }

    // Fail closed when config.json exists but is malformed or omits this target:
    // never silently fall back to simple defaults (which set enabled = true).
    LOGW("config.json present but %s for '%s' -- failing closed",
         adv.status == AdvancedConfigStatus::Invalid ? "invalid" : "target not listed",
         app_name.c_str());
    return std::nullopt;
}
