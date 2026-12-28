#pragma once

namespace igris::pm {

// Unified Windows system management CLI (`igris sys <subcommand>`):
//   info     - OS, CPU, RAM, disk summary
//   disk     - Drive total/free space
//   ports    - Active listening ports & PIDs
//   ps       - Running processes (optional name filter)
//   kill     - Stop process by PID or image name
//   services - List Windows services (optional filter)
//   ip       - Show network IP addresses
//   clean    - Clean user %TEMP% directory (--dry-run supported)
int cmd_sys(int argc, char** argv);

} // namespace igris::pm
