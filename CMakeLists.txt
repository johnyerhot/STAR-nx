cmake_minimum_required(VERSION 3.21)

# STAR: Shadow Tower Abyss (SLPS-25217, English-patched) native PC port by static recompilation.
# Modelled on God Hand: Rearmed's top-level CMakeLists.txt (upstream\God-Hand-Rearmed, v0.6.9.5 c329b9c).
project(STAR LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# runtime/: GHR's copy of the PS2Recomp runtime (EE/IOP/VU/GS emulation) and recompiler, see runtime/README.md.
option(STAR_BUILD_RECOMP "Build ps2_recomp from runtime/ps2xRecomp" OFF)
set(URBAN_BUILD_RECOMP ${STAR_BUILD_RECOMP}) # runtime/CMakeLists.txt reads these two names
# runtime/ps2xTest: the offline tools, of which STAR uses vu1_recomp (VU1 microcode ahead of time; tools/build.py vu).
option(STAR_BUILD_TOOLS "Build the offline tools in runtime/ps2xTest (vu1_recomp...)" OFF)
set(URBAN_BUILD_TOOLS ${STAR_BUILD_TOOLS})

# In-game ImGui runtime debugger (threads, kernel, IOP/SIF, GS, DMA, memory).
option(STAR_DEBUG_UI "Build the ImGui runtime debugger into STAR.exe" ON)
set(PS2X_ENABLE_DEBUG_UI ${STAR_DEBUG_UI} CACHE BOOL "" FORCE)
# FFmpeg MPEG decoding stays off: the runtime's own IPU decoder (from the Ace Combat 5 recomp) handles PSS movies.
set(PS2X_ENABLE_FFMPEG OFF CACHE BOOL "" FORCE)
# Controllers through SDL3 (XInput, PlayStation, Switch, Steam controllers).
option(STAR_SDL_INPUT "Read controllers through SDL3" ON)
set(PS2X_ENABLE_SDL_INPUT ${STAR_SDL_INPUT} CACHE BOOL "" FORCE)
set(PS2X_ENABLE_AGRESSIVE_LOGS OFF CACHE BOOL "" FORCE)
set(PS2X_ENABLE_SCCACHE OFF CACHE BOOL "" FORCE)

if(NOT MSVC AND CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64|amd64)$")
    add_compile_options(-msse4.1)
endif()

# No build machine's folders in the binaries.
if(MSVC)
    file(TO_NATIVE_PATH "${CMAKE_SOURCE_DIR}/" STAR_SOURCE_PREFIX)
    add_compile_options("/d1trimfile:${STAR_SOURCE_PREFIX}" "/d1trimfile:${CMAKE_SOURCE_DIR}/")
    add_link_options("/PDBALTPATH:%_PDB%")
else()
    add_compile_options("-ffile-prefix-map=${CMAKE_SOURCE_DIR}/=")
endif()

# Nintendo Switch homebrew (devkitA64 + libnx, switch/cmake/switch-toolchain.cmake): SSE through sse2neon, and a
# libnx stand-in for the raylib functions the runtime calls (switch/raylib_nx). No launcher, ImGui debugger or SDL3.
# See switch/README.md.
if(NINTENDO_SWITCH)
    set(PS2X_ENABLE_DEBUG_UI OFF CACHE BOOL "" FORCE)
    set(PS2X_ENABLE_SDL_INPUT OFF CACHE BOOL "" FORCE)
    add_compile_definitions(USE_SSE2NEON PS2X_SWITCH=1)
    include_directories(BEFORE "${CMAKE_SOURCE_DIR}/switch/include/x86-intrinsics")
    add_subdirectory(switch)
    # Frame pointers in the runtime and STAR's own code (not the generated game code): the profiler puts a thread's
    # waits down to the function that waits (switch/prof_switch.cpp). STAR_SWITCH_FP=OFF: none (a
    # register more and no frame records), for play builds; the profile then has no callers.
    option(STAR_SWITCH_FP "Frame pointers in the Switch runtime (profiler callers)" ON)
    if(STAR_SWITCH_FP)
        set(STAR_SWITCH_FRAME_POINTERS -fno-omit-frame-pointer -mno-omit-leaf-frame-pointer)
    else()
        set(STAR_SWITCH_FRAME_POINTERS "")
    endif()
endif()

add_subdirectory(runtime EXCLUDE_FROM_ALL)
add_subdirectory(thirdparty/libmpeg2 EXCLUDE_FROM_ALL) # the intro movies (src/star/native_mpeg.cpp)
add_subdirectory(src)

# PCSX2's GS (hardware renderer: Vulkan or Direct3D 11) as pcsx2gs.dll, loaded at run time and the default renderer
# (PS2X_GS_RENDERER=native keeps the runtime's own GS; it is also the fallback when the DLL is missing). From God Hand:
# Rearmed's thirdparty/ (PCSX2 2954ebe + later GS fixes; thirdparty/README.md), with Shadow Tower Abyss's serial and no
# game fixes (thirdparty/pcsx2-gs/compat/Bridge.cpp).
option(STAR_PCSX2_GS "Build PCSX2's GS (pcsx2gs.dll)" ON)
# Windows: pcsx2gs.dll (Vulkan or D3D11). Linux: libpcsx2gs.so (Vulkan into an X11 window; thirdparty/README.md).
if(STAR_PCSX2_GS AND (WIN32 OR (UNIX AND NOT APPLE)))
    add_subdirectory(thirdparty/pcsx2-gs EXCLUDE_FROM_ALL)
    if(TARGET star) # (not in a first configure, before the game code is recompiled: src/CMakeLists.txt)
        add_dependencies(star pcsx2gs)
        target_link_libraries(star PRIVATE pcsx2gs_api)
    endif()
    target_link_libraries(ps2_runtime PRIVATE pcsx2gs_api)
elseif(NINTENDO_SWITCH AND STAR_PCSX2_GS)
    # Switch: PCSX2's GS linked into STAR.nro (Vulkan on Mesa's NVK; thirdparty/pcsx2-gs/CMakeLists.txt, switch/README.md).
    # The runtime calls its C interface directly (gs_pcsx2_backend.cpp, PS2X_PCSX2GS_STATIC).
    add_subdirectory(thirdparty/pcsx2-gs EXCLUDE_FROM_ALL)
    target_link_libraries(ps2_runtime PRIVATE pcsx2gs) # (private: the game code does not get its include path)
    target_compile_definitions(ps2_runtime PRIVATE PS2X_PCSX2GS_STATIC=1)
endif()
if(NINTENDO_SWITCH AND TARGET star)
    target_include_directories(star PRIVATE "${CMAKE_SOURCE_DIR}/thirdparty/pcsx2-gs/include")
    target_compile_options(star PRIVATE ${STAR_SWITCH_FRAME_POINTERS})
    target_compile_options(ps2_runtime PRIVATE ${STAR_SWITCH_FRAME_POINTERS})
    target_compile_options(ps2_iop PRIVATE ${STAR_SWITCH_FRAME_POINTERS})
endif()
