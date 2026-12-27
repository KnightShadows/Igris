#pragma once

#include "graphics.hpp"

#include <string>
#include <string_view>
#include <vector>

namespace scout {

// Returns true if URL path ends with a common image extension.
bool looks_like_image_url(std::string_view url);

// Returns true if Content-Type header indicates an image.
bool is_image_content_type(std::string_view content_type);

// Returns true if URL looks like a video (YouTube watch/shorts, .mp4, .webm, .mkv).
bool looks_like_video_url(std::string_view url);

// Decode PNG/JPEG/GIF/BMP/TIFF bytes and render as 24-bit RGB Unicode half-block (▀) rows.
// Returns empty vector if decoding fails or platform does not have GDI+.
std::vector<std::string> decode_image_to_ansi(const std::string& bytes,
                                              int max_cols,
                                              int max_rows,
                                              int& out_width,
                                              int& out_height);

// Stream and play a video URL directly INSIDE the terminal using yt-dlp + ffmpeg
// rendered as 24-bit RGB Unicode half-blocks (▀). Press 'q' or Esc to stop.
// Returns true if playback ran, false if stream could not be opened.
bool play_video_in_terminal(const std::string& url,
                            int term_cols,
                            int term_rows,
                            std::string& out_status,
                            igris::graphics::GraphicsProtocol proto = igris::graphics::GraphicsProtocol::Auto);

// Launch a video URL in mpv/ffplay/default browser externally.
std::string play_video_url(const std::string& url);

} // namespace scout
