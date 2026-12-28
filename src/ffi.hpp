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

// Core browser operations. Returned C strings are owned by the engine handle and
// remain valid until the next call on the same handle or igris_engine_destroy().
IGRIS_FFI_API const char* igris_engine_navigate(std::uint64_t handle, const char* url, int wrap_width);
IGRIS_FFI_API const char* igris_engine_search(std::uint64_t handle, const char* query);
IGRIS_FFI_API const char* igris_engine_bookmarks(std::uint64_t handle);
IGRIS_FFI_API const char* igris_engine_history(std::uint64_t handle);
IGRIS_FFI_API const char* igris_engine_downloads(std::uint64_t handle);
IGRIS_FFI_API const char* igris_engine_status(std::uint64_t handle);

// Optional helper to toggle a bookmark directly from Rust UI.
IGRIS_FFI_API int igris_engine_toggle_bookmark(std::uint64_t handle, const char* title, const char* url);

} // extern "C"
