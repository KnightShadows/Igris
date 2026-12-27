#include "media.hpp"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <string>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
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

                // Target pixel dimensions (each terminal row encodes 2 vertical pixels via ▀)
                const double target_max_w = static_cast<double>(max_cols);
                const double target_max_h = static_cast<double>(max_rows * 2);
                const double scale = std::min(target_max_w / static_cast<double>(sw),
                                              target_max_h / static_cast<double>(sh));
                const int dw = std::max(1, static_cast<int>(static_cast<double>(sw) * scale));
                int dh = std::max(2, static_cast<int>(static_cast<double>(sh) * scale));
                if (dh % 2 != 0) ++dh;

                Gdiplus::Bitmap scaled(dw, dh, PixelFormat32bppARGB);
                Gdiplus::Graphics gfx(&scaled);
                gfx.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBilinear);
                gfx.Clear(Gdiplus::Color(255, 13, 14, 19)); // match obsidian page bg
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
                            line.append("\u2580"); // upper half block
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

std::string play_video_url(const std::string& url) {
#ifdef _WIN32
    // Try mpv first for fast native video playback, else fallback to default browser/player.
    const HINSTANCE res = ShellExecuteA(nullptr, "open", "mpv", url.c_str(), nullptr, SW_SHOWNORMAL);
    if (reinterpret_cast<INT_PTR>(res) > 32) {
        return "Playing video in mpv: " + url;
    }
    ShellExecuteA(nullptr, "open", url.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    return "Opened video in default player/browser: " + url;
#else
    return "Video playback opened externally: " + url;
#endif
}

} // namespace scout
