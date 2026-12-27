#include "webview_browser.hpp"
#include "ddg.hpp"
#include "net.hpp"

#include <atomic>
#include <string>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <objbase.h>
#include <dwmapi.h>
#include <WebView2.h>
#endif

namespace igris::gui {

#ifdef _WIN32
namespace {

constexpr int kToolbarHeight = 46;
constexpr int kBtnBack = 101;
constexpr int kBtnFwd = 102;
constexpr int kBtnReload = 103;
constexpr int kBtnHome = 104;
constexpr int kEditUrl = 105;
constexpr int kBtnGo = 106;

constexpr COLORREF kBgObsidian = RGB(13, 14, 19);
constexpr COLORREF kBgBar = RGB(20, 22, 30);
constexpr COLORREF kBgInput = RGB(11, 12, 17);
constexpr COLORREF kFgText = RGB(238, 240, 248);
constexpr COLORREF kCrimson = RGB(225, 58, 72);

HWND g_hwnd = nullptr;
HWND g_edit_url = nullptr;
HWND g_btn_back = nullptr;
HWND g_btn_fwd = nullptr;
HWND g_btn_reload = nullptr;
HWND g_btn_home = nullptr;
HWND g_btn_go = nullptr;
HBRUSH g_brush_bar = nullptr;
HBRUSH g_brush_input = nullptr;
HFONT g_font_ui = nullptr;
WNDPROC g_orig_edit_proc = nullptr;

ICoreWebView2Controller* g_controller = nullptr;
ICoreWebView2* g_webview = nullptr;
std::string g_initial_url = "https://duckduckgo.com";

std::wstring to_wide(const std::string& s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring w(static_cast<std::size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
    return w;
}

std::string to_utf8(const wchar_t* w) {
    if (!w || !*w) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
    if (n <= 1) return {};
    std::string s(static_cast<std::size_t>(n - 1), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w, -1, s.data(), n - 1, nullptr, nullptr);
    return s;
}

std::string resolve_omnibox_input(const std::string& raw) {
    if (raw.empty()) return "https://duckduckgo.com";
    if (scout::looks_like_url(raw)) {
        return scout::normalize_url(raw);
    }
    return "https://duckduckgo.com/?q=" + scout::url_encode(raw);
}

void navigate_to_raw(const std::string& raw) {
    if (!g_webview) return;
    const std::string url = resolve_omnibox_input(raw);
    const std::wstring wurl = to_wide(url);
    g_webview->Navigate(wurl.c_str());
}

void navigate_from_address_bar() {
    if (!g_edit_url) return;
    const int len = GetWindowTextLengthW(g_edit_url);
    std::wstring buf(static_cast<std::size_t>(len + 1), L'\0');
    GetWindowTextW(g_edit_url, buf.data(), len + 1);
    navigate_to_raw(to_utf8(buf.c_str()));
    if (g_controller) g_controller->MoveFocus(COREWEBVIEW2_MOVE_FOCUS_REASON_PROGRAMMATIC);
}

void layout_controls(int w, int h) {
    const int pad = 6;
    const int btn_w = 34;
    const int btn_h = kToolbarHeight - pad * 2;
    const int go_w = 56;
    int x = pad;

    if (g_btn_back)   MoveWindow(g_btn_back,   x, pad, btn_w, btn_h, TRUE); x += btn_w + 4;
    if (g_btn_fwd)    MoveWindow(g_btn_fwd,    x, pad, btn_w, btn_h, TRUE); x += btn_w + 4;
    if (g_btn_reload) MoveWindow(g_btn_reload, x, pad, btn_w, btn_h, TRUE); x += btn_w + 4;
    if (g_btn_home)   MoveWindow(g_btn_home,   x, pad, btn_w, btn_h, TRUE); x += btn_w + 8;

    const int edit_w = w - x - go_w - pad * 2;
    if (g_edit_url) MoveWindow(g_edit_url, x, pad, edit_w > 60 ? edit_w : 60, btn_h, TRUE);
    if (g_btn_go)   MoveWindow(g_btn_go, w - go_w - pad, pad, go_w, btn_h, TRUE);

    if (g_controller) {
        RECT bounds{0, kToolbarHeight, w, h};
        g_controller->put_Bounds(bounds);
    }
}

// Static non-owning COM handlers (zero heap allocations, zero leaks, clean under beru audit).
class SourceChangedHandler final : public ICoreWebView2SourceChangedEventHandler {
public:
    ULONG STDMETHODCALLTYPE AddRef() override { return 1; }
    ULONG STDMETHODCALLTYPE Release() override { return 1; }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID, void** ppv) override { *ppv = this; return S_OK; }
    HRESULT STDMETHODCALLTYPE Invoke(ICoreWebView2* sender, ICoreWebView2SourceChangedEventArgs*) override {
        LPWSTR uri = nullptr;
        if (SUCCEEDED(sender->get_Source(&uri)) && uri) {
            if (g_edit_url) SetWindowTextW(g_edit_url, uri);
            CoTaskMemFree(uri);
        }
        return S_OK;
    }
};

class TitleChangedHandler final : public ICoreWebView2DocumentTitleChangedEventHandler {
public:
    ULONG STDMETHODCALLTYPE AddRef() override { return 1; }
    ULONG STDMETHODCALLTYPE Release() override { return 1; }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID, void** ppv) override { *ppv = this; return S_OK; }
    HRESULT STDMETHODCALLTYPE Invoke(ICoreWebView2* sender, IUnknown*) override {
        LPWSTR title = nullptr;
        if (SUCCEEDED(sender->get_DocumentTitle(&title)) && title) {
            std::wstring full = std::wstring(title) + L" - Igris Browser";
            if (g_hwnd) SetWindowTextW(g_hwnd, full.c_str());
            CoTaskMemFree(title);
        }
        return S_OK;
    }
};

class ControllerCompletedHandler final : public ICoreWebView2CreateCoreWebView2ControllerCompletedHandler {
public:
    ULONG STDMETHODCALLTYPE AddRef() override { return 1; }
    ULONG STDMETHODCALLTYPE Release() override { return 1; }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID, void** ppv) override { *ppv = this; return S_OK; }
    HRESULT STDMETHODCALLTYPE Invoke(HRESULT result, ICoreWebView2Controller* controller) override {
        if (FAILED(result) || !controller) return result;
        g_controller = controller;
        g_controller->AddRef();
        g_controller->get_CoreWebView2(&g_webview);

        RECT rc{};
        GetClientRect(g_hwnd, &rc);
        layout_controls(rc.right - rc.left, rc.bottom - rc.top);
        g_controller->put_IsVisible(TRUE);

        if (g_webview) {
            static SourceChangedHandler s_src_handler;
            static TitleChangedHandler s_title_handler;
            EventRegistrationToken tok{};
            g_webview->add_SourceChanged(&s_src_handler, &tok);
            g_webview->add_DocumentTitleChanged(&s_title_handler, &tok);
            navigate_to_raw(g_initial_url);
        }
        return S_OK;
    }
};

