#include "tui.hpp"
#include "css.hpp"
#include "ddg.hpp"
#include "display_list.hpp"
#include "dom.hpp"
#include "html.hpp"
#include "indexer.hpp"
#include "layout.hpp"
#include "media.hpp"
#include "net.hpp"
#include "tokenizer.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <string>
#include <unordered_map>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>
#else
#include <sys/ioctl.h>
#include <termios.h>
#include <unistd.h>
#endif

namespace scout {

namespace {

constexpr const char* kBookmarksFile = ".igris_bookmarks.txt";

enum class KeyType {
    None, Char, Backspace, Delete, Enter, Tab, Escape,
    Up, Down, Left, Right, Home, End, PageUp, PageDown,
    AltLeft, AltRight,
    CtrlL, CtrlU, CtrlT, CtrlW, CtrlTab, CtrlQ, CtrlC, CtrlR,
    CtrlD, CtrlB, CtrlH, CtrlF, CtrlS, CtrlY, CtrlO, CtrlP,
    WheelUp, WheelDown, MouseClick,
    Resize
};

struct KeyEvent {
    KeyType type = KeyType::None;
    char ch = 0;
    int x = 0;
    int y = 0;
};

struct TermSize {
    int cols = 100;
    int rows = 30;
};

class TerminalGuard {
public:
    TerminalGuard() {
#ifdef _WIN32
        h_in_ = GetStdHandle(STD_INPUT_HANDLE);
        h_out_ = GetStdHandle(STD_OUTPUT_HANDLE);
        GetConsoleMode(h_in_, &orig_in_mode_);
        GetConsoleMode(h_out_, &orig_out_mode_);
        SetConsoleMode(h_out_, orig_out_mode_ | ENABLE_VIRTUAL_TERMINAL_PROCESSING | ENABLE_PROCESSED_OUTPUT);
        SetConsoleMode(h_in_, (orig_in_mode_ & ~(ENABLE_LINE_INPUT | ENABLE_ECHO_INPUT | ENABLE_PROCESSED_INPUT | ENABLE_QUICK_EDIT_MODE))
                                | ENABLE_WINDOW_INPUT | ENABLE_MOUSE_INPUT | ENABLE_EXTENDED_FLAGS);
        SetConsoleOutputCP(CP_UTF8);
#else
        tcgetattr(STDIN_FILENO, &orig_termios_);
        termios raw = orig_termios_;
        raw.c_lflag &= static_cast<tcflag_t>(~(ECHO | ICANON | ISIG | IEXTEN));
        raw.c_iflag &= static_cast<tcflag_t>(~(IXON | ICRNL));
        raw.c_cc[VMIN] = 1;
        raw.c_cc[VTIME] = 0;
        tcsetattr(STDIN_FILENO, TCSAFLUSH, &raw);
#endif
        write_raw("\x1b[?1049h\x1b[?25l\x1b[2J\x1b[H");
    }

    ~TerminalGuard() {
        write_raw("\x1b[0m\x1b[?25h\x1b[?1049l");
#ifdef _WIN32
        SetConsoleMode(h_in_, orig_in_mode_);
        SetConsoleMode(h_out_, orig_out_mode_);
#else
        tcsetattr(STDIN_FILENO, TCSAFLUSH, &orig_termios_);
#endif
    }

    TerminalGuard(const TerminalGuard&) = delete;
    TerminalGuard& operator=(const TerminalGuard&) = delete;

    static void write_raw(const std::string& data) {
        if (data.empty()) return;
#ifdef _WIN32
        HANDLE h = GetStdHandle(STD_OUTPUT_HANDLE);
        DWORD written = 0;
        const char* p = data.data();
        DWORD remaining = static_cast<DWORD>(data.size());
        while (remaining > 0) {
            if (!WriteFile(h, p, remaining, &written, nullptr) || written == 0) break;
            p += written;
            remaining -= written;
        }
#else
        const char* p = data.data();
        std::size_t remaining = data.size();
        while (remaining > 0) {
            const ssize_t n = ::write(STDOUT_FILENO, p, remaining);
            if (n <= 0) break;
            p += n;
            remaining -= static_cast<std::size_t>(n);
        }
#endif
    }

    TermSize size() const {
        TermSize ts;
#ifdef _WIN32
        CONSOLE_SCREEN_BUFFER_INFO csbi{};
        if (GetConsoleScreenBufferInfo(h_out_, &csbi)) {
            ts.cols = std::max(56, static_cast<int>(csbi.srWindow.Right - csbi.srWindow.Left + 1));
            ts.rows = std::max(16, static_cast<int>(csbi.srWindow.Bottom - csbi.srWindow.Top + 1));
        }
#else
        winsize ws{};
        if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) == 0 && ws.ws_col > 0 && ws.ws_row > 0) {
            ts.cols = std::max(56, static_cast<int>(ws.ws_col));
            ts.rows = std::max(16, static_cast<int>(ws.ws_row));
        }
#endif
        return ts;
    }

    KeyEvent read_key() const {
#ifdef _WIN32
        INPUT_RECORD rec{};
        DWORD read = 0;
        while (ReadConsoleInputW(h_in_, &rec, 1, &read)) {
            if (rec.EventType == WINDOW_BUFFER_SIZE_EVENT) return KeyEvent{KeyType::Resize, 0};
            if (rec.EventType == MOUSE_EVENT) {
                const auto& me = rec.Event.MouseEvent;
                if (me.dwEventFlags == MOUSE_WHEELED) {
                    const SHORT delta = static_cast<SHORT>(HIWORD(me.dwButtonState));
                    return KeyEvent{delta > 0 ? KeyType::WheelUp : KeyType::WheelDown, 0};
                }
                if (me.dwEventFlags == 0 && (me.dwButtonState & FROM_LEFT_1ST_BUTTON_PRESSED)) {
                    return KeyEvent{KeyType::MouseClick, 0,
                                    static_cast<int>(me.dwMousePosition.X) + 1,
                                    static_cast<int>(me.dwMousePosition.Y) + 1};
                }
                continue;
            }
            if (rec.EventType != KEY_EVENT || !rec.Event.KeyEvent.bKeyDown) continue;
            const auto& ke = rec.Event.KeyEvent;
            const bool ctrl = (ke.dwControlKeyState & (LEFT_CTRL_PRESSED | RIGHT_CTRL_PRESSED)) != 0;
            const bool alt  = (ke.dwControlKeyState & (LEFT_ALT_PRESSED | RIGHT_ALT_PRESSED)) != 0;

            if (ctrl && ke.wVirtualKeyCode == VK_TAB) return KeyEvent{KeyType::CtrlTab, 0};
            if (alt && ke.wVirtualKeyCode == VK_LEFT) return KeyEvent{KeyType::AltLeft, 0};
            if (alt && ke.wVirtualKeyCode == VK_RIGHT) return KeyEvent{KeyType::AltRight, 0};
            if (ctrl) {
                switch (ke.wVirtualKeyCode) {
                    case 'C': return KeyEvent{KeyType::CtrlC, 0};
                    case 'Q': return KeyEvent{KeyType::CtrlQ, 0};
                    case 'L': return KeyEvent{KeyType::CtrlL, 0};
                    case 'U': return KeyEvent{KeyType::CtrlU, 0};
                    case 'T': return KeyEvent{KeyType::CtrlT, 0};
                    case 'W': return KeyEvent{KeyType::CtrlW, 0};
                    case 'R': return KeyEvent{KeyType::CtrlR, 0};
                    case 'D': return KeyEvent{KeyType::CtrlD, 0};
                    case 'B': return KeyEvent{KeyType::CtrlB, 0};
                    case 'H': return KeyEvent{KeyType::CtrlH, 0};
                    case 'F': return KeyEvent{KeyType::CtrlF, 0};
                    case 'S': return KeyEvent{KeyType::CtrlS, 0};
                    case 'Y': return KeyEvent{KeyType::CtrlY, 0};
                    case 'O': return KeyEvent{KeyType::CtrlO, 0};
                    case 'P': return KeyEvent{KeyType::CtrlP, 0};
                    default: break;
                }
            }
            switch (ke.wVirtualKeyCode) {
                case VK_BACK:   return KeyEvent{KeyType::Backspace, 0};
                case VK_DELETE: return KeyEvent{KeyType::Delete, 0};
                case VK_RETURN: return KeyEvent{KeyType::Enter, 0};
                case VK_TAB:    return KeyEvent{KeyType::Tab, 0};
                case VK_ESCAPE: return KeyEvent{KeyType::Escape, 0};
                case VK_UP:     return KeyEvent{KeyType::Up, 0};
                case VK_DOWN:   return KeyEvent{KeyType::Down, 0};
                case VK_LEFT:   return KeyEvent{KeyType::Left, 0};
                case VK_RIGHT:  return KeyEvent{KeyType::Right, 0};
                case VK_HOME:   return KeyEvent{KeyType::Home, 0};
                case VK_END:    return KeyEvent{KeyType::End, 0};
                case VK_PRIOR:  return KeyEvent{KeyType::PageUp, 0};
                case VK_NEXT:   return KeyEvent{KeyType::PageDown, 0};
                default: break;
            }
            const wchar_t wc = ke.uChar.UnicodeChar;
            if (wc >= 32 && wc <= 126) return KeyEvent{KeyType::Char, static_cast<char>(wc)};
        }
        return KeyEvent{KeyType::CtrlQ, 0};
#else
        char c = 0;
        if (read(STDIN_FILENO, &c, 1) != 1) return KeyEvent{KeyType::CtrlQ, 0};
        if (c == 3) return KeyEvent{KeyType::CtrlC, 0};
        if (c == 17) return KeyEvent{KeyType::CtrlQ, 0};
        if (c == 12) return KeyEvent{KeyType::CtrlL, 0};
        if (c == 21) return KeyEvent{KeyType::CtrlU, 0};
        if (c == 20) return KeyEvent{KeyType::CtrlT, 0};
        if (c == 23) return KeyEvent{KeyType::CtrlW, 0};
        if (c == 18) return KeyEvent{KeyType::CtrlR, 0};
        if (c == 4) return KeyEvent{KeyType::CtrlD, 0};
        if (c == 2) return KeyEvent{KeyType::CtrlB, 0};
        if (c == 8) return KeyEvent{KeyType::CtrlH, 0};
        if (c == 6) return KeyEvent{KeyType::CtrlF, 0};
        if (c == '\r' || c == '\n') return KeyEvent{KeyType::Enter, 0};
        if (c == '\t') return KeyEvent{KeyType::Tab, 0};
        if (c == 127) return KeyEvent{KeyType::Backspace, 0};
        if (c == 27) {
            char seq[2]{};
            if (read(STDIN_FILENO, &seq[0], 1) == 1 && seq[0] == '[') {
                if (read(STDIN_FILENO, &seq[1], 1) == 1) {
                    if (seq[1] == 'A') return KeyEvent{KeyType::Up, 0};
                    if (seq[1] == 'B') return KeyEvent{KeyType::Down, 0};
                    if (seq[1] == 'C') return KeyEvent{KeyType::Right, 0};
                    if (seq[1] == 'D') return KeyEvent{KeyType::Left, 0};
                }
            }
            return KeyEvent{KeyType::Escape, 0};
        }
        if (c >= 32 && c <= 126) return KeyEvent{KeyType::Char, c};
        return KeyEvent{KeyType::None, 0};
#endif
    }

private:
#ifdef _WIN32
    HANDLE h_in_ = nullptr;
    HANDLE h_out_ = nullptr;
    DWORD orig_in_mode_ = 0;
    DWORD orig_out_mode_ = 0;
#else
    termios orig_termios_{};
#endif
};

