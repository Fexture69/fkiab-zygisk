#ifndef FKIAB_PROJECT_PATHS_H
#define FKIAB_PROJECT_PATHS_H

#include <string>

// All device paths for THIS build, baked from config/project.conf by
// build.ps1 (generated project_paths_gen.h). No config file exists on the
// device. scripts/ and libs/ are fixed conventions under device_base.
struct ProjectPaths {
    std::string base;      // device_base
    std::string scripts;   // base + "/scripts"
    std::string libs;      // base + "/libs"
    std::string allowlist; // base + "/" + allowlist filename
};

const ProjectPaths &project_paths();

#endif  // FKIAB_PROJECT_PATHS_H
