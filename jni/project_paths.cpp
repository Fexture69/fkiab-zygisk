#include "project_paths.h"

#include <fstream>

#include "project_paths_gen.h"

// Values come from the generated header (build-time config) -- there is no
// runtime config file on the device.
const ProjectPaths &project_paths() {
    static const ProjectPaths paths = [] {
        ProjectPaths p;
        p.base = KF_DEVICE_BASE;
        p.scripts = std::string(KF_DEVICE_BASE) + "/scripts";
        p.bundled = p.scripts + "/" + KF_SCRIPTS_BUNDLED;
        p.user = p.scripts + "/" + KF_SCRIPTS_USER;
        p.libs = std::string(KF_DEVICE_BASE) + "/libs";
        p.allowlist = std::string(KF_DEVICE_BASE) + "/" + KF_ALLOWLIST;
        p.disabled = KF_DISABLED;
        p.disabled_bundled = p.bundled + "/" + KF_DISABLED;
        p.disabled_user = p.user + "/" + KF_DISABLED;
        p.user_script_name = KF_USER_SCRIPT;
        p.user_script_js = p.user + "/" + KF_USER_SCRIPT + ".js";
        return p;
    }();
    return paths;
}

static bool parse_name_list(std::string const &path, std::vector<std::string> &names) {
    std::ifstream file(path);
    if (!file) {
        return false;
    }

    std::string line;
    while (std::getline(file, line)) {
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        while (!line.empty() && (line.front() == ' ' || line.front() == '\t')) {
            line.erase(line.begin());
        }
        while (!line.empty() && (line.back() == ' ' || line.back() == '\t')) {
            line.pop_back();
        }
        if (line.empty() || line.front() == '#') {
            continue;
        }
        names.push_back(line);
    }

    return true;
}

bool read_name_list(const std::string &path, std::vector<std::string> &names) {
    names.clear();
    return parse_name_list(path, names);
}