// Igris Browser — Solo Leveling obsidian & blood-red palette (24-bit RGB ANSI)
namespace th {
constexpr const char* Reset       = "\x1b[0m";
constexpr const char* Bold        = "\x1b[1m";
constexpr const char* Underline   = "\x1b[4m";
constexpr const char* TabStripBg  = "\x1b[48;2;11;12;16m\x1b[38;2;125;132;150m";
constexpr const char* ActiveTabBg = "\x1b[48;2;24;26;34m\x1b[38;2;242;244;250m";
constexpr const char* ChromeBarBg = "\x1b[48;2;24;26;34m\x1b[38;2;215;220;232m";
constexpr const char* OmniboxBg   = "\x1b[48;2;15;16;22m\x1b[38;2;242;244;250m";
constexpr const char* OmniboxDim  = "\x1b[48;2;15;16;22m\x1b[38;2;105;112;130m";
constexpr const char* OmniboxIcon = "\x1b[48;2;15;16;22m\x1b[38;2;225;58;72m";
constexpr const char* NavActive   = "\x1b[48;2;24;26;34m\x1b[38;2;210;216;230m";
constexpr const char* NavDisabled = "\x1b[48;2;24;26;34m\x1b[38;2;72;77;92m";
constexpr const char* PageBg      = "\x1b[48;2;13;14;19m\x1b[38;2;220;224;236m";
constexpr const char* CardSelBg   = "\x1b[48;2;24;26;35m\x1b[38;2;232;236;246m";
constexpr const char* FooterBg    = "\x1b[48;2;11;12;16m\x1b[38;2;135;142;160m";
constexpr const char* CrimsonFg   = "\x1b[38;2;225;58;72m";
constexpr const char* CrimsonBar  = "\x1b[48;2;24;26;35m\x1b[38;2;225;58;72m";
constexpr const char* CrimsonTab  = "\x1b[48;2;24;26;34m\x1b[38;2;225;58;72m";
constexpr const char* Muted       = "\x1b[48;2;13;14;19m\x1b[38;2;118;126;145m";
constexpr const char* Border      = "\x1b[48;2;13;14;19m\x1b[38;2;42;46;60m";
constexpr const char* BoxFocus    = "\x1b[48;2;13;14;19m\x1b[38;2;195;52;68m";
constexpr const char* LinkBlue    = "\x1b[48;2;13;14;19m\x1b[38;2;138;180;248m";
constexpr const char* LinkSelBg   = "\x1b[48;2;24;26;35m\x1b[1;4;38;2;186;214;255m";
constexpr const char* UrlGreen    = "\x1b[48;2;13;14;19m\x1b[38;2;110;190;155m";
constexpr const char* UrlSel      = "\x1b[48;2;24;26;35m\x1b[38;2;130;210;175m";
constexpr const char* MatchHi     = "\x1b[1;38;2;245;185;85m";
constexpr const char* ChipBg      = "\x1b[48;2;26;29;38m\x1b[38;2;175;182;198m";
constexpr const char* ChipActive  = "\x1b[48;2;185;42;56m\x1b[1;38;2;255;255;255m";
constexpr const char* ChipLocal   = "\x1b[48;2;64;58;108m\x1b[1;38;2;238;240;255m";
constexpr const char* ChipCache   = "\x1b[48;2;32;90;70m\x1b[1;38;2;220;255;238m";
constexpr const char* HeadingFg   = "\x1b[48;2;13;14;19m\x1b[1;38;2;248;249;252m";
constexpr const char* SubHeadFg   = "\x1b[48;2;13;14;19m\x1b[1;38;2;186;204;240m";
constexpr const char* QuoteFg     = "\x1b[48;2;18;20;27m\x1b[3;38;2;168;178;200m";
constexpr const char* CodeBg      = "\x1b[48;2;22;24;32m\x1b[38;2;226;192;125m";
constexpr const char* ImageFg     = "\x1b[48;2;13;14;19m\x1b[38;2;145;190;165m";
constexpr const char* TableFg     = "\x1b[48;2;17;19;26m\x1b[38;2;215;222;238m";
constexpr const char* KeyCap      = "\x1b[48;2;26;29;38m\x1b[1;38;2;220;225;238m";
constexpr const char* RedDot      = "\x1b[38;2;225;58;72m";
constexpr const char* YellowDot   = "\x1b[38;2;235;180;75m";
constexpr const char* GreenDot    = "\x1b[38;2;92;192;138m";
constexpr const char* SilverBold  = "\x1b[1;38;2;235;238;246m";
} // namespace th

std::string to_lower_str(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

std::string clip_plain(std::string s, int max_w) {
    if (max_w <= 0) return "";
    for (char& c : s) {
        if (c == '\t' || c == '\r' || c == '\n') c = ' ';
    }
    if (static_cast<int>(s.size()) <= max_w) return s;
    if (max_w <= 3) return s.substr(0, static_cast<std::size_t>(max_w));
    return s.substr(0, static_cast<std::size_t>(max_w - 3)) + "...";
}

std::string pad_str(const std::string& s, int w) {
    if (static_cast<int>(s.size()) >= w) return s.substr(0, static_cast<std::size_t>(std::max(0, w)));
    return s + std::string(static_cast<std::size_t>(w - static_cast<int>(s.size())), ' ');
}

std::string repeat_utf8(const char* glyph, int count) {
    if (count <= 0) return "";
    std::string out;
    out.reserve(static_cast<std::size_t>(count * 3));
    for (int i = 0; i < count; ++i) out += glyph;
    return out;
}

std::string format_latency(double ms) {
    std::ostringstream oss;
    if (ms < 1.0) oss << std::fixed << std::setprecision(1) << (ms * 1000.0) << " us";
    else oss << std::fixed << std::setprecision(1) << ms << " ms";
    return oss.str();
}

std::string breadcrumb(const std::string& path) {
    std::string out = "igris://doc/";
    for (char c : path) out.push_back(c == '\\' ? '/' : c);
    return out;
}

std::string highlight_terms(const std::string& raw,
                            int max_w,
                            const std::vector<std::string>& terms,
                            const char* restore_style) {
    const std::string clipped = clip_plain(raw, max_w);
    if (terms.empty()) return clipped;

    std::string out;
    out.reserve(clipped.size() + 32);
    std::size_t i = 0;
    while (i < clipped.size()) {
        if (!std::isalnum(static_cast<unsigned char>(clipped[i])) && clipped[i] != '_') {
            out.push_back(clipped[i++]);
            continue;
        }
        const std::size_t start = i;
        while (i < clipped.size() && (std::isalnum(static_cast<unsigned char>(clipped[i])) || clipped[i] == '_')) ++i;
        const std::string word = clipped.substr(start, i - start);
        const std::string lower = to_lower_str(word);
        bool hit = false;
        for (const auto& t : terms) {
            if (!t.empty() && lower.find(t) != std::string::npos) { hit = true; break; }
        }
        if (hit) { out += th::MatchHi; out += word; out += th::Reset; out += restore_style; }
        else out += word;
    }
    return out;
}

std::vector<std::string> load_doc_lines(const std::string& path, std::size_t max_lines = 500) {
    std::vector<std::string> lines;
    std::ifstream in(path);
    if (!in) return lines;
    std::string line;
    while (std::getline(in, line) && lines.size() < max_lines) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        lines.push_back(std::move(line));
    }
    return lines;
}

std::pair<std::string, std::string> wrap_two_lines(const std::string& text, int width) {
    if (static_cast<int>(text.size()) <= width) return {text, ""};
    int cut = width;
    while (cut > width / 2 && text[static_cast<std::size_t>(cut)] != ' ') --cut;
    std::string s1 = text.substr(0, static_cast<std::size_t>(cut));
    std::size_t p2 = static_cast<std::size_t>(cut);
    while (p2 < text.size() && text[p2] == ' ') ++p2;
    return {s1, clip_plain(text.substr(p2), width)};
}

std::pair<std::string, std::string> build_snippet_lines(const std::vector<std::string>& lines,
                                                        const std::vector<std::string>& terms,
                                                        int width) {
    if (lines.empty()) return {"", ""};
    int best_idx = 0, best_hits = 0;
    for (std::size_t i = 0; i < lines.size(); ++i) {
        if (lines[i].empty() || lines[i].front() == '#') continue;
        const std::string lower = to_lower_str(lines[i]);
        int hits = 0;
        for (const auto& t : terms) {
            if (lower.find(t) != std::string::npos) ++hits;
        }
        if (hits > best_hits) { best_hits = hits; best_idx = static_cast<int>(i); }
    }
    std::string combined;
    for (int i = best_idx; i < static_cast<int>(lines.size()) && static_cast<int>(combined.size()) < width * 2 + 20; ++i) {
        const std::size_t first = lines[static_cast<std::size_t>(i)].find_first_not_of(" \t");
        if (first == std::string::npos) continue;
        if (!combined.empty()) combined += ' ';
        combined += lines[static_cast<std::size_t>(i)].substr(first);
    }
    return wrap_two_lines(combined, width);
}

struct Bookmark {
    std::string title;
    std::string url;
};

std::vector<Bookmark> load_bookmarks() {
    std::vector<Bookmark> list;
    std::ifstream in(kBookmarksFile);
    if (!in) return list;
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const auto tab = line.find('\t');
        if (tab != std::string::npos && tab + 1 < line.size()) {
            list.push_back(Bookmark{line.substr(0, tab), line.substr(tab + 1)});
        }
    }
    return list;
}

std::string sanitize_filename(const std::string& input) {
    std::string out;
    out.reserve(input.size());
    for (char c : input) {
        if (std::isalnum(static_cast<unsigned char>(c)) || c == '-' || c == '_') out.push_back(c);
        else if (c == ' ' || c == '/' || c == '\\' || c == '.') out.push_back('_');
    }
    if (out.empty()) out = "page";
    if (out.size() > 60) out.resize(60);
    return out;
}

