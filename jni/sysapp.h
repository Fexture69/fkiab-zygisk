#pragma once

#include <string>

// A5 (user-apps-only): true if the package is a system app, i.e. its codePath
// in /data/system/packages.xml is NOT under /data/app (system, product,
// vendor, system_ext, odm, apex).
// Fail-closed: if packages.xml is unreadable, unparsable, or the package has
// no recognizable codePath, returns true (never activate when we cannot
// prove the package is a user app).
bool is_system_package(const std::string &pkg);
