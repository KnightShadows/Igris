#pragma once

#include <string>
#include <vector>

namespace igris::pm {

struct ProfileRecord {
    std::string name;
    std::string description;
    std::vector<std::string> packages;
};

// Serialize/deserialize a profile as simple JSON (no external JSON dependency).
std::string serialize_profile_json(const ProfileRecord& profile);
bool parse_profile_json(const std::string& json, ProfileRecord& out);

int cmd_profile(int argc, char** argv);

} // namespace igris::pm