bool copy_to_clipboard(const std::string& text) {
#ifdef _WIN32
    if (!OpenClipboard(nullptr)) return false;
    EmptyClipboard();
    const std::size_t bytes = text.size() + 1;
    HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (!mem) { CloseClipboard(); return false; }
    void* ptr = GlobalLock(mem);
    if (ptr) {
        std::memcpy(ptr, text.c_str(), bytes);
        GlobalUnlock(mem);
        SetClipboardData(CF_TEXT, mem);
    }
    CloseClipboard();
    return ptr != nullptr;
#else
    (void)text;
    return false;
#endif
}

std::string save_page_to_downloads(const std::string& title, const std::string& url, const ParsedPage& page) {
    std::filesystem::create_directories("downloads");
    const std::string file = "downloads/" + sanitize_filename(title.empty() ? url : title) + ".txt";
    std::ofstream out(file, std::ios::trunc);
    if (!out) return "";
    out << title << "\n" << url << "\n\n";
    for (const auto& rl : page.lines) out << rl.text << "\n";
    return file;
}

void save_bookmarks(const std::vector<Bookmark>& list) {
    std::ofstream out(kBookmarksFile, std::ios::trunc);
    if (!out) return;
    for (const auto& bm : list) {
        out << bm.title << '\t' << bm.url << '\n';
    }
}

struct CachedPage {
    ParsedPage page;
    int status = 0;
    std::size_t bytes = 0;
    double fetch_ms = 0.0;
    std::string error;
    int wrap_width = 88;
};

struct GlobalHistoryItem {
    std::string title;
    std::string target;
    bool is_url = true;
};

enum class SearchEngine { DuckDuckGo, Local };
enum class PageKind { Home, Search, Document, Web, Bookmarks, History, Help };

struct HistoryEntry {
    PageKind kind = PageKind::Home;
    SearchEngine engine = SearchEngine::DuckDuckGo;
    std::string query;
    std::string doc_path;
    std::string doc_title;
    std::string url;
    std::vector<std::string> highlight_terms;
    QueryMode mode = QueryMode::And;
};

struct BrowserTab {
    std::vector<HistoryEntry> history;
    int history_idx = 0;

    std::string omnibox;
    std::size_t cursor = 0;
    bool omnibox_focused = true;

    SearchEngine engine = SearchEngine::DuckDuckGo;
    QueryMode mode = QueryMode::And;
    std::vector<SearchResult> results;
    std::vector<WebSearchResult> web_results;
    std::string web_search_error;
    std::vector<std::string> query_terms;
    double last_ms = 0.0;
    bool last_from_cache = false;
    int selected = 0;
    int scroll = 0;

    std::string loaded_doc_path;
    std::vector<std::string> doc_lines;
    int doc_scroll = 0;

    ParsedPage web_page;
    int web_status = 0;
    std::size_t web_bytes = 0;
    std::string web_error;
    int selected_link = -1;

    bool find_active = false;
    std::string find_query;

    HistoryEntry& current() { return history[static_cast<std::size_t>(history_idx)]; }
    const HistoryEntry& current() const { return history[static_cast<std::size_t>(history_idx)]; }
    bool can_back() const { return history_idx > 0; }
    bool can_forward() const { return history_idx + 1 < static_cast<int>(history.size()); }

    std::string tab_title() const {
        const auto& c = current();
        if (c.kind == PageKind::Home) return "New Tab";
        if (c.kind == PageKind::Search) return c.query.empty() ? "Search" : c.query;
        if (c.kind == PageKind::Web) return web_page.title.empty() ? c.url : web_page.title;
        if (c.kind == PageKind::Bookmarks) return "Bookmarks";
        if (c.kind == PageKind::History) return "History";
        if (c.kind == PageKind::Help) return "Help";
        return c.doc_title.empty() ? c.doc_path : c.doc_title;
    }

    int result_count() const {
        return engine == SearchEngine::DuckDuckGo
                   ? static_cast<int>(web_results.size())
                   : static_cast<int>(results.size());
    }

    void push_history(HistoryEntry entry) {
        if (history_idx + 1 < static_cast<int>(history.size())) {
            history.erase(history.begin() + history_idx + 1, history.end());
        }
        history.push_back(std::move(entry));
        history_idx = static_cast<int>(history.size()) - 1;
        find_active = false;
    }
};

struct BrowserState {
    std::vector<BrowserTab> tabs;
    int active_tab = 0;
    std::unordered_map<std::string, std::vector<std::string>> doc_cache;
    std::unordered_map<std::string, CachedPage> page_cache;
    std::unordered_map<std::string, WebSearchResponse> search_cache;
    std::vector<Bookmark> bookmarks;
    std::vector<GlobalHistoryItem> global_history;
    std::string toast;

    BrowserTab& tab() { return tabs[static_cast<std::size_t>(active_tab)]; }
    const BrowserTab& tab() const { return tabs[static_cast<std::size_t>(active_tab)]; }

    const std::vector<std::string>& get_doc_lines(const std::string& path, bool force_reload = false) {
        auto it = doc_cache.find(path);
        if (it == doc_cache.end() || force_reload) {
            it = doc_cache.insert_or_assign(path, load_doc_lines(path)).first;
        }
        return it->second;
    }

    void record_history(const std::string& title, const std::string& target, bool is_url) {
        if (target.empty()) return;
        if (!global_history.empty() && global_history.front().target == target) return;
        global_history.insert(global_history.begin(), GlobalHistoryItem{title, target, is_url});
        if (global_history.size() > 100) global_history.resize(100);
    }

    bool is_bookmarked(const std::string& url) const {
        for (const auto& b : bookmarks) {
            if (b.url == url) return true;
        }
        return false;
    }

    void toggle_bookmark(const std::string& title, const std::string& url) {
        for (auto it = bookmarks.begin(); it != bookmarks.end(); ++it) {
            if (it->url == url) {
                bookmarks.erase(it);
                save_bookmarks(bookmarks);
                toast = "Removed bookmark: " + url;
                return;
            }
        }
        bookmarks.push_back(Bookmark{title.empty() ? url : title, url});
        save_bookmarks(bookmarks);
        toast = "Bookmarked: " + url;
    }

    void new_tab(QueryMode mode) {
        BrowserTab t;
        t.engine = SearchEngine::DuckDuckGo;
        t.mode = mode;
        t.history.push_back(HistoryEntry{PageKind::Home, SearchEngine::DuckDuckGo, "", "", "", "", {}, mode});
        t.omnibox_focused = true;
        tabs.push_back(std::move(t));
        active_tab = static_cast<int>(tabs.size()) - 1;
    }

    void open_internal(PageKind kind, const std::string& label) {
        BrowserTab& t = tab();
        HistoryEntry he;
        he.kind = kind;
        he.engine = t.engine;
        he.url = label;
        he.mode = t.mode;
        t.push_history(std::move(he));
        t.omnibox = label;
        t.cursor = label.size();
        t.omnibox_focused = false;
        t.selected = 0;
        t.scroll = 0;
        t.doc_scroll = 0;
    }

    void execute_search(const InvertedIndex& index, std::size_t max_results, bool push, bool force_fresh = false) {
        BrowserTab& t = tab();
        const std::string q = t.omnibox;
        if (q.find_first_not_of(" \t") == std::string::npos) {
            t.results.clear();
            t.web_results.clear();
            t.web_search_error.clear();
            t.query_terms.clear();
            t.last_ms = 0.0;
            t.last_from_cache = false;
            t.selected = 0;
            t.scroll = 0;
            if (push && t.current().kind != PageKind::Home) {
                HistoryEntry he;
                he.kind = PageKind::Home;
                he.engine = t.engine;
                he.mode = t.mode;
                t.push_history(std::move(he));
            }
            return;
        }

        t.query_terms.clear();
        for (const auto& tok : tokenize(q, true)) t.query_terms.push_back(tok.text);

        if (t.engine == SearchEngine::DuckDuckGo) {
            t.results.clear();
            auto cit = search_cache.find(q);
            if (!force_fresh && cit != search_cache.end()) {
                t.web_results = cit->second.results;
                t.web_search_error = cit->second.error;
                t.last_ms = 0.02;
                t.last_from_cache = true;
            } else {
                const WebSearchResponse resp = search_duckduckgo(q);
                t.web_results = resp.results;
                t.web_search_error = resp.error;
                t.last_ms = resp.elapsed_ms;
                t.last_from_cache = false;
                if (resp.error.empty() && !resp.results.empty()) {
                    search_cache[q] = resp;
                }
            }
            record_history("Search: " + q, q, false);
        } else {
            t.web_results.clear();
            t.web_search_error.clear();
            const auto t0 = std::chrono::steady_clock::now();
            SearchOptions sopts;
            sopts.limit = max_results;
            sopts.mode = t.mode;
            t.results = index.search(q, sopts);
            t.last_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
            t.last_from_cache = false;
        }

        t.selected = 0;
        t.scroll = 0;
        if (push) {
            if (t.current().kind == PageKind::Search) {
                t.current().query = q;
                t.current().engine = t.engine;
                t.current().mode = t.mode;
            } else {
                HistoryEntry he;
                he.kind = PageKind::Search;
                he.engine = t.engine;
                he.query = q;
                he.mode = t.mode;
                t.push_history(std::move(he));
            }
        }
    }

    void open_document(const SearchResult& res) {
        BrowserTab& t = tab();
        HistoryEntry he;
        he.kind = PageKind::Document;
        he.engine = t.engine;
        he.query = t.omnibox;
        he.doc_path = res.path;
        he.doc_title = res.title;
        he.highlight_terms = res.matched_terms;
        he.mode = t.mode;
        t.push_history(std::move(he));

        t.loaded_doc_path = res.path;
        t.doc_lines = get_doc_lines(res.path);
        t.doc_scroll = 0;
        t.omnibox = breadcrumb(res.path);
        t.cursor = t.omnibox.size();
        t.omnibox_focused = false;
        t.last_from_cache = true;
        t.last_ms = 0.01;
    }

