#pragma once

#include <cstdint>
#include <string>
#include <string_view>

namespace igris::graphics {

enum class GraphicsProtocol {
    Auto,
    Sixel,
    Kitty,
    HalfBlock
};

struct FrameBuffer {
    int width = 0;
    int height = 0;
    const std::uint8_t* rgb24 = nullptr; // tightly packed width * height * 3 bytes (R, G, B)
};

// Detect the best supported terminal graphics protocol from environment variables.
// Returns Sixel, Kitty, or HalfBlock (never Auto).
GraphicsProtocol detect_graphics_protocol();

// Resolve Auto using detect_graphics_protocol().
GraphicsProtocol resolve_protocol(GraphicsProtocol requested);

// Parse protocol name ("auto", "sixel", "kitty", "halfblock", "ansi").
GraphicsProtocol parse_protocol(std::string_view name);

// Human-readable protocol name.
const char* protocol_name(GraphicsProtocol proto);

// Encode an RGB24 frame using the Kitty Graphics Protocol (base64 + 4096-byte chunks).
std::string encode_kitty_rgb24(const FrameBuffer& frame);

// Encode an RGB24 frame using the Sixel Graphics Protocol (quantized palette + 6-row bands).
std::string encode_sixel_rgb24(const FrameBuffer& frame);

// Encode an RGB24 frame using 24-bit RGB Unicode half-blocks (▀) — universal fallback.
std::string encode_halfblock_rgb24(const FrameBuffer& frame);

// Unified dispatcher for any requested protocol (resolving Auto automatically).
std::string encode_frame_rgb24(const FrameBuffer& frame, GraphicsProtocol protocol = GraphicsProtocol::Auto);

} // namespace igris::graphics