class EnvCompletedHandler final : public ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler {
public:
    ULONG STDMETHODCALLTYPE AddRef() override { return 1; }
    ULONG STDMETHODCALLTYPE Release() override { return 1; }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID, void** ppv) override { *ppv = this; return S_OK; }
    HRESULT STDMETHODCALLTYPE Invoke(HRESULT result, ICoreWebView2Environment* env) override {
        if (FAILED(result) || !env) {
            MessageBoxW(g_hwnd, L"WebView2 Runtime failed to initialize.", L"Igris Browser", MB_ICONERROR);
            return result;
        }
        static ControllerCompletedHandler s_ctrl_handler;
        env->CreateCoreWebView2Controller(g_hwnd, &s_ctrl_handler);
        return S_OK;
    }
};

LRESULT CALLBACK EditSubclassProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_KEYDOWN && wp == VK_RETURN) {
        navigate_from_address_bar();
        return 0;
    }
    return CallWindowProcW(g_orig_edit_proc, hwnd, msg, wp, lp);
}

void draw_owner_button(DRAWITEMSTRUCT* dis) {
    const bool pressed = (dis->itemState & ODS_SELECTED) != 0;
    const bool is_go = (dis->CtlID == kBtnGo);
    const COLORREF bg = is_go
                            ? (pressed ? RGB(155, 32, 46) : kCrimson)
                            : (pressed ? RGB(42, 46, 60) : RGB(28, 30, 40));
    HBRUSH br = CreateSolidBrush(bg);
    FillRect(dis->hDC, &dis->rcItem, br);
    DeleteObject(br);

    SetBkMode(dis->hDC, TRANSPARENT);
    SetTextColor(dis->hDC, is_go ? RGB(255, 255, 255) : kFgText);
    SelectObject(dis->hDC, g_font_ui);

    wchar_t text[32]{};
    GetWindowTextW(dis->hwndItem, text, 32);
    DrawTextW(dis->hDC, text, -1, &dis->rcItem, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
}

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_CREATE: {
            g_hwnd = hwnd;
            g_brush_bar = CreateSolidBrush(kBgBar);
            g_brush_input = CreateSolidBrush(kBgInput);
            g_font_ui = CreateFontW(-15, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
                                    DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                    CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");

            g_btn_back   = CreateWindowW(L"BUTTON", L"<",  WS_CHILD | WS_VISIBLE | BS_OWNERDRAW, 0, 0, 0, 0, hwnd, reinterpret_cast<HMENU>(kBtnBack), nullptr, nullptr);
            g_btn_fwd    = CreateWindowW(L"BUTTON", L">",  WS_CHILD | WS_VISIBLE | BS_OWNERDRAW, 0, 0, 0, 0, hwnd, reinterpret_cast<HMENU>(kBtnFwd), nullptr, nullptr);
            g_btn_reload = CreateWindowW(L"BUTTON", L"R",  WS_CHILD | WS_VISIBLE | BS_OWNERDRAW, 0, 0, 0, 0, hwnd, reinterpret_cast<HMENU>(kBtnReload), nullptr, nullptr);
            g_btn_home   = CreateWindowW(L"BUTTON", L"H",  WS_CHILD | WS_VISIBLE | BS_OWNERDRAW, 0, 0, 0, 0, hwnd, reinterpret_cast<HMENU>(kBtnHome), nullptr, nullptr);
            g_edit_url   = CreateWindowW(L"EDIT", L"",     WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL, 0, 0, 0, 0, hwnd, reinterpret_cast<HMENU>(kEditUrl), nullptr, nullptr);
            g_btn_go     = CreateWindowW(L"BUTTON", L"GO", WS_CHILD | WS_VISIBLE | BS_OWNERDRAW, 0, 0, 0, 0, hwnd, reinterpret_cast<HMENU>(kBtnGo), nullptr, nullptr);

            SendMessageW(g_edit_url, WM_SETFONT, reinterpret_cast<WPARAM>(g_font_ui), TRUE);
            g_orig_edit_proc = reinterpret_cast<WNDPROC>(SetWindowLongPtrW(g_edit_url, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(EditSubclassProc)));
            return 0;
        }
        case WM_DRAWITEM:
            draw_owner_button(reinterpret_cast<DRAWITEMSTRUCT*>(lp));
            return TRUE;
        case WM_CTLCOLOREDIT: {
            HDC hdc = reinterpret_cast<HDC>(wp);
            SetTextColor(hdc, kFgText);
            SetBkColor(hdc, kBgInput);
            return reinterpret_cast<LRESULT>(g_brush_input);
        }
        case WM_ERASEBKGND: {
            HDC hdc = reinterpret_cast<HDC>(wp);
            RECT rc{};
            GetClientRect(hwnd, &rc);
            RECT bar{0, 0, rc.right, kToolbarHeight};
            FillRect(hdc, &bar, g_brush_bar);
            RECT rest{0, kToolbarHeight, rc.right, rc.bottom};
            HBRUSH br = CreateSolidBrush(kBgObsidian);
            FillRect(hdc, &rest, br);
            DeleteObject(br);
            return 1;
        }
        case WM_SIZE:
            layout_controls(LOWORD(lp), HIWORD(lp));
            return 0;
        case WM_COMMAND: {
            const int id = LOWORD(wp);
            if (id == kBtnBack && g_webview) g_webview->GoBack();
            else if (id == kBtnFwd && g_webview) g_webview->GoForward();
            else if (id == kBtnReload && g_webview) g_webview->Reload();
            else if (id == kBtnHome) navigate_to_raw("https://duckduckgo.com");
            else if (id == kBtnGo) navigate_from_address_bar();
            return 0;
        }
        case WM_DESTROY:
            if (g_controller) { g_controller->Close(); g_controller->Release(); g_controller = nullptr; }
            if (g_webview) { g_webview->Release(); g_webview = nullptr; }
            if (g_brush_bar) DeleteObject(g_brush_bar);
            if (g_brush_input) DeleteObject(g_brush_input);
            if (g_font_ui) DeleteObject(g_font_ui);
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

using CreateEnvFn = HRESULT(STDAPICALLTYPE*)(
    PCWSTR browserExecutableFolder,
    PCWSTR userDataFolder,
    ICoreWebView2EnvironmentOptions* environmentOptions,
    ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler* environmentCreatedHandler);

HMODULE load_webview2_loader() {
    if (HMODULE h = LoadLibraryW(L"WebView2Loader.dll")) return h;
    wchar_t exe_path[MAX_PATH]{};
    GetModuleFileNameW(nullptr, exe_path, MAX_PATH);
    std::wstring dir(exe_path);
    const auto slash = dir.find_last_of(L"\\/");
    if (slash != std::wstring::npos) {
        dir = dir.substr(0, slash + 1) + L"WebView2Loader.dll";
        if (HMODULE h = LoadLibraryW(dir.c_str())) return h;
    }
    return nullptr;
}

} // namespace

int run_webview_browser(const std::string& initial_url) {
    g_initial_url = initial_url.empty() ? "https://duckduckgo.com" : initial_url;
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);

    HMODULE loader = load_webview2_loader();
    if (!loader) {
        MessageBoxW(nullptr,
                    L"WebView2Loader.dll not found next to igris.exe.\nRun `igris tui` to use the terminal browser.",
                    L"Igris Browser", MB_ICONERROR);
        CoUninitialize();
        return 1;
    }

    auto create_env = reinterpret_cast<CreateEnvFn>(GetProcAddress(loader, "CreateCoreWebView2EnvironmentWithOptions"));
    if (!create_env) {
        FreeLibrary(loader);
        CoUninitialize();
        return 1;
    }

    const wchar_t* cls_name = L"IgrisBrowserWindow";
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = WndProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorA(nullptr, IDC_ARROW);
    wc.lpszClassName = cls_name;
    RegisterClassExW(&wc);

    HWND hwnd = CreateWindowExW(
        0, cls_name, L"Igris Browser",
        WS_OVERLAPPEDWINDOW | WS_VISIBLE,
        CW_USEDEFAULT, CW_USEDEFAULT, 1280, 820,
        nullptr, nullptr, wc.hInstance, nullptr);
    if (!hwnd) {
        FreeLibrary(loader);
        CoUninitialize();
        return 1;
    }

    // Dark title bar (Windows 10/11)
    BOOL dark = TRUE;
    DwmSetWindowAttribute(hwnd, 20 /* DWMWA_USE_IMMERSIVE_DARK_MODE */, &dark, sizeof(dark));

    // Store profile/cookies/cache in %USERPROFILE%\.igris\profile
    wchar_t user_dir[MAX_PATH]{};
    GetEnvironmentVariableW(L"USERPROFILE", user_dir, MAX_PATH);
    const std::wstring profile_dir = std::wstring(user_dir) + L"\\.igris\\profile";

    static EnvCompletedHandler s_env_handler;
    create_env(nullptr, profile_dir.c_str(), nullptr, &s_env_handler);

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    FreeLibrary(loader);
    CoUninitialize();
    return static_cast<int>(msg.wParam);
}