    void open_url(const std::string& raw_url, int wrap_width, bool push = true, bool force_fresh = false) {
        BrowserTab& t = tab();
        const std::string full_url = normalize_url(raw_url);
        if (full_url == "igris://home") { t.omnibox.clear(); t.cursor = 0; t.omnibox_focused = true; t.push_history(HistoryEntry{PageKind::Home, t.engine, "", "", "", "", {}, t.mode}); return; }
        if (full_url == "igris://bookmarks") { open_internal(PageKind::Bookmarks, "igris://bookmarks"); return; }
        if (full_url == "igris://history") { open_internal(PageKind::History, "igris://history"); return; }
        if (full_url == "igris://help") { open_internal(PageKind::Help, "igris://help"); return; }

        t.selected_link = -1;
        t.doc_scroll = 0;

        auto cit = page_cache.find(full_url);
        if (!force_fresh && cit != page_cache.end()) {
            t.web_page = cit->second.page;
            t.web_status = cit->second.status;
            t.web_bytes = cit->second.bytes;
            t.web_error = cit->second.error;
            t.last_ms = 0.02;
            t.last_from_cache = true;
        } else {
            const HttpResponse resp = http_get(full_url);
            t.last_ms = resp.elapsed_ms;
            t.last_from_cache = false;
            t.web_status = resp.status_code;
            t.web_bytes = resp.body.size();
            t.web_error = resp.error;

            if (resp.error.empty()) {
                if (is_image_content_type(resp.content_type) || looks_like_image_url(resp.final_url)) {
                    int img_w = 0, img_h = 0;
                    const int max_r = 22;
                    auto ansi_rows = decode_image_to_ansi(resp.body, wrap_width, max_r, img_w, img_h);
                    t.web_page = ParsedPage{};
                    if (!ansi_rows.empty()) {
                        t.web_page.title = "Image (" + std::to_string(img_w) + "x" + std::to_string(img_h) + ")";
                        for (auto& row : ansi_rows) {
                            t.web_page.lines.push_back(RenderedLine{RenderedLineKind::RawAnsi, std::move(row)});
                        }
                    } else {
                        t.web_page.title = "Image preview unavailable";
                        t.web_page.lines.push_back(RenderedLine{RenderedLineKind::Normal, "Could not decode image in terminal. Press Ctrl+O to open externally."});
                    }
                } else if (resp.content_type.find("text/plain") != std::string::npos ||
                           resp.content_type.find("application/json") != std::string::npos) {
                    t.web_page = ParsedPage{};
                    t.web_page.title = resp.final_url;
                    std::istringstream iss(resp.body);
                    std::string line;
                    while (std::getline(iss, line) && t.web_page.lines.size() < 600) {
                        if (!line.empty() && line.back() == '\r') line.pop_back();
                        t.web_page.lines.push_back(RenderedLine{RenderedLineKind::Normal, clip_plain(line, wrap_width)});
                    }
                } else {
                    const bool is_yt = (resp.final_url.find("youtube.com") != std::string::npos ||
                                        resp.final_url.find("youtu.be") != std::string::npos);
                    // Run the real browser engine pipeline:
                    // HTML -> DOM -> CSS -> Layout -> DisplayList -> Terminal lines
                    auto dom = igris::engine::parse_dom(resp.body);
                    const std::string css_text = igris::engine::collect_stylesheets(*dom);
                    const auto sheet = igris::engine::parse_css(css_text);
                    const auto layout = igris::engine::compute_layout(*dom, sheet, wrap_width);
                    const auto dl = igris::engine::build_display_list(layout);

                    if (!is_yt && dl.items.size() >= 6) {
                        t.web_page = ParsedPage{};
                        auto titles = dom->query_tag("title");
                        if (!titles.empty()) {
                            t.web_page.title = clip_plain(titles[0]->inner_text(), 120);
                        }
                        if (t.web_page.title.empty()) t.web_page.title = resp.final_url;

                        t.web_page.links.reserve(dl.links.size());
                        for (std::size_t li = 0; li < dl.links.size(); ++li) {
                            const std::string resolved = resolve_url(resp.final_url, dl.links[li]);
                            if (!resolved.empty()) {
                                t.web_page.links.push_back(HtmlLink{static_cast<int>(li + 1), resolved, resolved});
                            }
                        }

                        t.web_page.lines.reserve(dl.items.size());
                        for (const auto& item : dl.items) {
                            if (item.kind == igris::engine::DisplayItemKind::Rule) {
                                t.web_page.lines.push_back(RenderedLine{RenderedLineKind::Rule, ""});
                                continue;
                            }
                            if (item.text.empty()) {
                                t.web_page.lines.push_back(RenderedLine{RenderedLineKind::Normal, ""});
                                continue;
                            }
                            // Format using real cascaded CSS properties (bold/italic/underline/RGB)
                            const std::string indent(static_cast<std::size_t>(std::min(12, std::max(0, item.x))), ' ');
                            std::string styled;
                            styled.reserve(item.text.size() + 48);
                            styled += indent;
                            if (item.bold) styled += "\x1b[1m";
                            if (item.italic) styled += "\x1b[3m";
                            if (item.underline) styled += "\x1b[4m";
                            if (item.fg.set) {
                                styled += "\x1b[38;2;" + std::to_string(item.fg.r) + ";" +
                                          std::to_string(item.fg.g) + ";" + std::to_string(item.fg.b) + "m";
                            }
                            styled += clip_plain(item.text, std::max(10, wrap_width - item.x));
                            styled += "\x1b[0m";
                            t.web_page.lines.push_back(RenderedLine{RenderedLineKind::RawAnsi, std::move(styled)});
                        }
                    } else {
                        t.web_page = parse_html(resp.body, resp.final_url, wrap_width);
                    }
                }
                const std::string final_key = resp.final_url.empty() ? full_url : resp.final_url;
                page_cache[full_url] = CachedPage{t.web_page, t.web_status, t.web_bytes, resp.elapsed_ms, "", wrap_width};
                if (final_key != full_url) page_cache[final_key] = page_cache[full_url];
            } else {
                t.web_page = ParsedPage{};
                t.web_page.title = "Failed to load";
            }
        }

        const std::string dest_url = full_url;
        if (push) {
            HistoryEntry he;
            he.kind = PageKind::Web;
            he.engine = t.engine;
            he.url = dest_url;
            he.doc_title = t.web_page.title;
            he.mode = t.mode;
            t.push_history(std::move(he));
        } else {
            t.current().url = dest_url;
            t.current().doc_title = t.web_page.title;
        }
        t.omnibox = dest_url;
        t.cursor = t.omnibox.size();
        t.omnibox_focused = false;
        record_history(t.web_page.title.empty() ? dest_url : t.web_page.title, dest_url, true);
    }

    void restore_from_history(const InvertedIndex& index, std::size_t max_results, int wrap_width) {
        BrowserTab& t = tab();
        const auto c = t.current();
        t.mode = c.mode;
        t.engine = c.engine;
        t.find_active = false;
        if (c.kind == PageKind::Home) {
            t.omnibox.clear();
            t.cursor = 0;
            t.omnibox_focused = true;
            t.results.clear();
            t.web_results.clear();
            t.web_search_error.clear();
            t.last_ms = 0.0;
        } else if (c.kind == PageKind::Search) {
            t.omnibox = c.query;
            t.cursor = t.omnibox.size();
            t.omnibox_focused = false;
            execute_search(index, max_results, false, false);
        } else if (c.kind == PageKind::Web) {
            open_url(c.url, wrap_width, false, false);
        } else if (c.kind == PageKind::Bookmarks || c.kind == PageKind::History || c.kind == PageKind::Help) {
            t.omnibox = c.url;
            t.cursor = t.omnibox.size();
            t.omnibox_focused = false;
            t.selected = 0;
            t.scroll = 0;
        } else {
            t.omnibox = breadcrumb(c.doc_path);
            t.cursor = t.omnibox.size();
            t.omnibox_focused = false;
            t.doc_lines = get_doc_lines(c.doc_path);
            t.doc_scroll = 0;
        }
    }
};

void jump_to_find(BrowserTab& tab) {
    if (tab.find_query.empty()) return;
    const std::string needle = to_lower_str(tab.find_query);
    if (tab.current().kind == PageKind::Web) {
        const int n = static_cast<int>(tab.web_page.lines.size());
        for (int off = 1; off <= n; ++off) {
            const int idx = (tab.doc_scroll + off) % n;
            if (to_lower_str(tab.web_page.lines[static_cast<std::size_t>(idx)].text).find(needle) != std::string::npos) {
                tab.doc_scroll = std::max(0, idx - 2);
                return;
            }
        }
    } else if (tab.current().kind == PageKind::Document) {
        const int n = static_cast<int>(tab.doc_lines.size());
        for (int off = 1; off <= n; ++off) {
            const int idx = (tab.doc_scroll + off) % n;
            if (to_lower_str(tab.doc_lines[static_cast<std::size_t>(idx)]).find(needle) != std::string::npos) {
                tab.doc_scroll = std::max(0, idx - 2);
                return;
            }
        }
    }
}

// Zero-allocation CSI cursor-position appender: \x1b[<row>;<col>H
inline void append_int(std::string& out, int v) {
    char tmp[16];
    int len = 0;
    if (v <= 0) {
        out.push_back('0');
        return;
    }
    while (v > 0) {
        tmp[len++] = static_cast<char>('0' + (v % 10));
        v /= 10;
    }
    while (len > 0) out.push_back(tmp[--len]);
}

inline void append_goto(std::string& out, int row, int col = 1) {
    out.append("\x1b[", 2);
    append_int(out, row);
    out.push_back(';');
    append_int(out, col);
    out.push_back('H');
}

