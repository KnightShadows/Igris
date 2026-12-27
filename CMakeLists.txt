cmake_minimum_required(VERSION 3.20)
project(igris LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    add_compile_options(
        $<$<CONFIG:Release>:-O3>
        $<$<CONFIG:Release>:-march=native>
        $<$<CONFIG:Release>:-DNDEBUG>
        $<$<CONFIG:Release>:-flto=auto>
        $<$<CONFIG:Release>:-funroll-loops>
    )
    add_link_options($<$<CONFIG:Release>:-flto=auto>)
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
)
target_include_directories(scout_core PUBLIC src)

if(WIN32)
    target_link_libraries(scout_core PUBLIC winhttp gdiplus ole32)
endif()

add_executable(igris src/main.cpp src/tui.cpp)
target_link_libraries(igris PRIVATE scout_core)

if(COMMAND beru_link_dependencies)
    beru_link_dependencies(igris)
endif()

enable_testing()
add_executable(scout_tests tests/test_main.cpp)
target_link_libraries(scout_tests PRIVATE scout_core)
add_test(NAME scout_tests COMMAND scout_tests)
