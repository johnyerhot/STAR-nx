# Nintendo Switch support (top-level CMakeLists.txt adds this when NINTENDO_SWITCH is set by
# switch/cmake/switch-toolchain.cmake). See README.md here.

# "raylib": the functions the runtime calls, on libnx. Named as the desktop library so the runtime links it unchanged.
add_library(raylib STATIC raylib_nx/raylib_nx.cpp)
target_include_directories(raylib PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/raylib_nx/include")
target_link_libraries(raylib PUBLIC nx)
