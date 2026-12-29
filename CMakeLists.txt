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

add_library(igris_core STATIC
    src/net.cpp
    src/pm/process.cpp
    src/pm/db.cpp
    src/pm/winget.cpp
    src/pm/sources.cpp
    src/pm/deps.cpp
    src/pm/safe_bridge.cpp
    src/pm/installer.cpp
    src/pm/env.cpp
    src/pm/profiles.cpp
    src/pm/sys.cpp
    src/pm/toolchains.cpp
    src/pm/image.cpp
    src/pm/media.cpp
    src/pm/mcp.cpp
    src/pm/cli.cpp
)
target_include_directories(igris_core PUBLIC src)

find_package(SQLite3 QUIET)
if(SQLite3_FOUND)
    target_link_libraries(igris_core PUBLIC SQLite::SQLite3)
else()
    find_library(SQLITE3_LIB NAMES sqlite3)
    if(SQLITE3_LIB)
        target_link_libraries(igris_core PUBLIC ${SQLITE3_LIB})
    else()
        target_link_libraries(igris_core PUBLIC sqlite3)
    endif()
endif()

if(COMMAND beru_link_dependencies)
    beru_link_dependencies(igris_core)
else()
    find_package(spdlog QUIET)
    if(spdlog_FOUND)
        target_link_libraries(igris_core PUBLIC spdlog::spdlog)
    endif()
endif()

if(WIN32)
    target_link_libraries(igris_core PUBLIC winhttp advapi32)
else()
    find_package(CURL REQUIRED)
    target_link_libraries(igris_core PUBLIC CURL::libcurl ${CMAKE_DL_LIBS})
endif()

add_executable(igris src/main.cpp)
target_link_libraries(igris PRIVATE igris_core)

if(COMMAND beru_link_dependencies)
    beru_link_dependencies(igris)
endif()

enable_testing()
add_executable(igris_tests tests/test_main.cpp)
target_link_libraries(igris_tests PRIVATE igris_core)
add_test(NAME igris_tests COMMAND igris_tests)
