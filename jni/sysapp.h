#pragma once

#include <cstddef>
#include <string>

// Decode Android Binary XML (ABX) buffer into plain XML text.
// Returns false if the buffer is not valid/complete ABX.
bool decode_abx(const char *buf, size_t sz, std::string &out);

// Evaluate whether `pkg` is a system package from raw packages.xml bytes
// (plain-text Android <= 8.1 or ABX Android 9+). Fail-closed: returns true
// on parse failure, missing package, or missing codePath.
bool is_system_package_from_data(const char *buf, size_t sz, const std::string &pkg);

// A5 (user-apps-only): true if the package is a system app, i.e. its codePath
// in /data/system/packages.xml is NOT under /data/app (system, product,
// vendor, system_ext, odm, apex).
// Fail-closed: if packages.xml is unreadable, unparsable, or the package has
// no recognizable codePath, returns true (never activate when we cannot
// prove the package is a user app).
bool is_system_package(const std::string &pkg);
