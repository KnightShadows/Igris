#pragma once

namespace igris::pm {

// Search and download PDFs from the command line (Wikimedia Commons + arXiv fallback).
// Usage:
//   igris pdf search <query> [--limit N] [--json] [--download] [--out <dir>]
//   igris pdf download <query|url> [--limit N] [--out <dir>]
int cmd_pdf(int argc, char** argv);

// Search or download videos from the command line.
// Direct .mp4/.webm/.mkv/.mov URLs stream natively via WinHTTP/libcurl.
// Platform URLs (YouTube, X, etc.) delegate to yt-dlp if installed.
// Usage:
//   igris video search <query> [--limit N] [--json] [--download] [--out <dir>]
//   igris video download <url|query> [--limit N] [--out <dir>] [--audio]
int cmd_video(int argc, char** argv);

} // namespace igris::pm
