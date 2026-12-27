#include "media.hpp"
#include "graphics.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <conio.h>
#include <objidl.h>
#include <shellapi.h>
#include <gdiplus.h>
#endif

namespace scout {

namespace {

std::string to_lower_str(std::string_view sv) {
    std::string out(sv);
    for (char& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

std::string strip_query_fragment(std::string_view url) {
    const auto q = url.find_first_of("?#");
    if (q == std::string_view::npos) return std::string(url);
    return std::string(url.data(), q);
}

inline void append_u8(std::string& out, int v) {
    if (v < 0) v = 0;
    if (v > 255) v = 255;
    if (v >= 100) {
        out.push_back(static_cast<char>('0' + v / 100));
        out.push_back(static_cast<char>('0' + (v / 10) % 10));
        out.push_back(static_cast<char>('0' + v % 10));
    } else if (v >= 10) {
        out.push_back(static_cast<char>('0' + v / 10));
        out.push_back(static_cast<char>('0' + v % 10));
    } else {
        out.push_back(static_cast<char>('0' + v));
    }
}

void write_stdout_fast(const std::string& data) {
    if (data.empty()) return;
#ifdef _WIN32
    HANDLE h = GetStdHandle(STD_OUTPUT_HANDLE);
    const char* p = data.data();
    DWORD rem = static_cast<DWORD>(data.size());
    DWORD written = 0;
    while (rem > 0) {
        if (!WriteFile(h, p, rem, &written, nullptr) || written == 0) break;
        p += written;
        rem -= written;
    }
#else
    std::fwrite(data.data(), 1, data.size(), stdout);
    std::fflush(stdout);
#endif
}

std::string sanitize_url_for_cmd(const std::string& url) {
    std::string out;
    out.reserve(url.size());
    for (char c : url) {
        if (c == '"' || c == '\r' || c == '\n' || c == '`') continue;
        out.push_back(c);
    }
    return out;
}

#ifdef _WIN32
void ensure_gdiplus() {
    static ULONG_PTR token = 0;
    static bool initialized = false;
    if (!initialized) {
        Gdiplus::GdiplusStartupInput input;
        if (Gdiplus::GdiplusStartup(&token, &input, nullptr) == Gdiplus::Ok) {
            initialized = true;
        }
    }
}

std::string resolve_stream_url(const std::string& url) {
    const std::string low = to_lower_str(strip_query_fragment(url));
    if (low.size() >= 4 && (low.ends_with(".mp4") || low.ends_with(".webm") || low.ends_with(".mkv") || low.ends_with(".mov"))) {
        return url;
    }

    const std::string safe = sanitize_url_for_cmd(url);
    // Prefer standalone yt-dlp bundled by `igris setup` in %USERPROFILE%\.igris\bin
    std::string ytdlp_bin = "yt-dlp";
    if (const char* up = std::getenv("USERPROFILE")) {
        const std::string local = std::string(up) + "\\.igris\\bin\\yt-dlp.exe";
        if (GetFileAttributesA(local.c_str()) != INVALID_FILE_ATTRIBUTES) {
            ytdlp_bin = "\"" + local + "\"";
        }
    }
    const std::string cmd = ytdlp_bin + " --no-warnings -f \"18/bv*[height<=360]/bv*/b\" -g \"" + safe + "\" 2>nul";
    FILE* pipe = _popen(cmd.c_str(), "r");
    if (!pipe) return "";

    std::string stream_url;
    char buf[4096];
    if (std::fgets(buf, sizeof(buf), pipe)) {
        stream_url = buf;
        while (!stream_url.empty() && (stream_url.back() == '\r' || stream_url.back() == '\n' || stream_url.back() == ' ')) {
            stream_url.pop_back();
        }
    }
    _pclose(pipe);
    return stream_url;
}
#endif

} // namespace

bool looks_like_image_url(std::string_view url) {
    const std::string path = to_lower_str(strip_query_fragment(url));
    auto ends = [&](std::string_view ext) {
        return path.size() >= ext.size() &&
               path.compare(path.size() - ext.size(), ext.size(), ext) == 0;
    };
    return ends(".png") || ends(".jpg") || ends(".jpeg") ||
           ends(".gif") || ends(".bmp") || ends(".tif") || ends(".tiff");
}

bool is_image_content_type(std::string_view content_type) {
    const std::string ct = to_lower_str(content_type);
    return ct.find("image/png") != std::string::npos ||
           ct.find("image/jpeg") != std::string::npos ||
           ct.find("image/jpg") != std::string::npos ||
           ct.find("image/gif") != std::string::npos ||
           ct.find("image/bmp") != std::string::npos ||
           ct.find("image/tiff") != std::string::npos;
}

bool looks_like_video_url(std::string_view url) {
    const std::string low = to_lower_str(url);
    if (low.find("youtube.com/watch") != std::string::npos ||
        low.find("youtu.be/") != std::string::npos ||
        low.find("youtube.com/shorts/") != std::string::npos) {
        return true;
    }
    const std::string path = to_lower_str(strip_query_fragment(url));
    auto ends = [&](std::string_view ext) {
        return path.size() >= ext.size() &&
               path.compare(path.size() - ext.size(), ext.size(), ext) == 0;
    };
    return ends(".mp4") || ends(".webm") || ends(".mkv") || ends(".mov") || ends(".avi");
}

std::vector<std::string> decode_image_to_ansi(const std::string& bytes,
                                              int max_cols,
                                              int max_rows,
                                              int& out_width,
                                              int& out_height) {
    out_width = 0;
    out_height = 0;
#ifndef _WIN32
    (void)bytes; (void)max_cols; (void)max_rows;
    return {};
#else
    if (bytes.empty() || max_cols < 4 || max_rows < 2) return {};
    ensure_gdiplus();

    HGLOBAL hmem = GlobalAlloc(GMEM_MOVEABLE, bytes.size());
    if (!hmem) return {};
    void* mem_ptr = GlobalLock(hmem);
    if (!mem_ptr) { GlobalFree(hmem); return {}; }
    std::memcpy(mem_ptr, bytes.data(), bytes.size());
    GlobalUnlock(hmem);

    IStream* stream = nullptr;
    if (FAILED(CreateStreamOnHGlobal(hmem, TRUE, &stream)) || !stream) {
        GlobalFree(hmem);
        return {};
    }

    std::vector<std::string> rows;
    {
        Gdiplus::Bitmap src(stream);
        if (src.GetLastStatus() == Gdiplus::Ok) {
            const UINT sw = src.GetWidth();
            const UINT sh = src.GetHeight();
            if (sw > 0 && sh > 0) {
                out_width = static_cast<int>(sw);
                out_height = static_cast<int>(sh);

                const double scale = std::min(static_cast<double>(max_cols) / static_cast<double>(sw),
                                              static_cast<double>(max_rows * 2) / static_cast<double>(sh));
                const int dw = std::max(1, static_cast<int>(static_cast<double>(sw) * scale));
                int dh = std::max(2, static_cast<int>(static_cast<double>(sh) * scale));
                if (dh % 2 != 0) ++dh;

                Gdiplus::Bitmap scaled(dw, dh, PixelFormat32bppARGB);
                Gdiplus::Graphics gfx(&scaled);
                gfx.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBilinear);
                gfx.Clear(Gdiplus::Color(255, 13, 14, 19));
                gfx.DrawImage(&src, 0, 0, dw, dh);

                Gdiplus::Rect rect(0, 0, dw, dh);
                Gdiplus::BitmapData bdata{};
                if (scaled.LockBits(&rect, Gdiplus::ImageLockModeRead, PixelFormat32bppARGB, &bdata) == Gdiplus::Ok) {
                    const auto* base = static_cast<const unsigned char*>(bdata.Scan0);
                    const int stride = bdata.Stride;
                    rows.reserve(static_cast<std::size_t>(dh / 2));

                    for (int y = 0; y < dh; y += 2) {
                        std::string line;
                        line.reserve(static_cast<std::size_t>(dw * 28));
                        const unsigned char* row_top = base + y * stride;
                        const unsigned char* row_bot = (y + 1 < dh) ? (base + (y + 1) * stride) : row_top;

                        int prev_tr = -1, prev_tg = -1, prev_tb = -1;
                        int prev_br = -1, prev_bg = -1, prev_bb = -1;

                        for (int x = 0; x < dw; ++x) {
                            const int tb = row_top[x * 4 + 0];
                            const int tg = row_top[x * 4 + 1];
                            const int tr = row_top[x * 4 + 2];
                            const int bb = row_bot[x * 4 + 0];
                            const int bg = row_bot[x * 4 + 1];
                            const int br = row_bot[x * 4 + 2];

                            if (tr != prev_tr || tg != prev_tg || tb != prev_tb) {
                                line.append("\x1b[38;2;");
                                append_u8(line, tr); line.push_back(';');
                                append_u8(line, tg); line.push_back(';');
                                append_u8(line, tb); line.push_back('m');
                                prev_tr = tr; prev_tg = tg; prev_tb = tb;
                            }
                            if (br != prev_br || bg != prev_bg || bb != prev_bb) {
                                line.append("\x1b[48;2;");
                                append_u8(line, br); line.push_back(';');
                                append_u8(line, bg); line.push_back(';');
                                append_u8(line, bb); line.push_back('m');
                                prev_br = br; prev_bg = bg; prev_bb = bb;
                            }
                            line.append("\u2580");
                        }
                        line.append("\x1b[0m");
                        rows.push_back(std::move(line));
                    }
                    scaled.UnlockBits(&bdata);
                }
            }
        }
    }

    stream->Release();
    return rows;
#endif
}

bool play_video_in_terminal(const std::string& url,
                            int term_cols,
                            int term_rows,
                            std::string& out_status,
                            igris::graphics::GraphicsProtocol requested_proto) {
#ifndef _WIN32
    (void)url; (void)term_cols; (void)term_rows; (void)requested_proto;
    out_status = "In-terminal video player currently requires Windows yt-dlp + ffmpeg.";
    return false;
#else
    const std::string stream_url = resolve_stream_url(url);
    if (stream_url.empty()) {
        out_status = "Could not resolve video stream via yt-dlp. Press Ctrl+O for external player.";
        return false;
    }

    auto proto = igris::graphics::resolve_protocol(requested_proto);
    const bool pixel_mode = (proto == igris::graphics::GraphicsProtocol::Sixel ||
                             proto == igris::graphics::GraphicsProtocol::Kitty);
    const int w = pixel_mode ? std::max(160, std::min(640, term_cols * 4)) : std::max(32, std::min(160, term_cols));
    const int vh = pixel_mode ? std::max(120, std::min(360, (term_rows - 2) * 8)) : std::max(16, (term_rows - 2) * 2);
    const int fps = pixel_mode ? 10 : 12;
    const auto frame_period = std::chrono::microseconds(1000000 / fps);
    const std::string safe_stream = sanitize_url_for_cmd(stream_url);
    const std::string cmd =
        "ffmpeg -loglevel quiet -i \"" + safe_stream + "\" -vf \"scale=" +
        std::to_string(w) + ":" + std::to_string(vh) +
        ":flags=fast_bilinear\" -r " + std::to_string(fps) + " -f rawvideo -pix_fmt rgb24 -";

    FILE* pipe = _popen(cmd.c_str(), "rb");
    if (!pipe) {
        out_status = "Failed to launch ffmpeg video stream.";
        return false;
    }

    const std::size_t frame_bytes = static_cast<std::size_t>(w) * static_cast<std::size_t>(vh) * 3;
    std::vector<unsigned char> frame(frame_bytes);
    std::string ansi;
    ansi.reserve(static_cast<std::size_t>(w * (vh / 2) * 16 + 256));

    write_stdout_fast("\x1b[2J\x1b[?25l");
    int frames_played = 0;
    bool paused = false;
    auto next_frame_at = std::chrono::steady_clock::now();

    while (true) {
        while (_kbhit()) {
            const int ch = _getch();
            if (ch == 'q' || ch == 'Q' || ch == 27 || ch == 3) {
                _pclose(pipe);
                out_status = "Stopped playback (" + std::to_string(frames_played) + " frames)";
                return frames_played > 0;
            }
            if (ch == ' ') {
                paused = !paused;
                if (!paused) next_frame_at = std::chrono::steady_clock::now();
            } else if (ch == 'm' || ch == 'M') {
                if (proto == igris::graphics::GraphicsProtocol::HalfBlock) proto = igris::graphics::GraphicsProtocol::Sixel;
                else if (proto == igris::graphics::GraphicsProtocol::Sixel) proto = igris::graphics::GraphicsProtocol::Kitty;
                else proto = igris::graphics::GraphicsProtocol::HalfBlock;
            }
        }

        if (paused) {
            std::this_thread::sleep_for(std::chrono::milliseconds(40));
            continue;
        }

        const std::size_t got = std::fread(frame.data(), 1, frame_bytes, pipe);
        if (got < frame_bytes) break;

        ansi.clear();
        ansi.append("\x1b[?2026h\x1b[H", 11);
        igris::graphics::FrameBuffer fb{w, vh, frame.data()};
        ansi.append(igris::graphics::encode_frame_rgb24(fb, proto));
        ansi.append("\r\n\x1b[48;2;185;42;56m\x1b[1;38;2;255;255;255m IGRIS PLAYER [");
        ansi.append(igris::graphics::protocol_name(proto));
        ansi.append("]  |  Space: Pause  m: Mode  q/Esc: Quit  \x1b[0m\x1b[K\x1b[?2026l");
        write_stdout_fast(ansi);
        ++frames_played;

        next_frame_at += frame_period;
        const auto now = std::chrono::steady_clock::now();
        if (next_frame_at > now) {
            std::this_thread::sleep_until(next_frame_at);
        } else {
            next_frame_at = now;
        }
    }

    _pclose(pipe);
    if (frames_played == 0) {
        out_status = "No video frames decoded. Press Ctrl+O to open externally.";
        return false;
    }
    out_status = "Finished playback (" + std::to_string(frames_played) + " frames)";
    return true;
#endif
}

std::string play_video_url(const std::string& url) {
#ifdef _WIN32
    HINSTANCE res = ShellExecuteA(nullptr, "open", "mpv", url.c_str(), nullptr, SW_SHOWNORMAL);
    if (reinterpret_cast<INT_PTR>(res) > 32) {
        return "Playing video in mpv: " + url;
    }
    res = ShellExecuteA(nullptr, "open", "ffplay", ("-autoexit \"" + url + "\"").c_str(), nullptr, SW_SHOWNORMAL);
    if (reinterpret_cast<INT_PTR>(res) > 32) {
        return "Playing video in ffplay: " + url;
    }
    ShellExecuteA(nullptr, "open", url.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    return "Opened video in default player/browser: " + url;
#else
    return "Video playback opened externally: " + url;
#endif
}

} // namespace scout
