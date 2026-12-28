#include "ffi.hpp"
#include "browser_engine.hpp"

#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>

namespace {

struct EngineSlot {
    scout::BrowserEngine engine;
    std::string last_output;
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

IGRIS_FFI_API const char* igris_engine_status(std::uint64_t handle) {
    EngineSlot* slot = find_slot(handle);
    if (!slot) return "engine offline";
    std::lock_guard<std::mutex> lock(slot->call_mu);

    slot->last_output =
        "bookmarks=" + std::to_string(slot->engine.bookmarks().size()) +
        " history=" + std::to_string(slot->engine.history().size()) +
        " cookies=" + std::to_string(slot->engine.cookies().size()) +
        " cached_pages=" + std::to_string(slot->engine.cached_pages()) +
        " ads_blocked=" + std::to_string(slot->engine.blocked_count());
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

} // extern "C"