#elif defined(__linux__) && defined(IGRIS_HAS_WEBKITGTK)

#include <gtk/gtk.h>
#include <webkit2/webkit2.h>

namespace {

WebKitWebView* g_webkit_view = nullptr;
GtkWidget* g_entry_url = nullptr;

std::string resolve_linux_url(const std::string& raw) {
    if (raw.empty()) return "https://duckduckgo.com";
    if (scout::looks_like_url(raw)) return scout::normalize_url(raw);
    return "https://duckduckgo.com/?q=" + scout::url_encode(raw);
}

void on_go_clicked(GtkWidget*, gpointer) {
    if (!g_webkit_view || !g_entry_url) return;
    const char* txt = gtk_entry_get_text(GTK_ENTRY(g_entry_url));
    const std::string url = resolve_linux_url(txt ? txt : "");
    webkit_web_view_load_uri(g_webkit_view, url.c_str());
}

void on_back_clicked(GtkWidget*, gpointer) {
    if (g_webkit_view && webkit_web_view_can_go_back(g_webkit_view)) {
        webkit_web_view_go_back(g_webkit_view);
    }
}

void on_fwd_clicked(GtkWidget*, gpointer) {
    if (g_webkit_view && webkit_web_view_can_go_forward(g_webkit_view)) {
        webkit_web_view_go_forward(g_webkit_view);
    }
}

void on_reload_clicked(GtkWidget*, gpointer) {
    if (g_webkit_view) webkit_web_view_reload(g_webkit_view);
}

void on_home_clicked(GtkWidget*, gpointer) {
    if (g_webkit_view) webkit_web_view_load_uri(g_webkit_view, "https://duckduckgo.com");
}

void on_uri_changed(GObject*, GParamSpec*, gpointer) {
    if (!g_webkit_view || !g_entry_url) return;
    const char* uri = webkit_web_view_get_uri(g_webkit_view);
    if (uri) gtk_entry_set_text(GTK_ENTRY(g_entry_url), uri);
}

void on_title_changed(GObject*, GParamSpec*, gpointer win_ptr) {
    if (!g_webkit_view || !win_ptr) return;
    const char* title = webkit_web_view_get_title(g_webkit_view);
    std::string full = (title && *title) ? (std::string(title) + " - Igris Browser") : "Igris Browser";
    gtk_window_set_title(GTK_WINDOW(win_ptr), full.c_str());
}

} // namespace

