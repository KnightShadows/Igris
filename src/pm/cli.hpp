#pragma once

#include <string>

namespace igris::pm {

// Handle IGRIS CLI package/dependency management commands.
// Returns process exit code.
int cmd_pm_search(int argc, char** argv);
int cmd_install(int argc, char** argv);
int cmd_uninstall(int argc, char** argv);
int cmd_upgrade(int argc, char** argv);
int cmd_list(int argc, char** argv);
int cmd_info(int argc, char** argv);
int cmd_outdated(int argc, char** argv);
int cmd_history(int argc, char** argv);
int cmd_doctor(int argc, char** argv);
int cmd_deps(int argc, char** argv);
int cmd_sync(int argc, char** argv);

} // namespace igris::pm
