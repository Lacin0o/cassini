# Shared WebKit build options (cmake initial-cache file).
# Used via "cmake -C <this-file>" by both the vcpkg portfile and
# scripts/wk_local_build.py.cmd.
set(PORT "Win" CACHE STRING "")
set(CMAKE_C_COMPILER "clang-cl" CACHE STRING "")
set(CMAKE_CXX_COMPILER "clang-cl" CACHE STRING "")
set(CMAKE_NINJA_FORCE_RESPONSE_FILE ON CACHE BOOL "")
set(ENABLE_API_TESTS OFF CACHE BOOL "")
set(ENABLE_EXPERIMENTAL_FEATURES ON CACHE BOOL "")
set(ENABLE_MINIBROWSER ON CACHE BOOL "")
set(USE_SKIA ON CACHE BOOL "")
set(ENABLE_WK_WEB_EXTENSIONS OFF CACHE BOOL "")
set(ENABLE_CONTENT_EXTENSIONS ON CACHE BOOL "")
set(USE_WOFF2 ON CACHE BOOL "")
set(USE_JPEGXL ON CACHE BOOL "")
set(USE_LCMS ON CACHE BOOL "")
# Media Source Extensions, played on Media Foundation's MSE implementation
# (patches/0010). FORCE so that an existing build directory picks it up.
set(ENABLE_MEDIA_SOURCE ON CACHE BOOL "" FORCE)
set(CCACHE_FOUND "NOTFOUND" CACHE FILEPATH "")
# Debug CRT in Debug builds, to match vcpkg's debug libraries. Upstream WebKit
# forces the release CRT unless this is set (see patches/0004).
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL" CACHE STRING "")
