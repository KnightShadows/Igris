cmake_minimum_required(VERSION 3.20)
project(igris LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

option(IGRIS_NATIVE_ARCH "Optimize for the host CPU architecture (-march=native)" OFF)
option(IGRIS_STATIC_MINGW "Link libstdc++/libgcc/winpthread statically on MinGW" ON)

if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
    add_compile_options(
        $<$<CONFIG:Release>:-O3>
        $<$<CONFIG:Release>:-DNDEBUG>
        $<$<CONFIG:Release>:-flto=auto>
        $<$<CONFIG:Release>:-funroll-loops>
    )
    add_link_options($<$<CONFIG:Release>:-flto=auto>)
    if(IGRIS_NATIVE_ARCH)
        add_compile_options($<$<CONFIG:Release>:-march=native>)
    endif()
elseif(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    add_compile_options(
        $<$<CONFIG:Release>:-O3>
        $<$<CONFIG:Release>:-DNDEBUG>
        $<$<CONFIG:Release>:-flto>
    )
    add_link_options($<$<CONFIG:Release>:-flto>)
    if(IGRIS_NATIVE_ARCH)
        add_compile_options($<$<CONFIG:Release>:-march=native>)
    endif()
endif()

if(MINGW AND IGRIS_STATIC_MINGW)
    add_link_options(-static -static-libgcc -static-libstdc++)
endif()

add_library(scout_core STATIC
    src/tokenizer.cpp
    src/index.cpp
    src/indexer.cpp
    src/net.cpp
    src/html.cpp
    src/ddg.cpp
    src/media.cpp
    src/browser_engine.cpp
    src/dom.cpp
    src/css.cpp
    src/layout.cpp
    src/display_list.cpp
    src/storage.cpp
    src/graphics.cpp
    src/headless.cpp
    src/mcp.cpp
    src/pm/process.cpp
    src/pm/db.cpp
    src/pm/winget.cpp
    src/pm/deps.cpp
    src/pm/cli.cpp
)
target_include_directories(scout_core PUBLIC src)

find_package(SQLite3 QUIET)
if(SQLite3_FOUND)
    target_link_libraries(scout_core PUBLIC SQLite::SQLite3)
else()
    find_library(SQLITE3_LIB NAMES sqlite3)
    if(SQLITE3_LIB)
        target_link_libraries(scout_core PUBLIC ${SQLITE3_LIB})
    else()
        target_link_libraries(scout_core PUBLIC sqlite3)
    endif()
endif()

if(COMMAND beru_link_dependencies)
    beru_link_dependencies(scout_core)
else()
    find_package(spdlog QUIET)
    if(spdlog_FOUND)
        target_link_libraries(scout_core PUBLIC spdlog::spdlog)
    endif()
endif()

if(WIN32)
    target_link_libraries(scout_core PUBLIC winhttp gdiplus ole32)
endif()

add_executable(igris src/main.cpp src/tui.cpp)
target_link_libraries(igris PRIVATE scout_core)

if(COMMAND beru_link_dependencies)
    beru_link_dependencies(igris)
endif()

add_library(igris_ffi SHARED src/ffi.cpp)
target_compile_definitions(igris_ffi PRIVATE IGRIS_FFI_BUILD)
target_link_libraries(igris_ffi PRIVATE scout_core)
if(WIN32)
    set_target_properties(igris_ffi PROPERTIES PREFIX "")
endif()
if(COMMAND beru_link_dependencies)
    beru_link_dependencies(igris_ffi)
endif()

enable_testing()
add_executable(scout_tests tests/test_main.cpp)
target_link_libraries(scout_tests PRIVATE scout_core)
add_test(NAME scout_tests COMMAND scout_tests)