void render_tui(const TerminalGuard& term,
                const InvertedIndex& index,
                BrowserState& state,
                std::string& buf,
                std::string& prev_buf) {
    const TermSize ts = term.size();
    const int cols = ts.cols;
    const int rows = ts.rows;
    const IndexStats st = index.stats();
    BrowserTab& tab = state.tab();

    buf.clear();
    const std::size_t target_cap = static_cast<std::size_t>(cols * rows * 3);
    if (buf.capacity() < target_cap) buf.reserve(target_cap);

    // DEC Synchronized Output: atomic frame commit (zero tearing / zero flicker)
    buf.append("\x1b[?2026h\x1b[H", 11);
    auto goto_row = [&](int r) { append_goto(buf, r, 1); };

    // Row 1: Tab strip (strictly 1-col glyphs)
    {
        goto_row(1);
        buf += th::TabStripBg;
        buf += "  ";
        buf += th::RedDot;    buf += "\u25cf"; buf += th::TabStripBg; buf += " ";
        buf += th::YellowDot; buf += "\u25cf"; buf += th::TabStripBg; buf += " ";
        buf += th::GreenDot;  buf += "\u25cf"; buf += th::TabStripBg; buf += "   ";
        int used_cols = 10;
        const int tab_w = std::min(24, std::max(13, (cols - 20) / std::max(1, static_cast<int>(state.tabs.size()))));
        for (int i = 0; i < static_cast<int>(state.tabs.size()); ++i) {
            const bool active = (i == state.active_tab);
            const std::string title = clip_plain(state.tabs[static_cast<std::size_t>(i)].tab_title(), tab_w - 6);
            const int inner_w = tab_w - 5;
            if (used_cols + tab_w >= cols - 5) break;
            if (active) {
                buf += th::CrimsonTab; buf += "\u258e";
                buf += th::ActiveTabBg; buf += th::Bold;
                buf += " " + pad_str(title, inner_w) + " x ";
                buf += th::Reset; buf += th::TabStripBg;
            } else {
                buf += th::TabStripBg;
                buf += "  " + pad_str(title, inner_w) + "   ";
            }
            buf += " ";
            used_cols += tab_w + 1;
        }
        buf += " + ";
        used_cols += 3;
        if (used_cols < cols) buf += std::string(static_cast<std::size_t>(cols - used_cols), ' ');
        buf += th::Reset;
    }

    // Row 2: Omnibox & navigation bar
    int omnibox_cursor_col = 1;
    {
        goto_row(2);
        buf += th::ChromeBarBg;
        buf += "  ";
        buf += tab.can_back() ? th::NavActive : th::NavDisabled; buf += "<  ";
        buf += tab.can_forward() ? th::NavActive : th::NavDisabled; buf += ">  ";
        buf += th::NavActive; buf += "R  ";

        const bool is_ddg = (tab.engine == SearchEngine::DuckDuckGo);
        const std::string badge = is_ddg ? "  DDG  " : " LOCAL ";
        const int prefix_cols = 11;
        const int suffix_cols = 2 + static_cast<int>(badge.size()) + 1;
        const int box_w = std::max(20, cols - prefix_cols - suffix_cols);
        const char* icon = tab.current().kind == PageKind::Web
                               ? (state.is_bookmarked(tab.current().url) ? " * " : " @ ")
                               : (tab.current().kind == PageKind::Document ? " # " : " > ");
        const int icon_cols = 3;

        buf += th::OmniboxBg;
        buf += th::OmniboxIcon; buf += icon;
        const int text_w = std::max(8, box_w - icon_cols - 1);
        if (tab.omnibox.empty()) {
            buf += th::OmniboxDim;
            buf += pad_str(clip_plain(is_ddg ? "Search DuckDuckGo or enter URL (igris://help)..."
                                             : "Search local BM25 index or enter URL...", text_w), text_w);
        } else {
            buf += th::OmniboxBg;
            buf += pad_str(clip_plain(tab.omnibox, text_w), text_w);
        }
        buf += " ";
        buf += th::ChromeBarBg; buf += "  ";
        buf += is_ddg ? th::ChipActive : th::ChipLocal;
        buf += badge;
        buf += th::ChromeBarBg; buf += " ";
        buf += th::Reset;

        const int off = static_cast<int>(std::min<std::size_t>(tab.cursor, static_cast<std::size_t>(text_w - 1)));
        omnibox_cursor_col = 1 + prefix_cols + icon_cols + off;
    }

    goto_row(3);
    buf += th::Border; buf += repeat_utf8("\u2500", cols); buf += th::Reset;

    const int body_top = 4;
    const int body_rows = std::max(6, rows - 4);
    for (int r = 0; r < body_rows; ++r) {
        goto_row(body_top + r);
        buf += th::PageBg; buf += "\x1b[K";
    }

    const PageKind kind = tab.current().kind;
    const int margin = cols >= 92 ? 6 : 2;
    const int content_w = std::max(36, std::min(92, cols - margin * 2));

    // View 1: Home / New Tab
    if (kind == PageKind::Home) {
        const int center_row = body_top + std::max(1, (body_rows - 12) / 2);
        auto write_centered = [&](int row, const std::string& plain, const char* style) {
            if (row < body_top || row >= body_top + body_rows) return;
            const int x = std::max(1, (cols - static_cast<int>(plain.size())) / 2 + 1);
            buf += "\x1b[" + std::to_string(row) + ";" + std::to_string(x) + "H";
            buf += style; buf += plain; buf += th::PageBg;
        };

        const std::string logo = "I  G  R  I  S";
        const int lx = std::max(1, (cols - static_cast<int>(logo.size())) / 2 + 1);
        buf += "\x1b[" + std::to_string(center_row) + ";" + std::to_string(lx) + "H";
        buf += th::PageBg; buf += th::CrimsonFg; buf += th::Bold; buf += "I  G  ";
        buf += th::SilverBold; buf += "R  I  S"; buf += th::Reset; buf += th::PageBg;

        write_centered(center_row + 1, "I G R I S   B R O W S E R", th::Muted);
        write_centered(center_row + 2,
                       tab.engine == SearchEngine::DuckDuckGo
                           ? "DuckDuckGo Index  |  C++20  |  Built with Beru"
                           : "Local BM25 Index  |  C++20  |  Built with Beru",
                       th::Muted);

        const int sb_w = std::min(66, std::max(30, cols - 12));
        const int sb_x = std::max(1, (cols - sb_w) / 2 + 1);
        const char* bs = tab.omnibox_focused ? th::BoxFocus : th::Border;
        buf += "\x1b[" + std::to_string(center_row + 4) + ";" + std::to_string(sb_x) + "H";
        buf += bs; buf += "\u256d" + repeat_utf8("\u2500", sb_w - 2) + "\u256e";
        buf += "\x1b[" + std::to_string(center_row + 5) + ";" + std::to_string(sb_x) + "H";
        buf += bs; buf += "\u2502"; buf += th::OmniboxIcon; buf += " > ";
        const int inside_w = sb_w - 5;
        if (tab.omnibox.empty()) {
            buf += th::OmniboxDim; buf += pad_str(clip_plain("Search the web or type a URL...", inside_w), inside_w);
        } else {
            buf += th::OmniboxBg; buf += pad_str(clip_plain(tab.omnibox, inside_w), inside_w);
        }
        buf += bs; buf += "\u2502";
        buf += "\x1b[" + std::to_string(center_row + 6) + ";" + std::to_string(sb_x) + "H";
        buf += bs; buf += "\u2570" + repeat_utf8("\u2500", sb_w - 2) + "\u256f";
        if (tab.omnibox_focused) {
            omnibox_cursor_col = sb_x + 4 + static_cast<int>(std::min<std::size_t>(tab.cursor, static_cast<std::size_t>(inside_w - 1)));
        }

        write_centered(center_row + 8, "example.com   |   solo leveling   |   igris://bookmarks   |   igris://help", th::Muted);
        std::ostringstream ss;
        ss << st.doc_count << " local doc(s)  |  " << state.bookmarks.size() << " bookmark(s)  |  "
           << state.page_cache.size() << " cached page(s)";
        write_centered(center_row + 10, ss.str(), th::Muted);
    }
    // View 2: Search Results
    else if (kind == PageKind::Search) {
        goto_row(body_top);
        buf += std::string(static_cast<std::size_t>(margin), ' ');
        buf += tab.engine == SearchEngine::DuckDuckGo ? th::ChipActive : th::ChipBg;
        buf += " DuckDuckGo "; buf += th::PageBg; buf += "  ";
        buf += tab.engine == SearchEngine::Local ? th::ChipLocal : th::ChipBg;
        buf += " Local "; buf += th::PageBg; buf += "  ";
        if (tab.last_from_cache) { buf += th::ChipCache; buf += " CACHE "; buf += th::PageBg; buf += "  "; }
        buf += th::Muted;
        const int rcount = tab.result_count();
        buf += "About " + std::to_string(rcount) + " result(s) (" + format_latency(tab.last_ms) + ")";

        goto_row(body_top + 1);
        buf += th::Border; buf += std::string(static_cast<std::size_t>(margin), ' '); buf += repeat_utf8("\u2500", content_w);

        const int list_top = body_top + 3;
        const int card_h = 5;
        const int cards = std::max(1, (body_rows - 3) / card_h);
        if (tab.selected < tab.scroll) tab.scroll = tab.selected;
        else if (tab.selected >= tab.scroll + cards) tab.scroll = tab.selected - cards + 1;

        if (tab.engine == SearchEngine::DuckDuckGo && !tab.web_search_error.empty()) {
            goto_row(list_top); buf += std::string(static_cast<std::size_t>(margin), ' ');
            buf += th::RedDot; buf += clip_plain("Search error: " + tab.web_search_error, content_w);
        } else if (rcount == 0) {
            goto_row(list_top); buf += std::string(static_cast<std::size_t>(margin), ' ');
            buf += th::PageBg; buf += "No results for \"" + clip_plain(tab.omnibox, 48) + "\".";
            goto_row(list_top + 2); buf += std::string(static_cast<std::size_t>(margin), ' ');
            buf += th::Muted; buf += "Press Enter to search DuckDuckGo, or Tab to switch to LOCAL BM25.";
        } else {
            for (int slot = 0; slot < cards; ++slot) {
                const int idx = tab.scroll + slot;
                if (idx >= rcount) break;
                const int base_r = list_top + slot * card_h;
                if (base_r + 3 >= body_top + body_rows) break;
                const bool is_sel = (idx == tab.selected);
                const char* bg = is_sel ? th::CardSelBg : th::PageBg;
                const std::string pm(static_cast<std::size_t>(margin), ' ');
                const int sw = content_w - 2;

                std::string url_str, title_str, s1, s2;
                std::vector<std::string> terms = tab.query_terms;
                if (tab.engine == SearchEngine::DuckDuckGo) {
                    const auto& r = tab.web_results[static_cast<std::size_t>(idx)];
                    url_str = r.url;
                    title_str = r.title;
                    auto w = wrap_two_lines(r.snippet, sw);
                    s1 = w.first; s2 = w.second;
                } else {
                    const auto& r = tab.results[static_cast<std::size_t>(idx)];
                    std::ostringstream u; u << breadcrumb(r.path) << "  |  score " << std::fixed << std::setprecision(2) << r.score;
                    url_str = u.str();
                    title_str = r.title;
                    terms = r.matched_terms;
                    auto w = build_snippet_lines(state.get_doc_lines(r.path), r.matched_terms, sw);
                    s1 = w.first; s2 = w.second;
                }

                goto_row(base_r); buf += th::PageBg; buf += pm;
                if (is_sel) { buf += th::CrimsonBar; buf += "\u258e "; buf += th::UrlSel; } else { buf += th::PageBg; buf += "  "; buf += th::UrlGreen; }
                buf += pad_str(clip_plain(url_str, sw), sw);

                goto_row(base_r + 1); buf += th::PageBg; buf += pm;
                if (is_sel) { buf += th::CrimsonBar; buf += "\u258e "; buf += th::LinkSelBg; } else { buf += th::PageBg; buf += "  "; buf += th::LinkBlue; buf += th::Underline; }
                buf += pad_str(clip_plain(title_str, sw), sw); buf += th::Reset;

                goto_row(base_r + 2); buf += th::PageBg; buf += pm;
                if (is_sel) { buf += th::CrimsonBar; buf += "\u258e "; buf += bg; } else { buf += bg; buf += "  "; }
                buf += highlight_terms(s1, sw, terms, bg);
                if (static_cast<int>(s1.size()) < sw) buf += std::string(static_cast<std::size_t>(sw - static_cast<int>(s1.size())), ' ');

                goto_row(base_r + 3); buf += th::PageBg; buf += pm;
                if (is_sel) { buf += th::CrimsonBar; buf += "\u258e "; buf += bg; } else { buf += bg; buf += "  "; }
                buf += highlight_terms(s2, sw, terms, bg);
                if (static_cast<int>(s2.size()) < sw) buf += std::string(static_cast<std::size_t>(sw - static_cast<int>(s2.size())), ' ');
            }
        }
    }
    // View 3: Web Page or Local Document Reader
    else if (kind == PageKind::Web || kind == PageKind::Document) {
        const auto& c = tab.current();
        const bool is_web = (kind == PageKind::Web);
        const std::vector<std::string> hi = !tab.find_query.empty() ? std::vector<std::string>{to_lower_str(tab.find_query)} : c.highlight_terms;

        goto_row(body_top); buf += std::string(static_cast<std::size_t>(margin), ' ');
        buf += th::HeadingFg;
        buf += clip_plain(is_web ? (tab.web_page.title.empty() ? c.url : tab.web_page.title) : c.doc_title, content_w);

        goto_row(body_top + 1); buf += std::string(static_cast<std::size_t>(margin), ' ');
        if (tab.last_from_cache) { buf += th::ChipCache; buf += " CACHE "; buf += th::PageBg; buf += " "; }
        buf += th::UrlGreen;
        std::ostringstream wm;
        if (is_web) {
            wm << c.url;
            if (tab.web_status > 0) wm << "  |  HTTP " << tab.web_status << "  |  " << std::fixed << std::setprecision(1) << (static_cast<double>(tab.web_bytes) / 1024.0) << " KB  |  " << format_latency(tab.last_ms);
        } else {
            wm << breadcrumb(c.doc_path);
        }
        buf += clip_plain(wm.str(), content_w - 8);

        goto_row(body_top + 2); buf += std::string(static_cast<std::size_t>(margin), ' ');
        buf += th::Border; buf += repeat_utf8("\u2500", content_w);

        const int view_top = body_top + 4;
        const int view_rows = std::max(3, body_rows - 4);
        if (is_web && !tab.web_error.empty()) {
            goto_row(view_top); buf += std::string(static_cast<std::size_t>(margin), ' ');
            buf += th::RedDot; buf += clip_plain("Unable to load page: " + tab.web_error, content_w);
        } else if (is_web) {
            for (int r = 0; r < view_rows; ++r) {
                const int li = tab.doc_scroll + r;
                if (li < 0 || li >= static_cast<int>(tab.web_page.lines.size())) break;
                goto_row(view_top + r); buf += std::string(static_cast<std::size_t>(margin), ' ');
                const auto& rl = tab.web_page.lines[static_cast<std::size_t>(li)];
                if (rl.kind == RenderedLineKind::Rule) {
                    buf += th::Border; buf += repeat_utf8("\u2500", content_w);
                } else if (rl.kind == RenderedLineKind::Heading) {
                    buf += th::HeadingFg; buf += highlight_terms(rl.text, content_w, hi, th::HeadingFg);
                } else if (rl.kind == RenderedLineKind::SubHeading) {
                    buf += th::SubHeadFg; buf += highlight_terms(rl.text, content_w, hi, th::SubHeadFg);
                } else if (rl.kind == RenderedLineKind::Quote) {
                    buf += th::QuoteFg; buf += highlight_terms(rl.text, content_w, hi, th::QuoteFg);
                } else if (rl.kind == RenderedLineKind::Code) {
                    buf += th::CodeBg; buf += pad_str(clip_plain(rl.text, content_w), content_w);
                } else if (rl.kind == RenderedLineKind::TableRow) {
                    buf += th::TableFg; buf += pad_str(clip_plain(rl.text, content_w), content_w);
                } else if (rl.kind == RenderedLineKind::Image) {
                    buf += th::ImageFg; buf += clip_plain(rl.text, content_w);
                } else if (rl.kind == RenderedLineKind::RawAnsi) {
                    buf += rl.text;
                    buf += th::PageBg;
                } else {
                    buf += th::PageBg; buf += highlight_terms(rl.text, content_w, hi, th::PageBg);
                }
            }
        } else {
            for (int r = 0; r < view_rows; ++r) {
                const int li = tab.doc_scroll + r;
                if (li < 0 || li >= static_cast<int>(tab.doc_lines.size())) break;
                goto_row(view_top + r); buf += std::string(static_cast<std::size_t>(margin), ' ');
                const std::string& raw = tab.doc_lines[static_cast<std::size_t>(li)];
                if (!raw.empty() && raw.front() == '#') { buf += th::HeadingFg; buf += highlight_terms(raw, content_w, hi, th::HeadingFg); }
                else { buf += th::PageBg; buf += highlight_terms(raw, content_w, hi, th::PageBg); }
            }
        }

        if (is_web && tab.selected_link >= 0 && tab.selected_link < static_cast<int>(tab.web_page.links.size())) {
            const auto& lnk = tab.web_page.links[static_cast<std::size_t>(tab.selected_link)];
            goto_row(body_top + body_rows - 1);
            buf += th::ChromeBarBg;
            buf += pad_str(clip_plain(" [" + std::to_string(lnk.index) + "] " + lnk.text + " -> " + lnk.url, cols), cols);
            buf += th::Reset;
        }
    }
    // View 4: Bookmarks
    else if (kind == PageKind::Bookmarks) {
        goto_row(body_top); buf += std::string(static_cast<std::size_t>(margin), ' ');
        buf += th::HeadingFg; buf += "Bookmarks  (" + std::to_string(state.bookmarks.size()) + ")";
        goto_row(body_top + 1); buf += std::string(static_cast<std::size_t>(margin), ' ');
        buf += th::Border; buf += repeat_utf8("\u2500", content_w);

        const int list_top = body_top + 3;
        if (state.bookmarks.empty()) {
            goto_row(list_top); buf += std::string(static_cast<std::size_t>(margin), ' ');
            buf += th::Muted; buf += "No bookmarks yet. Press Ctrl+D on any web page to save it.";
        } else {
            for (int i = 0; i < static_cast<int>(state.bookmarks.size()) && (list_top + i * 2 + 1 < body_top + body_rows); ++i) {
                const bool sel = (i == tab.selected);
                const auto& bm = state.bookmarks[static_cast<std::size_t>(i)];
                goto_row(list_top + i * 2); buf += std::string(static_cast<std::size_t>(margin), ' ');
                if (sel) { buf += th::CrimsonBar; buf += "\u258e "; buf += th::LinkSelBg; } else { buf += th::PageBg; buf += "  "; buf += th::LinkBlue; }
                buf += pad_str(clip_plain(bm.title, content_w - 2), content_w - 2); buf += th::Reset;
                goto_row(list_top + i * 2 + 1); buf += std::string(static_cast<std::size_t>(margin), ' ');
                if (sel) { buf += th::CrimsonBar; buf += "\u258e "; buf += th::UrlSel; } else { buf += th::PageBg; buf += "  "; buf += th::UrlGreen; }
                buf += pad_str(clip_plain(bm.url, content_w - 2), content_w - 2);
            }
        }
    }
    // View 5: Browsing History
    else if (kind == PageKind::History) {
        goto_row(body_top); buf += std::string(static_cast<std::size_t>(margin), ' ');
        buf += th::HeadingFg; buf += "History  (" + std::to_string(state.global_history.size()) + ")";
        goto_row(body_top + 1); buf += std::string(static_cast<std::size_t>(margin), ' ');
        buf += th::Border; buf += repeat_utf8("\u2500", content_w);

        const int list_top = body_top + 3;
        if (state.global_history.empty()) {
            goto_row(list_top); buf += std::string(static_cast<std::size_t>(margin), ' ');
            buf += th::Muted; buf += "No browsing history yet.";
        } else {
            for (int i = 0; i < static_cast<int>(state.global_history.size()) && (list_top + i < body_top + body_rows); ++i) {
                const bool sel = (i == tab.selected);
                const auto& h = state.global_history[static_cast<std::size_t>(i)];
                goto_row(list_top + i); buf += std::string(static_cast<std::size_t>(margin), ' ');
                if (sel) { buf += th::CrimsonBar; buf += "\u258e "; buf += th::CardSelBg; } else { buf += th::PageBg; buf += "  "; buf += th::PageBg; }
                const std::string tag = h.is_url ? "[web] " : "[qry] ";
                buf += pad_str(clip_plain(tag + h.title + "  -  " + h.target, content_w - 2), content_w - 2);
            }
        }
    }
    // View 6: Help
    else if (kind == PageKind::Help) {
        const std::vector<std::string> help_lines = {
            "# Igris Browser - Keyboard Shortcuts",
            "",
            "  Ctrl+L          Focus omnibox (type URL, search query, or igris:// page)",
            "  Enter           Search DuckDuckGo / open URL / follow selected link",
            "  Tab             Switch DDG/LOCAL (Home/Search) or jump to next link (Web)",
            "  1 - 9           Quick-follow numbered link on a web page",
            "  Ctrl+F or /     Find text inside the current page (Enter = next match)",
            "  Ctrl+D          Bookmark / unbookmark current web page",
            "  Ctrl+B          Open Bookmarks (d/Delete removes selected)",
            "  Ctrl+H          Open Browsing History",
            "  Ctrl+S          Save current web page to downloads/*.txt",
            "  Ctrl+Y          Copy current URL to clipboard",
            "  Ctrl+T / Ctrl+W New tab / Close tab",
            "  Ctrl+Tab        Switch to next tab",
            "  Alt+Left/Right  Back / Forward (served instantly from RAM cache)",
            "  Ctrl+R          Reload fresh (bypasses cache)",
            "  Ctrl+U          Clear omnibox and go Home",
            "  Esc / Ctrl+Q    Back / Quit",
            "",
            "# Internal Pages",
            "  igris://home        New tab page",
            "  igris://bookmarks   Saved bookmarks",
            "  igris://history     Session history",
            "  igris://help        This shortcuts guide"
        };
        for (int i = 0; i < static_cast<int>(help_lines.size()) && (body_top + i < body_top + body_rows); ++i) {
            goto_row(body_top + i); buf += std::string(static_cast<std::size_t>(margin), ' ');
            const std::string& l = help_lines[static_cast<std::size_t>(i)];
            if (!l.empty() && l.front() == '#') { buf += th::HeadingFg; buf += l.substr(2); }
            else { buf += th::PageBg; buf += clip_plain(l, content_w); }
        }
    }

    goto_row(rows);
    if (tab.find_active) {
        buf += th::ChipActive;
        buf += pad_str(clip_plain(" Find: " + tab.find_query + "   (Enter=next, Esc=close)", cols), cols);
    } else if (!state.toast.empty()) {
        buf += th::ChipCache;
        buf += pad_str(clip_plain(" " + state.toast, cols), cols);
    } else {
        buf += th::FooterBg;
        int used = 1;
        auto add_key = [&](const char* k, const char* lbl) {
            const int need = static_cast<int>(std::strlen(k) + std::strlen(lbl)) + 5;
            if (used + need >= cols) return;
            buf += th::KeyCap; buf += " "; buf += k; buf += " ";
            buf += th::FooterBg; buf += " "; buf += lbl; buf += "  ";
            used += need;
        };
        buf += " ";
        add_key("Enter", "Go");
        add_key("Tab", kind == PageKind::Web ? "Link" : "DDG/Local");
        add_key("Ctrl+L", "URL");
        add_key("Ctrl+P", "Play");
        add_key("Ctrl+O", "Open");
        add_key("Ctrl+F", "Find");
        add_key("Ctrl+D", "Save");
        add_key("Ctrl+B", "Marks");
        add_key("Ctrl+H", "Hist");
        add_key("Ctrl+T", "Tab");
        add_key("Ctrl+Q", "Quit");
        buf += "\x1b[K";
    }
    buf += th::Reset;

    if (tab.find_active) {
        const int col = 8 + static_cast<int>(tab.find_query.size());
        buf += "\x1b[" + std::to_string(rows) + ";" + std::to_string(std::min(col, cols)) + "H\x1b[?25h";
    } else if (tab.omnibox_focused) {
        if (kind == PageKind::Home) {
            const int center_row = body_top + std::max(1, (body_rows - 12) / 2);
            buf += "\x1b[" + std::to_string(center_row + 5) + ";" + std::to_string(omnibox_cursor_col) + "H\x1b[?25h";
        } else {
            buf += "\x1b[2;" + std::to_string(omnibox_cursor_col) + "H\x1b[?25h";
        }
    } else {
        buf += "\x1b[?25l";
    }

    // End Synchronized Output frame
    buf.append("\x1b[?2026l", 8);

    // Double-buffered diff check: skip OS write if frame is byte-identical
    if (buf != prev_buf) {
        TerminalGuard::write_raw(buf);
        prev_buf.assign(buf.data(), buf.size());
    }
}

} // namespace

