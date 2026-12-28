#pragma once

#include "db.hpp"

#include <string>
#include <vector>

namespace igris::pm {

struct DetectedRuntime {
    std::string name;
    std::string version;
    std::string arch;
    std::string location;
    std::string source;
    bool present = false;
};

// Detect common shared Windows runtimes & dev toolchains without modifying the system.
std::vector<DetectedRuntime> detect_system_runtimes();

// Register detected system runtimes into PackageDB with ownership="pre-existing".
int sync_detected_runtimes(PackageDB& db);

// Infer well-known shared runtime dependencies for a package ID/name.
std::vector<std::string> infer_known_runtimes(const std::string& package_id_or_name);

} // namespace igris::pm
