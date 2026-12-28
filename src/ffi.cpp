#include "ffi.hpp"
#include "browser_engine.hpp"
#include "headless.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <objidl.h>
#include <gdiplus.h>
#endif

namespace {

std::string sanitize_tsv_field(const std::string& in) {
    std::string out;
    out.reserve(in.size());
    for (char c : in) {
        if (c == '\r' || c == '\n' || c == '\t') {
            out.push_back(' ');
        } else {
            out.push_back(c);
        }
    }
    return out;
}

struct EngineSlot {
    scout::BrowserEngine engine;
    std::string last_output;
    std::string last_nav_url;
    scout::NavigateResult last_nav;
    std::vector<unsigned char> last_rgb;
    std::mutex call_mu;

    EngineSlot() {
        engine.load_state();
    }
};

std::mutex g_table_mu;
std::uint64_t g_next_id = 1;
std::unordered_map<std::uint64_t, std::unique_ptr<EngineSlot>> g_engines;

EngineSlot* find_slot(std::uint64_t handle) {
    std::lock_guard<std::mutex> lock(g_table_mu);
    const auto it = g_engines.find(handle);
    if (it == g_engines.end()) return nullptr;
    return it->second.get();
}

} // namespace

extern "C" {

IGRIS_FFI_API std::uint64_t igris_engine_create() {
    auto slot = std::make_unique<EngineSlot>();
    std::lock_guard<std::mutex> lock(g_table_mu);
    const std::uint64_t id = g_next_id++;
    g_engines.emplace(id, std::move(slot));
    return id;
}

IGRIS_FFI_API void igris_engine_destroy(std::uint64_t handle) {
    std::lock_guard<std::mutex> lock(g_table_mu);
    g_engines.erase(handle);
}

IGRIS_FFI_API const char* igris_engine_navigate(std::uint64_t handle, const char* url, int wrap_width) {
    EngineSlot* slot = find_slot(handle);
    if (!slot) return "Error: invalid engine handle";
    std::lock_guard<std::mutex> lock(slot->call_mu);

    const std::string target = url ? url : "";
    const int width = wrap_width > 20 ? wrap_width : 88;
    const auto r = slot->engine.navigate(target, width, false, false);
    if (!r.error.empty()) {
        slot->last_output = "Error: " + r.error;
        return slot->last_output.c_str();
    }
    slot->last_nav_url = r.url;
    slot->last_nav = r;

    slot->last_output.clear();
    slot->last_output.append(r.page.title);
    slot->last_output.push_back('\n');
    slot->last_output.append(r.url);
    slot->last_output.append("\n\n");
    for (std::size_t i = 0; i < r.page.lines.size() && i < 300; ++i) {
        slot->last_output.append(r.page.lines[i].text);
        slot->last_output.push_back('\n');
    }
    return slot->last_output.c_str();
}

IGRIS_FFI_API const char* igris_engine_navigate_ex(std::uint64_t handle,
                                                   const char* url,
                                                   int wrap_width,
                                                   int force_fresh,
                                                   int incognito) {
    EngineSlot* slot = find_slot(handle);
    if (!slot) return "ERR\tInvalid engine handle";
    std::lock_guard<std::mutex> lock(slot->call_mu);

    const std::string target = url ? url : "";
    const int width = wrap_width > 20 ? wrap_width : 88;
    const auto r = slot->engine.navigate(target, width, force_fresh != 0, incognito != 0);
    if (!r.error.empty()) {
        slot->last_output = "ERR\t" + sanitize_tsv_field(r.error);
        return slot->last_output.c_str();
    }

    slot->last_nav_url = r.url;
    slot->last_nav = r;

    char meta_buf[128];
    std::snprintf(meta_buf, sizeof(meta_buf), "META\t%d\t%zu\t%.1f\t%d\n",
                  r.status_code, r.bytes, r.elapsed_ms, r.from_cache ? 1 : 0);

    slot->last_output.clear();
    slot->last_output.append("OK\n");
    slot->last_output.append("TITLE\t");
    slot->last_output.append(sanitize_tsv_field(r.page.title));
    slot->last_output.push_back('\n');
    slot->last_output.append("URL\t");
    slot->last_output.append(sanitize_tsv_field(r.url));
    slot->last_output.push_back('\n');
    slot->last_output.append(meta_buf);

    for (std::size_t i = 0; i < r.page.lines.size() && i < 800; ++i) {
        slot->last_output.append("LINE\t");
        slot->last_output.append(std::to_string(static_cast<int>(r.page.lines[i].kind)));
        slot->last_output.push_back('\t');
        slot->last_output.append(sanitize_tsv_field(r.page.lines[i].text));
        slot->last_output.push_back('\n');
    }

    for (std::size_t i = 0; i < r.page.links.size() && i < 300; ++i) {
        slot->last_output.append("LINK\t");
        slot->last_output.append(std::to_string(r.page.links[i].index));
        slot->last_output.push_back('\t');
        slot->last_output.append(sanitize_tsv_field(r.page.links[i].text));
        slot->last_output.push_back('\t');
        slot->last_output.append(sanitize_tsv_field(r.page.links[i].url));
        slot->last_output.push_back('\n');
    }

    return slot->last_output.c_str();
}

IGRIS_FFI_API const char* igris_engine_search(std::uint64_t handle, const char* query) {
    EngineSlot* slot = find_slot(handle);
    if (!slot) return "Error: invalid engine handle";
    std::lock_guard<std::mutex> lock(slot->call_mu);

    const std::string q = query ? query : "";
    const auto r = slot->engine.search_web(q, false, false);
    if (!r.error.empty()) {
        slot->last_output = "Error: " + r.error;
        return slot->last_output.c_str();
    }

    slot->last_output.clear();
    for (std::size_t i = 0; i < r.results.size() && i < 15; ++i) {
        slot->last_output.push_back('[');
        slot->last_output.append(std::to_string(i + 1));
        slot->last_output.append("] ");
        slot->last_output.append(r.results[i].title);
        slot->last_output.append("\n    ");
        slot->last_output.append(r.results[i].url);
        slot->last_output.append("\n    ");
        slot->last_output.append(r.results[i].snippet);
        slot->last_output.append("\n\n");
    }
    return slot->last_output.c_str();
}

IGRIS_FFI_API const char* igris_engine_bookmarks(std::uint64_t handle) {
    EngineSlot* slot = find_slot(handle);
    if (!slot) return "";
    std::lock_guard<std::mutex> lock(slot->call_mu);

    slot->last_output.clear();
    for (const auto& b : slot->engine.bookmarks()) {
        slot->last_output.append(b.title);
        slot->last_output.append(" -> ");
        slot->last_output.append(b.url);
        slot->last_output.push_back('\n');
    }
    if (slot->last_output.empty()) {
        slot->last_output = "No bookmarks saved.";
    }
    return slot->last_output.c_str();
}

IGRIS_FFI_API const char* igris_engine_history(std::uint64_t handle) {
    EngineSlot* slot = find_slot(handle);
    if (!slot) return "";
    std::lock_guard<std::mutex> lock(slot->call_mu);

    slot->last_output.clear();
    for (const auto& h : slot->engine.history()) {
        slot->last_output.append(h.is_url ? "[web] " : "[qry] ");
        slot->last_output.append(h.title);
        slot->last_output.append(" -> ");
        slot->last_output.append(h.target);
        slot->last_output.push_back('\n');
    }
    if (slot->last_output.empty()) {
        slot->last_output = "No history recorded.";
    }
    return slot->last_output.c_str();
}

IGRIS_FFI_API const char* igris_engine_downloads(std::uint64_t handle) {
    EngineSlot* slot = find_slot(handle);
    if (!slot) return "";
    std::lock_guard<std::mutex> lock(slot->call_mu);

    slot->last_output.clear();
    for (const auto& d : slot->engine.downloads()) {
        slot->last_output.append(d.filename);
        slot->last_output.append(" (");
        slot->last_output.append(std::to_string(d.bytes));
        slot->last_output.append(" bytes) <- ");
        slot->last_output.append(d.url);
        slot->last_output.push_back('\n');
    }
    if (slot->last_output.empty()) {
        slot->last_output = "No downloads saved.";
    }
    return slot->last_output.c_str();
}

IGRIS_FFI_API const char* igris_engine_cookies(std::uint64_t handle) {
    EngineSlot* slot = find_slot(handle);
    if (!slot) return "";
    std::lock_guard<std::mutex> lock(slot->call_mu);

    slot->last_output.clear();
    for (const auto& c : slot->engine.cookies()) {
        slot->last_output.append(c.host);
        slot->last_output.append(": ");
        slot->last_output.append(c.name);
        slot->last_output.append(" -> ");
        slot->last_output.append(c.value);
        slot->last_output.push_back('\n');
    }
    if (slot->last_output.empty()) {
        slot->last_output = "No cookies stored.";
    }
    return slot->last_output.c_str();
}

IGRIS_FFI_API const char* igris_engine_status(std::uint64_t handle) {
    EngineSlot* slot = find_slot(handle);
    if (!slot) return "engine offline";
    std::lock_guard<std::mutex> lock(slot->call_mu);

    const std::string js_tag = scout::headless_engine_name();
    slot->last_output =
        "bookmarks=" + std::to_string(slot->engine.bookmarks().size()) +
        " history=" + std::to_string(slot->engine.history().size()) +
        " cookies=" + std::to_string(slot->engine.cookies().size()) +
        " cached_pages=" + std::to_string(slot->engine.cached_pages()) +
        " ads_blocked=" + std::to_string(slot->engine.blocked_count()) +
        " js_engine=" + js_tag;
    return slot->last_output.c_str();
}

IGRIS_FFI_API int igris_engine_toggle_bookmark(std::uint64_t handle, const char* title, const char* url) {
    EngineSlot* slot = find_slot(handle);
    if (!slot || !url) return 0;
    std::lock_guard<std::mutex> lock(slot->call_mu);
    const std::string t = title ? title : url;
    const std::string u = url;
    return slot->engine.toggle_bookmark(t, u) ? 1 : 0;
}

IGRIS_FFI_API const char* igris_engine_save_page(std::uint64_t handle, const char* url) {
    EngineSlot* slot = find_slot(handle);
    if (!slot) return "Error: invalid engine handle";
    std::lock_guard<std::mutex> lock(slot->call_mu);

    const std::string target = url ? url : "";
    if (!slot->last_nav_url.empty() && (target.empty() || target == slot->last_nav_url)) {
        const auto d = slot->engine.save_page(slot->last_nav.page.title, slot->last_nav.url, slot->last_nav.page);
        slot->last_output = "Saved " + d.filename + " (" + std::to_string(d.bytes) + " bytes)";
        return slot->last_output.c_str();
    }
    if (target.empty()) {
        slot->last_output = "Error: no page loaded to save";
        return slot->last_output.c_str();
    }
    const auto r = slot->engine.navigate(target, 88, false, false);
    if (!r.error.empty()) {
        slot->last_output = "Error: " + r.error;
        return slot->last_output.c_str();
    }
    const auto d = slot->engine.save_page(r.page.title, r.url, r.page);
    slot->last_output = "Saved " + d.filename + " (" + std::to_string(d.bytes) + " bytes)";
    return slot->last_output.c_str();
}

IGRIS_FFI_API const unsigned char* igris_engine_render_rgb24(std::uint64_t handle,
                                                             const char* url,
                                                             int max_cols,
                                                             int max_rows,
                                                             int* out_w,
                                                             int* out_h) {
    if (out_w) *out_w = 0;
    if (out_h) *out_h = 0;
#ifndef _WIN32
    (void)handle; (void)url; (void)max_cols; (void)max_rows;
    return nullptr;
#else
    EngineSlot* slot = find_slot(handle);
    if (!slot || !url || max_cols < 8 || max_rows < 4) return nullptr;
    std::lock_guard<std::mutex> lock(slot->call_mu);

    const std::string obscura = scout::find_obscura_binary();
    if (obscura.empty()) return nullptr;

    const std::filesystem::path png_path =
        std::filesystem::temp_directory_path() / "igris_tui_viewport.png";
    std::error_code ec;
    std::filesystem::remove(png_path, ec);

    std::string target = url;
    std::string safe_url;
    safe_url.reserve(target.size());
    for (char c : target) {
        if (c == '"' || c == '\r' || c == '\n' || c == '`') continue;
        safe_url.push_back(c);
    }

    std::string cmdline = "\"" + obscura + "\" fetch \"" + safe_url +
        "\" --screenshot \"" + png_path.string() + "\" --timeout 20";
    std::vector<char> mutable_cmd(cmdline.begin(), cmdline.end());
    mutable_cmd.push_back('\0');

    HANDLE h_nul = CreateFileA("NUL", GENERIC_WRITE, FILE_SHARE_WRITE, nullptr,
                               OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    STARTUPINFOA si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW | STARTF_USESTDHANDLES;
    si.wShowWindow = SW_HIDE;
    if (h_nul != INVALID_HANDLE_VALUE) {
        si.hStdOutput = h_nul;
        si.hStdError = h_nul;
    }
    PROCESS_INFORMATION pi{};
    if (CreateProcessA(nullptr, mutable_cmd.data(), nullptr, nullptr,
                       h_nul != INVALID_HANDLE_VALUE ? TRUE : FALSE,
                       CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
        WaitForSingleObject(pi.hProcess, 22000);
        TerminateProcess(pi.hProcess, 0);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
    if (h_nul != INVALID_HANDLE_VALUE) CloseHandle(h_nul);

    if (!std::filesystem::exists(png_path)) return nullptr;

    std::ifstream in(png_path, std::ios::binary);
    std::string bytes((std::istreambuf_iterator<char>(in)),
                      std::istreambuf_iterator<char>());
    if (bytes.empty()) return nullptr;

    static ULONG_PTR gdip_token = 0;
    static bool gdip_ok = false;
    if (!gdip_ok) {
        Gdiplus::GdiplusStartupInput input;
        if (Gdiplus::GdiplusStartup(&gdip_token, &input, nullptr) == Gdiplus::Ok) {
            gdip_ok = true;
        }
    }
    if (!gdip_ok) return nullptr;

    HGLOBAL hmem = GlobalAlloc(GMEM_MOVEABLE, bytes.size());
    if (!hmem) return nullptr;
    void* mem_ptr = GlobalLock(hmem);
    if (!mem_ptr) { GlobalFree(hmem); return nullptr; }
    std::memcpy(mem_ptr, bytes.data(), bytes.size());
    GlobalUnlock(hmem);

    IStream* stream = nullptr;
    if (FAILED(CreateStreamOnHGlobal(hmem, TRUE, &stream)) || !stream) {
        GlobalFree(hmem);
        return nullptr;
    }

    bool ok = false;
    {
        Gdiplus::Bitmap src(stream);
        if (src.GetLastStatus() == Gdiplus::Ok && src.GetWidth() > 0 && src.GetHeight() > 0) {
            const double sw = static_cast<double>(src.GetWidth());
            const double sh = static_cast<double>(src.GetHeight());
            const double scale = std::min(static_cast<double>(max_cols) / sw,
                                          static_cast<double>(max_rows * 2) / sh);
            const int dw = std::max(1, static_cast<int>(sw * scale));
            int dh = std::max(2, static_cast<int>(sh * scale));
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
                slot->last_rgb.resize(static_cast<std::size_t>(dw) * static_cast<std::size_t>(dh) * 3);
                std::size_t idx = 0;
                for (int y = 0; y < dh; ++y) {
                    const unsigned char* row = base + y * stride;
                    for (int x = 0; x < dw; ++x) {
                        slot->last_rgb[idx++] = row[x * 4 + 2]; // R
                        slot->last_rgb[idx++] = row[x * 4 + 1]; // G
                        slot->last_rgb[idx++] = row[x * 4 + 0]; // B
                    }
                }
                scaled.UnlockBits(&bdata);
                if (out_w) *out_w = dw;
                if (out_h) *out_h = dh;
                ok = true;
            }
        }
    }
    stream->Release();
    return ok ? slot->last_rgb.data() : nullptr;
#endif
}

} // extern "C"
