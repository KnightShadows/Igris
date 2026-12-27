#pragma once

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

// Launch a video URL in mpv/ffplay/vlc if installed, otherwise default OS handler.
// Returns a short status message for the UI toast bar.
std::string play_video_url(const std::string& url);

} // namespace scout
