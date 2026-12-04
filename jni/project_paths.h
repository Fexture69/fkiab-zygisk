#ifndef FKIAB_PROJECT_PATHS_H
#define FKIAB_PROJECT_PATHS_H

#include <string>
#include <vector>

// All device paths for THIS build, baked from config/project.conf by
// build.ps1 (generated project_paths_gen.h). No config file exists on the
// device. scripts/, libs/ and the two script dirs are fixed conventions
// under device_base.
struct ProjectPaths {
    std::string base;             // device_base
    std::string scripts;          // base + "/scripts"
    std::string bundled;          // scripts + "/" + scripts_bundled
    std::string user;             // scripts + "/" + scripts_user
    std::string libs;             // base + "/libs"
    std::string allowlist;        // base + "/" + allowlist filename
    std::string disabled;         // disabled filename (shared by both dirs)
    std::string disabled_bundled; // bundled + "/" + disabled
    std::string disabled_user;    // user + "/" + disabled
    std::string user_script_name; // the catch-all user script's name (config: user_script)
    std::string user_script_js;   // user + "/" + user_script_name + ".js"
};

const ProjectPaths &project_paths();

// Files holding one name per line (the allowlist and both disabled lists share
// one format): blank lines and '#' comments are skipped, leading/trailing
// whitespace is trimmed, CRLF is tolerated. 'names' receives the entries; the
// return value reports whether the file could be opened -- an absent file
// means an empty list, which is not an error for the disabled lists.
bool read_name_list(const std::string &path, std::vector<std::string> &names);

#endif  // FKIAB_PROJECT_PATHS_H