int run_tui(const InvertedIndex& index, const TuiOptions& opts) {
    TerminalGuard term;
    BrowserState state;
    state.bookmarks = load_bookmarks();
    state.new_tab(opts.initial_mode);

    std::string frame_buf;
    std::string prev_frame;
    frame_buf.reserve(65536);
    prev_frame.reserve(65536);

    auto wrap_width = [&]() {
        const TermSize ts = term.size();
        return std::max(36, std::min(92, ts.cols - (ts.cols >= 92 ? 12 : 4)));
    };
    auto show_loading = [&](const std::string& msg) {
        const TermSize ts = term.size();
        std::string b;
        b.reserve(256);
        b.append("\x1b[?2026h", 8);
        append_goto(b, ts.rows, 1);
        b += th::ChipActive;
        b += pad_str(clip_plain(" " + msg, ts.cols), ts.cols);
        b += th::Reset;
        b.append("\x1b[?2026l", 8);
        TerminalGuard::write_raw(b);
        prev_frame.clear(); // force next full frame to overwrite loading bar
    };

    while (true) {
        render_tui(term, index, state, frame_buf, prev_frame);
        state.toast.clear();
        const KeyEvent ev = term.read_key();
        BrowserTab& tab = state.tab();

        if (tab.find_active) {
            if (ev.type == KeyType::Escape) { tab.find_active = false; }
            else if (ev.type == KeyType::Enter) { jump_to_find(tab); }
            else if (ev.type == KeyType::Backspace && !tab.find_query.empty()) { tab.find_query.pop_back(); }
            else if (ev.type == KeyType::Char) { tab.find_query.push_back(ev.ch); jump_to_find(tab); }
            continue;
        }

        switch (ev.type) {
            case KeyType::CtrlC:
            case KeyType::CtrlQ:
                return 0;
            case KeyType::CtrlT:
                state.new_tab(opts.initial_mode);
                break;
            case KeyType::CtrlW:
                if (state.tabs.size() > 1) {
                    state.tabs.erase(state.tabs.begin() + state.active_tab);
                    if (state.active_tab >= static_cast<int>(state.tabs.size())) state.active_tab = static_cast<int>(state.tabs.size()) - 1;
                } else return 0;
                break;
            case KeyType::CtrlTab:
                if (state.tabs.size() > 1) state.active_tab = (state.active_tab + 1) % static_cast<int>(state.tabs.size());
                break;
            case KeyType::CtrlL:
                tab.omnibox_focused = true;
                tab.cursor = tab.omnibox.size();
                break;
            case KeyType::CtrlD:
                if (tab.current().kind == PageKind::Web && !tab.current().url.empty()) {
                    state.toggle_bookmark(tab.web_page.title, tab.current().url);
                }
                break;
            case KeyType::CtrlB:
                state.open_internal(PageKind::Bookmarks, "igris://bookmarks");
                break;
            case KeyType::CtrlH:
                state.open_internal(PageKind::History, "igris://history");
                break;
            case KeyType::CtrlF:
                if (tab.current().kind == PageKind::Web || tab.current().kind == PageKind::Document) {
                    tab.find_active = true;
                    tab.omnibox_focused = false;
                }
                break;
            case KeyType::CtrlS:
                if (tab.current().kind == PageKind::Web && !tab.web_page.lines.empty()) {
                    const std::string saved = save_page_to_downloads(tab.web_page.title, tab.current().url, tab.web_page);
                    state.toast = saved.empty() ? "Failed to save page" : ("Saved to " + saved);
                }
                break;
            case KeyType::CtrlY:
                if (!tab.omnibox.empty()) {
                    state.toast = copy_to_clipboard(tab.omnibox) ? ("Copied: " + tab.omnibox) : "Clipboard unavailable";
                }
                break;
            case KeyType::CtrlO:
                if (tab.current().kind == PageKind::Web && !tab.current().url.empty()) {
                    if (looks_like_video_url(tab.current().url)) {
                        state.toast = play_video_url(tab.current().url);
                    } else {
#ifdef _WIN32
                        ShellExecuteA(nullptr, "open", tab.current().url.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
                        state.toast = "Opened in default browser: " + tab.current().url;
#else
                        state.toast = "External open only configured on Windows";
#endif
                    }
                }
                break;
            case KeyType::CtrlP:
                if (tab.current().kind == PageKind::Web && !tab.current().url.empty()) {
                    const TermSize ts = term.size();
                    show_loading("Resolving stream & launching in-terminal player (press q to stop)...");
                    std::string status;
                    play_video_in_terminal(tab.current().url, ts.cols, ts.rows, status);
                    state.toast = status;
                    prev_frame.clear();
                }
                break;
            case KeyType::WheelUp:
                if (tab.current().kind == PageKind::Document || tab.current().kind == PageKind::Web) {
                    tab.doc_scroll = std::max(0, tab.doc_scroll - 3);
                } else if (tab.current().kind == PageKind::Search && tab.result_count() > 0) {
                    tab.selected = std::max(0, tab.selected - 1);
                    tab.omnibox_focused = false;
                }
                break;
            case KeyType::WheelDown:
                if (tab.current().kind == PageKind::Document && !tab.doc_lines.empty()) {
                    tab.doc_scroll = std::min(static_cast<int>(tab.doc_lines.size()) - 1, tab.doc_scroll + 3);
                } else if (tab.current().kind == PageKind::Web && !tab.web_page.lines.empty()) {
                    tab.doc_scroll = std::min(static_cast<int>(tab.web_page.lines.size()) - 1, tab.doc_scroll + 3);
                } else if (tab.current().kind == PageKind::Search && tab.result_count() > 0) {
                    tab.selected = std::min(tab.result_count() - 1, tab.selected + 1);
                    tab.omnibox_focused = false;
                }
                break;
            case KeyType::MouseClick:
                if (ev.y == 1) {
                    const TermSize ts = term.size();
                    const int tab_w = std::min(24, std::max(13, (ts.cols - 20) / std::max(1, static_cast<int>(state.tabs.size()))));
                    int col = 11;
                    bool handled = false;
                    for (int i = 0; i < static_cast<int>(state.tabs.size()); ++i) {
                        if (ev.x >= col && ev.x < col + tab_w) {
                            state.active_tab = i;
                            handled = true;
                            break;
                        }
                        col += tab_w + 1;
                    }
                    if (!handled && ev.x >= col && ev.x <= col + 3) {
                        state.new_tab(opts.initial_mode);
                    }
                } else if (ev.y == 2) {
                    if (ev.x <= 4 && tab.can_back()) { --tab.history_idx; state.restore_from_history(index, opts.max_results, wrap_width()); }
                    else if (ev.x <= 7 && tab.can_forward()) { ++tab.history_idx; state.restore_from_history(index, opts.max_results, wrap_width()); }
                    else if (ev.x <= 10) {
                        if (tab.current().kind == PageKind::Web) { show_loading("Reloading..."); state.open_url(tab.current().url, wrap_width(), false, true); }
                        else if (tab.current().kind == PageKind::Search) { show_loading("Refreshing..."); state.execute_search(index, opts.max_results, false, true); }
                    } else {
                        tab.omnibox_focused = true;
                        tab.cursor = tab.omnibox.size();
                    }
                } else if (tab.current().kind == PageKind::Search && ev.y >= 7) {
                    const int slot = (ev.y - 7) / 5;
                    const int idx = tab.scroll + slot;
                    if (idx >= 0 && idx < tab.result_count()) {
                        tab.selected = idx;
                        tab.omnibox_focused = false;
                        const int w = wrap_width();
                        if (tab.engine == SearchEngine::DuckDuckGo) {
                            const std::string u = tab.web_results[static_cast<std::size_t>(idx)].url;
                            show_loading("Loading " + u + " ...");
                            state.open_url(u, w, true, false);
                        } else {
                            state.open_document(tab.results[static_cast<std::size_t>(idx)]);
                        }
                    }
                }
                break;
            case KeyType::AltLeft:
                if (tab.can_back()) { --tab.history_idx; state.restore_from_history(index, opts.max_results, wrap_width()); }
                break;
            case KeyType::AltRight:
                if (tab.can_forward()) { ++tab.history_idx; state.restore_from_history(index, opts.max_results, wrap_width()); }
                break;
            case KeyType::CtrlR:
                if (tab.current().kind == PageKind::Search) {
                    state.doc_cache.clear();
                    show_loading("Refreshing search...");
                    state.execute_search(index, opts.max_results, false, true);
                } else if (tab.current().kind == PageKind::Web) {
                    show_loading("Reloading " + tab.current().url + " ...");
                    state.open_url(tab.current().url, wrap_width(), false, true);
                } else if (tab.current().kind == PageKind::Document) {
                    tab.doc_lines = state.get_doc_lines(tab.current().doc_path, true);
                }
                break;
            case KeyType::Escape:
                if (tab.can_back()) { --tab.history_idx; state.restore_from_history(index, opts.max_results, wrap_width()); }
                else if (tab.current().kind == PageKind::Search && !tab.omnibox.empty()) {
                    tab.omnibox.clear(); tab.cursor = 0; state.execute_search(index, opts.max_results, true); tab.omnibox_focused = true;
                } else return 0;
                break;
            case KeyType::Tab:
                if (tab.current().kind == PageKind::Web && !tab.web_page.links.empty() && !tab.omnibox_focused) {
                    tab.selected_link = (tab.selected_link + 1) % static_cast<int>(tab.web_page.links.size());
                } else {
                    tab.engine = (tab.engine == SearchEngine::DuckDuckGo) ? SearchEngine::Local : SearchEngine::DuckDuckGo;
                    if (tab.current().kind == PageKind::Search && !tab.omnibox.empty()) {
                        state.execute_search(index, opts.max_results, false, false);
                    }
                }
                break;
            case KeyType::Enter: {
                const int w = wrap_width();
                if (tab.omnibox_focused && looks_like_url(tab.omnibox)) {
                    show_loading("Loading " + tab.omnibox + " ...");
                    state.open_url(tab.omnibox, w, true, false);
                } else if (tab.current().kind == PageKind::Bookmarks && !state.bookmarks.empty()) {
                    const std::string u = state.bookmarks[static_cast<std::size_t>(tab.selected)].url;
                    show_loading("Loading " + u + " ...");
                    state.open_url(u, w, true, false);
                } else if (tab.current().kind == PageKind::History && !state.global_history.empty()) {
                    const auto h = state.global_history[static_cast<std::size_t>(tab.selected)];
                    if (h.is_url) { show_loading("Loading " + h.target + " ..."); state.open_url(h.target, w, true, false); }
                    else { tab.omnibox = h.target; tab.cursor = h.target.size(); tab.engine = SearchEngine::DuckDuckGo; state.execute_search(index, opts.max_results, true, false); tab.omnibox_focused = false; }
                } else if (tab.current().kind == PageKind::Web && !tab.omnibox_focused &&
                           tab.selected_link >= 0 && tab.selected_link < static_cast<int>(tab.web_page.links.size())) {
                    const std::string u = tab.web_page.links[static_cast<std::size_t>(tab.selected_link)].url;
                    show_loading("Loading " + u + " ...");
                    state.open_url(u, w, true, false);
                } else if (tab.current().kind == PageKind::Search && tab.omnibox_focused &&
                           tab.engine == SearchEngine::DuckDuckGo && tab.omnibox != tab.current().query) {
                    show_loading("Searching DuckDuckGo for \"" + tab.omnibox + "\" ...");
                    state.execute_search(index, opts.max_results, true, false);
                    tab.omnibox_focused = false;
                } else if (tab.current().kind == PageKind::Search && tab.engine == SearchEngine::DuckDuckGo && !tab.web_results.empty()) {
                    const std::string u = tab.web_results[static_cast<std::size_t>(tab.selected)].url;
                    show_loading("Loading " + u + " ...");
                    state.open_url(u, w, true, false);
                } else if (tab.current().kind == PageKind::Search && tab.engine == SearchEngine::Local && !tab.results.empty()) {
                    state.open_document(tab.results[static_cast<std::size_t>(tab.selected)]);
                } else if (tab.current().kind == PageKind::Home || tab.omnibox_focused) {
                    if (tab.engine == SearchEngine::DuckDuckGo && !tab.omnibox.empty()) show_loading("Searching DuckDuckGo for \"" + tab.omnibox + "\" ...");
                    state.execute_search(index, opts.max_results, true, false);
                    if (tab.engine == SearchEngine::DuckDuckGo && !tab.web_results.empty()) tab.omnibox_focused = false;
                }
                break;
            }
            case KeyType::Up:
                if (tab.current().kind == PageKind::Document || tab.current().kind == PageKind::Web) tab.doc_scroll = std::max(0, tab.doc_scroll - 1);
                else if (tab.current().kind == PageKind::Bookmarks || tab.current().kind == PageKind::History) tab.selected = std::max(0, tab.selected - 1);
                else if (tab.current().kind == PageKind::Search && tab.result_count() > 0) { tab.selected = std::max(0, tab.selected - 1); tab.omnibox_focused = false; }
                break;
            case KeyType::Down:
                if (tab.current().kind == PageKind::Document && !tab.doc_lines.empty()) tab.doc_scroll = std::min(static_cast<int>(tab.doc_lines.size()) - 1, tab.doc_scroll + 1);
                else if (tab.current().kind == PageKind::Web && !tab.web_page.lines.empty()) tab.doc_scroll = std::min(static_cast<int>(tab.web_page.lines.size()) - 1, tab.doc_scroll + 1);
                else if (tab.current().kind == PageKind::Bookmarks && !state.bookmarks.empty()) tab.selected = std::min(static_cast<int>(state.bookmarks.size()) - 1, tab.selected + 1);
                else if (tab.current().kind == PageKind::History && !state.global_history.empty()) tab.selected = std::min(static_cast<int>(state.global_history.size()) - 1, tab.selected + 1);
                else if (tab.current().kind == PageKind::Search && tab.result_count() > 0) { tab.selected = std::min(tab.result_count() - 1, tab.selected + 1); tab.omnibox_focused = false; }
                break;
            case KeyType::PageUp:
                if (tab.current().kind == PageKind::Document || tab.current().kind == PageKind::Web) tab.doc_scroll = std::max(0, tab.doc_scroll - 12);
                else tab.selected = std::max(0, tab.selected - 5);
                break;
            case KeyType::PageDown:
                if (tab.current().kind == PageKind::Document && !tab.doc_lines.empty()) tab.doc_scroll = std::min(static_cast<int>(tab.doc_lines.size()) - 1, tab.doc_scroll + 12);
                else if (tab.current().kind == PageKind::Web && !tab.web_page.lines.empty()) tab.doc_scroll = std::min(static_cast<int>(tab.web_page.lines.size()) - 1, tab.doc_scroll + 12);
                else if (tab.result_count() > 0) tab.selected = std::min(tab.result_count() - 1, tab.selected + 5);
                break;
            case KeyType::Delete:
                if (tab.current().kind == PageKind::Bookmarks && !tab.omnibox_focused && !state.bookmarks.empty()) {
                    state.bookmarks.erase(state.bookmarks.begin() + tab.selected);
                    save_bookmarks(state.bookmarks);
                    if (tab.selected >= static_cast<int>(state.bookmarks.size())) tab.selected = std::max(0, static_cast<int>(state.bookmarks.size()) - 1);
                    state.toast = "Bookmark removed";
                } else if (tab.omnibox_focused && tab.cursor < tab.omnibox.size()) {
                    tab.omnibox.erase(tab.cursor, 1);
                    if (tab.engine == SearchEngine::Local && !looks_like_url(tab.omnibox)) state.execute_search(index, opts.max_results, true, false);
                }
                break;
            case KeyType::Backspace:
                if (tab.omnibox_focused && tab.cursor > 0) {
                    tab.omnibox.erase(tab.cursor - 1, 1); --tab.cursor;
                    if (tab.engine == SearchEngine::Local && !looks_like_url(tab.omnibox)) state.execute_search(index, opts.max_results, true, false);
                } else if (tab.can_back()) { --tab.history_idx; state.restore_from_history(index, opts.max_results, wrap_width()); }
                break;
            case KeyType::Left:
                if (tab.omnibox_focused && tab.cursor > 0) --tab.cursor;
                break;
            case KeyType::Right:
                if (tab.omnibox_focused && tab.cursor < tab.omnibox.size()) ++tab.cursor;
                break;
            case KeyType::Home:
                if (tab.omnibox_focused) tab.cursor = 0; else tab.doc_scroll = 0;
                break;
            case KeyType::End:
                if (tab.omnibox_focused) tab.cursor = tab.omnibox.size();
                break;
            case KeyType::CtrlU:
                tab.omnibox.clear(); tab.cursor = 0; tab.omnibox_focused = true;
                state.execute_search(index, opts.max_results, true, false);
                break;
            case KeyType::Char:
                if (!tab.omnibox_focused && (tab.current().kind == PageKind::Web || tab.current().kind == PageKind::Document)) {
                    if (ev.ch == '/') { tab.find_active = true; break; }
                    if (tab.current().kind == PageKind::Web && ev.ch >= '1' && ev.ch <= '9') {
                        const int idx = ev.ch - '1';
                        if (idx < static_cast<int>(tab.web_page.links.size())) {
                            const std::string u = tab.web_page.links[static_cast<std::size_t>(idx)].url;
                            show_loading("Loading " + u + " ...");
                            state.open_url(u, wrap_width(), true, false);
                            break;
                        }
                    }
                    tab.omnibox.clear(); tab.cursor = 0; tab.omnibox_focused = true;
                }
                if (!tab.omnibox_focused && tab.current().kind == PageKind::Bookmarks && ev.ch == 'd' && !state.bookmarks.empty()) {
                    state.bookmarks.erase(state.bookmarks.begin() + tab.selected);
                    save_bookmarks(state.bookmarks);
                    if (tab.selected >= static_cast<int>(state.bookmarks.size())) tab.selected = std::max(0, static_cast<int>(state.bookmarks.size()) - 1);
                    state.toast = "Bookmark removed";
                    break;
                }
                tab.omnibox_focused = true;
                tab.omnibox.insert(tab.cursor, 1, ev.ch);
                ++tab.cursor;
                if (tab.engine == SearchEngine::Local && !looks_like_url(tab.omnibox)) {
                    state.execute_search(index, opts.max_results, true, false);
                }
                break;
            case KeyType::Resize:
            case KeyType::None:
                break;
        }
    }
}

} // namespace scout
