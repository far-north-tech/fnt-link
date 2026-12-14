# fnt-link device library. Use it from a firmware project with add_subdirectory(path/to/fnt-link/c) and link
# fnt_link. Sizes are set with the cache variables below (or -D on the compiler command line).
cmake_minimum_required(VERSION 3.20)

file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/VERSION" FNT_LINK_VERSION LIMIT_COUNT 1)
project(fnt_link VERSION ${FNT_LINK_VERSION} LANGUAGES C)

set(FNT_LINK_MAX_PACKET 512 CACHE STRING "Largest packet the device receives or sends (64 to 1024)")
set(FNT_LINK_MAX_RESPONSE "" CACHE STRING "Largest response sent (140 to 1024; empty: FNT_LINK_MAX_PACKET, at least 256)")
set(FNT_LINK_MAX_WRITE_SIZE 256 CACHE STRING "Largest storage write block")
set(FNT_LINK_MAX_UPDATE_HEADER 64 CACHE STRING "Largest update_header")
option(FNT_LINK_SHA256_EXTERNAL "Supply fnt_link_sha256_* yourself (for example with a hardware accelerator)" OFF)

# Host tests, the simulator and fuzz targets: built when this is the top-level project. Their options come before the
# library, so that it is built with the same sanitizers and instrumentation.
if(PROJECT_IS_TOP_LEVEL)
    option(FNT_LINK_WERROR "Treat warnings as errors" ON)
    option(FNT_LINK_SANITIZE "Build with AddressSanitizer and UndefinedBehaviorSanitizer" ON)
    option(FNT_LINK_COVERAGE "Build with coverage instrumentation" OFF)
    option(FNT_LINK_FUZZ "Build the libFuzzer targets (Clang)" OFF)

    if(FNT_LINK_SANITIZE)
        add_compile_options(-fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer)
        add_link_options(-fsanitize=address,undefined)
    endif()
    if(FNT_LINK_FUZZ)
        add_compile_options(-fsanitize=fuzzer-no-link)
    endif()
    if(FNT_LINK_COVERAGE)
        add_compile_options(--coverage -O0)
        add_link_options(--coverage)
    endif()
endif()

add_library(fnt_link STATIC
    src/crc32.c
    src/sha256.c
    src/frame.c
    src/packet.c
    src/device.c
    src/mux.c
)
target_include_directories(fnt_link PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_compile_features(fnt_link PUBLIC c_std_11)
target_compile_definitions(fnt_link PUBLIC
    FNT_LINK_MAX_PACKET=${FNT_LINK_MAX_PACKET}u
    FNT_LINK_MAX_WRITE_SIZE=${FNT_LINK_MAX_WRITE_SIZE}u
    FNT_LINK_MAX_UPDATE_HEADER=${FNT_LINK_MAX_UPDATE_HEADER}u
    $<$<BOOL:${FNT_LINK_MAX_RESPONSE}>:FNT_LINK_MAX_RESPONSE=${FNT_LINK_MAX_RESPONSE}u>
    $<$<BOOL:${FNT_LINK_SHA256_EXTERNAL}>:FNT_LINK_SHA256_EXTERNAL>
)
if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(fnt_link PRIVATE -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wcast-qual)
endif()
if(PROJECT_IS_TOP_LEVEL AND FNT_LINK_WERROR)
    target_compile_options(fnt_link PRIVATE -Werror)
endif()

if(PROJECT_IS_TOP_LEVEL)
    enable_testing()
    add_subdirectory(tests)
    add_subdirectory(sim)
    if(FNT_LINK_FUZZ)
        add_subdirectory(fuzz)
    endif()
endif()