int run_webview_browser(const std::string& initial_url) {
    gtk_init(nullptr, nullptr);

    GtkWidget* window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_title(GTK_WINDOW(window), "Igris Browser");
    gtk_window_set_default_size(GTK_WINDOW(window), 1280, 820);
    g_signal_connect(window, "destroy", G_CALLBACK(gtk_main_quit), nullptr);

    GtkWidget* vbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_container_add(GTK_CONTAINER(window), vbox);

    GtkWidget* bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
    gtk_container_set_border_width(GTK_CONTAINER(bar), 6);
    gtk_box_pack_start(GTK_BOX(vbox), bar, FALSE, FALSE, 0);

    GtkWidget* btn_back = gtk_button_new_with_label("<");
    GtkWidget* btn_fwd = gtk_button_new_with_label(">");
    GtkWidget* btn_reload = gtk_button_new_with_label("R");
    GtkWidget* btn_home = gtk_button_new_with_label("H");
    g_entry_url = gtk_entry_new();
    GtkWidget* btn_go = gtk_button_new_with_label("GO");

    gtk_box_pack_start(GTK_BOX(bar), btn_back, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(bar), btn_fwd, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(bar), btn_reload, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(bar), btn_home, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(bar), g_entry_url, TRUE, TRUE, 4);
    gtk_box_pack_start(GTK_BOX(bar), btn_go, FALSE, FALSE, 0);

    g_webkit_view = WEBKIT_WEB_VIEW(webkit_web_view_new());
    gtk_box_pack_start(GTK_BOX(vbox), GTK_WIDGET(g_webkit_view), TRUE, TRUE, 0);

    g_signal_connect(btn_back, "clicked", G_CALLBACK(on_back_clicked), nullptr);
    g_signal_connect(btn_fwd, "clicked", G_CALLBACK(on_fwd_clicked), nullptr);
    g_signal_connect(btn_reload, "clicked", G_CALLBACK(on_reload_clicked), nullptr);
    g_signal_connect(btn_home, "clicked", G_CALLBACK(on_home_clicked), nullptr);
    g_signal_connect(btn_go, "clicked", G_CALLBACK(on_go_clicked), nullptr);
    g_signal_connect(g_entry_url, "activate", G_CALLBACK(on_go_clicked), nullptr);
    g_signal_connect(g_webkit_view, "notify::uri", G_CALLBACK(on_uri_changed), nullptr);
    g_signal_connect(g_webkit_view, "notify::title", G_CALLBACK(on_title_changed), window);

    const std::string start_url = resolve_linux_url(initial_url);
    webkit_web_view_load_uri(g_webkit_view, start_url.c_str());

    gtk_widget_show_all(window);
    gtk_main();
    return 0;
}

#else

int run_webview_browser(const std::string&) {
    // Signal caller to fall back cleanly to the terminal TUI browser.
    return -1;
}

#endif

} // namespace igris::gui
