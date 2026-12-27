#include "graphics.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdlib>
#include <string>
#include <vector>

namespace igris::graphics {

namespace {

std::string env_str(const char* name) {
    const char* v = std::getenv(name);
    return v ? std::string(v) : std::string{};
}

std::string to_lower_ascii(std::string_view sv) {
    std::string out(sv);
    for (char& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

inline void append_uint(std::string& out, int v) {
    if (v <= 0) {
        out.push_back('0');
        return;
    }
    char tmp[16];
    int len = 0;
    while (v > 0) {
        tmp[len++] = static_cast<char>('0' + (v % 10));
        v /= 10;
    }
    while (len > 0) out.push_back(tmp[--len]);
}

std::string base64_encode(const std::uint8_t* data, std::size_t len) {
    static constexpr char kTable[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve(((len + 2) / 3) * 4);
    for (std::size_t i = 0; i < len; i += 3) {
        const std::uint32_t a = data[i];
        const std::uint32_t b = (i + 1 < len) ? data[i + 1] : 0;
        const std::uint32_t c = (i + 2 < len) ? data[i + 2] : 0;
        const std::uint32_t n = (a << 16) | (b << 8) | c;
        out.push_back(kTable[(n >> 18) & 63]);
        out.push_back(kTable[(n >> 12) & 63]);
        out.push_back((i + 1 < len) ? kTable[(n >> 6) & 63] : '=');
        out.push_back((i + 2 < len) ? kTable[n & 63] : '=');
    }
    return out;
}

// Fast 64-color RGB222 quantization for real-time Sixel encoding without external deps.
inline int quantize_rgb222(std::uint8_t r, std::uint8_t g, std::uint8_t b) {
    return ((r >> 6) << 4) | ((g >> 6) << 2) | (b >> 6);
}

} // namespace

GraphicsProtocol detect_graphics_protocol() {
    if (!env_str("KITTY_WINDOW_ID").empty()) return GraphicsProtocol::Kitty;
    const std::string term = to_lower_ascii(env_str("TERM"));
    const std::string term_prog = to_lower_ascii(env_str("TERM_PROGRAM"));

    if (term.find("kitty") != std::string::npos || term_prog == "ghostty" || term_prog == "wezterm") {
        return GraphicsProtocol::Kitty;
    }
    if (!env_str("WT_SESSION").empty() || term.find("foot") != std::string::npos ||
        term.find("mlterm") != std::string::npos || term.find("sixel") != std::string::npos) {
        return GraphicsProtocol::Sixel;
    }
    return GraphicsProtocol::HalfBlock;
}

GraphicsProtocol resolve_protocol(GraphicsProtocol requested) {
    return (requested == GraphicsProtocol::Auto) ? detect_graphics_protocol() : requested;
}

GraphicsProtocol parse_protocol(std::string_view name) {
    const std::string low = to_lower_ascii(name);
    if (low == "sixel") return GraphicsProtocol::Sixel;
    if (low == "kitty") return GraphicsProtocol::Kitty;
    if (low == "halfblock" || low == "ansi" || low == "unicode") return GraphicsProtocol::HalfBlock;
    return GraphicsProtocol::Auto;
}

const char* protocol_name(GraphicsProtocol proto) {
    switch (proto) {
        case GraphicsProtocol::Sixel:     return "sixel";
        case GraphicsProtocol::Kitty:     return "kitty";
        case GraphicsProtocol::HalfBlock: return "halfblock";
        case GraphicsProtocol::Auto:      return "auto";
    }
    return "halfblock";
}

std::string encode_kitty_rgb24(const FrameBuffer& frame) {
    if (!frame.rgb24 || frame.width <= 0 || frame.height <= 0) return {};
    const std::size_t total_bytes = static_cast<std::size_t>(frame.width) *
                                    static_cast<std::size_t>(frame.height) * 3;
    const std::string b64 = base64_encode(frame.rgb24, total_bytes);

    constexpr std::size_t kChunk = 4096;
    std::string out;
    out.reserve(b64.size() + 256);

    for (std::size_t off = 0; off < b64.size(); off += kChunk) {
        const std::size_t len = std::min(kChunk, b64.size() - off);
        const bool first = (off == 0);
        const bool more = (off + len < b64.size());
        out.append("\x1b_G");
        if (first) {
            out.append("a=T,f=24,s=");
            append_uint(out, frame.width);
            out.append(",v=");
            append_uint(out, frame.height);
            out.append(",m=");
            out.push_back(more ? '1' : '0');
        } else {
            out.append("m=");
            out.push_back(more ? '1' : '0');
        }
        out.push_back(';');
        out.append(b64, off, len);
        out.append("\x1b\\");
    }
    return out;
}

std::string encode_sixel_rgb24(const FrameBuffer& frame) {
    if (!frame.rgb24 || frame.width <= 0 || frame.height <= 0) return {};
    const int w = frame.width;
    const int h = frame.height;

    std::string out;
    out.reserve(static_cast<std::size_t>(w * h / 2 + 1024));
    // DCS P1;P2;P3 q — P2=1 keeps background transparent where unset
    out.append("\x1bPq");
    out.append("\"1;1;");
    append_uint(out, w);
    out.push_back(';');
    append_uint(out, h);

    // Emit fixed 64-color RGB222 palette (0..63), values scaled 0..100 for Sixel.
    for (int idx = 0; idx < 64; ++idx) {
        const int r = (((idx >> 4) & 3) * 100) / 3;
        const int g = (((idx >> 2) & 3) * 100) / 3;
        const int b = ((idx & 3) * 100) / 3;
        out.push_back('#');
        append_uint(out, idx);
        out.append(";2;");
        append_uint(out, r);
        out.push_back(';');
        append_uint(out, g);
        out.push_back(';');
        append_uint(out, b);
    }

    std::array<std::uint8_t, 64> used{};
    std::vector<std::uint8_t> band(static_cast<std::size_t>(w * 6), 0);

    for (int y0 = 0; y0 < h; y0 += 6) {
        used.fill(0);
        const int rows_in_band = std::min(6, h - y0);
        for (int dy = 0; dy < rows_in_band; ++dy) {
            const std::uint8_t* row = frame.rgb24 + static_cast<std::size_t>((y0 + dy) * w * 3);
            for (int x = 0; x < w; ++x) {
                const int c = quantize_rgb222(row[x * 3 + 0], row[x * 3 + 1], row[x * 3 + 2]);
                band[static_cast<std::size_t>(dy * w + x)] = static_cast<std::uint8_t>(c);
                used[static_cast<std::size_t>(c)] = 1;
            }
        }

        bool first_color = true;
        for (int c = 0; c < 64; ++c) {
            if (!used[static_cast<std::size_t>(c)]) continue;
            if (!first_color) out.push_back('$'); // carriage return within same 6-row band
            first_color = false;
            out.push_back('#');
            append_uint(out, c);

            // RLE encode columns for color `c`
            int x = 0;
            while (x < w) {
                std::uint8_t mask = 0;
                for (int dy = 0; dy < rows_in_band; ++dy) {
                    if (band[static_cast<std::size_t>(dy * w + x)] == c) {
                        mask = static_cast<std::uint8_t>(mask | (1u << dy));
                    }
                }
                const char ch = static_cast<char>(63 + mask);
                int run = 1;
                while (x + run < w) {
                    std::uint8_t next_mask = 0;
                    for (int dy = 0; dy < rows_in_band; ++dy) {
                        if (band[static_cast<std::size_t>(dy * w + x + run)] == c) {
                            next_mask = static_cast<std::uint8_t>(next_mask | (1u << dy));
                        }
                    }
                    if (next_mask != mask) break;
                    ++run;
                }
                if (run >= 4) {
                    out.push_back('!');
                    append_uint(out, run);
                    out.push_back(ch);
                } else {
                    for (int k = 0; k < run; ++k) out.push_back(ch);
                }
                x += run;
            }
        }
        if (y0 + 6 < h) out.push_back('-'); // next 6-row band
    }

    out.append("\x1b\\");
    return out;
}

std::string encode_halfblock_rgb24(const FrameBuffer& frame) {
    if (!frame.rgb24 || frame.width <= 0 || frame.height <= 0) return {};
    const int w = frame.width;
    const int h = frame.height;
    std::string out;
    out.reserve(static_cast<std::size_t>(w * ((h + 1) / 2) * 24));

    for (int y = 0; y < h; y += 2) {
        const std::uint8_t* top = frame.rgb24 + static_cast<std::size_t>(y * w * 3);
        const std::uint8_t* bot = (y + 1 < h) ? (frame.rgb24 + static_cast<std::size_t>((y + 1) * w * 3)) : top;
        int prev_tr = -1, prev_tg = -1, prev_tb = -1;
        int prev_br = -1, prev_bg = -1, prev_bb = -1;

        for (int x = 0; x < w; ++x) {
            const int tr = top[x * 3 + 0], tg = top[x * 3 + 1], tb = top[x * 3 + 2];
            const int br = bot[x * 3 + 0], bg = bot[x * 3 + 1], bb = bot[x * 3 + 2];
            if (tr != prev_tr || tg != prev_tg || tb != prev_tb) {
                out.append("\x1b[38;2;");
                append_uint(out, tr); out.push_back(';');
                append_uint(out, tg); out.push_back(';');
                append_uint(out, tb); out.push_back('m');
                prev_tr = tr; prev_tg = tg; prev_tb = tb;
            }
            if (br != prev_br || bg != prev_bg || bb != prev_bb) {
                out.append("\x1b[48;2;");
                append_uint(out, br); out.push_back(';');
                append_uint(out, bg); out.push_back(';');
                append_uint(out, bb); out.push_back('m');
                prev_br = br; prev_bg = bg; prev_bb = bb;
            }
            out.append("\u2580");
        }
        out.append("\x1b[0m\r\n");
    }
    return out;
}

std::string encode_frame_rgb24(const FrameBuffer& frame, GraphicsProtocol protocol) {
    switch (resolve_protocol(protocol)) {
        case GraphicsProtocol::Sixel:     return encode_sixel_rgb24(frame);
        case GraphicsProtocol::Kitty:     return encode_kitty_rgb24(frame);
        case GraphicsProtocol::HalfBlock:
        case GraphicsProtocol::Auto:      return encode_halfblock_rgb24(frame);
    }
    return encode_halfblock_rgb24(frame);
}

} // namespace igris::graphics
