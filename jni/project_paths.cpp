#include "project_paths.h"

#include "project_paths_gen.h"

// Values come from the generated header (build-time config) -- there is no
// runtime config file on the device.
const ProjectPaths &project_paths() {
    static const ProjectPaths paths = [] {
        ProjectPaths p;
        p.base = KF_DEVICE_BASE;
        p.scripts = std::string(KF_DEVICE_BASE) + "/scripts";
        p.libs = std::string(KF_DEVICE_BASE) + "/libs";
        p.allowlist = std::string(KF_DEVICE_BASE) + "/" + KF_ALLOWLIST;
        return p;
    }();
    return paths;
}
