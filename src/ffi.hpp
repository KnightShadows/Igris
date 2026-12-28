#pragma once

#include <cstdint>

#if defined(_WIN32)
#  if defined(IGRIS_FFI_BUILD)
#    define IGRIS_FFI_API __declspec(dllexport)
#  else
#    define IGRIS_FFI_API __declspec(dllimport)
#  endif
#else
#  define IGRIS_FFI_API __attribute__((visibility("default")))
#endif

extern "C" {

// Opaque handle lifecycle (no raw heap pointers exposed across ABI boundaries).
IGRIS_FFI_API std::uint64_t igris_engine_create();
IGRIS_FFI_API void igris_engine_destroy(std::uint64_t handle);

// Legacy plain-text navigation helper.
IGRIS_FFI_API const char* igris_engine_navigate(std::uint64_t handle, const char* url, int wrap_width);

// Rich structured navigation returning TSV-style records:
//   OK
//   TITLE\t<title>
//   URL\t<final_url>
//   META\t<status_code>\t<bytes>\t<elapsed_ms>\t<from_cache:0|1>
//   LINE\t<RenderedLineKind int>\t<text>
//   LINK\t<index>\t<text>\t<url>
// or:
//   ERR\t<message>
IGRIS_FFI_API const char* igris_engine_navigate_ex(std::uint64_t handle,
                                                   const char* url,
                                                   int wrap_width,
                                                   int force_fresh,
                                                   int incognito);

IGRIS_FFI_API const char* igris_engine_search(std::uint64_t handle, const char* query);
IGRIS_FFI_API const char* igris_engine_bookmarks(std::uint64_t handle);
IGRIS_FFI_API const char* igris_engine_history(std::uint64_t handle);
IGRIS_FFI_API const char* igris_engine_downloads(std::uint64_t handle);
IGRIS_FFI_API const char* igris_engine_cookies(std::uint64_t handle);
IGRIS_FFI_API const char* igris_engine_status(std::uint64_t handle);

// Actions
IGRIS_FFI_API int igris_engine_toggle_bookmark(std::uint64_t handle, const char* title, const char* url);
IGRIS_FFI_API const char* igris_engine_save_page(std::uint64_t handle, const char* url);

// Render a URL via headless Chrome/Edge (fallback Obscura) into a compact RGB24
// pixel buffer sized for half-block fallback (out_w x out_h, out_h even).
IGRIS_FFI_API const unsigned char* igris_engine_render_rgb24(std::uint64_t handle,
                                                             const char* url,
                                                             int max_cols,
                                                             int max_rows,
                                                             int* out_w,
                                                             int* out_h);

// Render a URL into crisp Sixel (Windows Terminal) or Kitty pixel escape sequence
// scaled up to max_px_w x max_px_h. Returns nullptr on failure.
IGRIS_FFI_API const char* igris_engine_render_sixel(std::uint64_t handle,
                                                    const char* url,
                                                    int max_px_w,
                                                    int max_px_h);

} // extern "C"
