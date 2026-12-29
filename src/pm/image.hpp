#pragma once

namespace igris::pm {

// Search and download images from the command line via Wikimedia Commons.
// Usage:
//   igris image search <query> [--limit N] [--json] [--download] [--out <dir>]
//   igris image download <query> [--limit N] [--out <dir>]
int cmd_image(int argc, char** argv);

} // namespace igris::pm
