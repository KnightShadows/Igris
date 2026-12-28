#pragma once

#include "db.hpp"

#include <string>

namespace igris::pm {

struct InstallFileOptions {
    std::string source;         // local path or http/https URL
    std::string name;           // optional display name
    std::string expected_sha256;
    std::string dest_dir;       // used for zip/portable extraction
    bool allow_script = false;  // required for .ps1 execution
};

int cmd_install_file(int argc, char** argv);

// Helper used by unit tests / installer engine.
bool hex_equals_ci(const std::string& a, const std::string& b);

} // namespace igris::pm
