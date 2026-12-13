# Nintendo Switch support (top-level CMakeLists.txt adds this when NINTENDO_SWITCH is set by
# switch/cmake/switch-toolchain.cmake). See README.md here.

# "raylib": the functions the runtime calls, on libnx. Named as the desktop library so the runtime links it unchanged.
add_library(raylib STATIC raylib_nx/raylib_nx.cpp)
target_include_directories(raylib PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/raylib_nx/include")
target_link_libraries(raylib PUBLIC nx)

# star-loader.nro: runs STAR builds sent over the network (loader/star_loader.cpp, README.md "Remote test runs").
add_executable(star-loader loader/star_loader.cpp)
target_link_libraries(star-loader PRIVATE nx m)
set_target_properties(star-loader PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
add_custom_command(TARGET star-loader POST_BUILD
    COMMAND "${DEVKITPRO}/tools/bin/nacptool" --create "STAR loader" "STAR" "1.0" "${CMAKE_BINARY_DIR}/bin/star-loader.nacp"
    COMMAND "${DEVKITPRO}/tools/bin/elf2nro" "$<TARGET_FILE:star-loader>" "${CMAKE_BINARY_DIR}/bin/star-loader.nro" "--nacp=${CMAKE_BINARY_DIR}/bin/star-loader.nacp"
    BYPRODUCTS "${CMAKE_BINARY_DIR}/bin/star-loader.nacp" "${CMAKE_BINARY_DIR}/bin/star-loader.nro"
    VERBATIM)
