#pragma once

#include <string>
#include <vector>

namespace igris::pm {

struct PathEntryStatus {
    std::string entry;
    bool exists = false;
    bool duplicate = false;
};

// Split a Windows ';'-delimited PATH string and inspect existence/duplicates.
std::vector<PathEntryStatus> inspect_path_string(const std::string& path_value);

int cmd_env(int argc, char** argv);

} // namespace igris::pm
