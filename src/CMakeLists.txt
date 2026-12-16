# STAR.exe: src/ (the Shadow Tower layer) + the recompiled game code (generated/) + the runtime.
# The game-code settings are GHR's (src/CMakeLists.txt there), tuned on ~10k-file generated trees.

set(STAR_GENERATED_DIR "${CMAKE_SOURCE_DIR}/generated" CACHE PATH "The recompiled game code (tools/build.py generate)")
if(NOT EXISTS "${STAR_GENERATED_DIR}/register_functions.cpp")
    # A first build from scratch: the recompiler has to be built before there is any recompiled code, so this is not
    # an error. Only the tools are configured; tools/build.py generate configures again once the code is there.
    message(STATUS "STAR: no recompiled game code in ${STAR_GENERATED_DIR} yet: only the tools are configured "
                   "(run 'python -I tools/build.py generate').")
    return()
endif()
set(STAR_RUNTIME_INCLUDE "${CMAKE_SOURCE_DIR}/runtime/ps2xRuntime/include")
file(GLOB STAR_GENERATED_SOURCES CONFIGURE_DEPENDS "${STAR_GENERATED_DIR}/*.cpp")

# /d2OptimizeHugeFunctions forces full optimization of functions MSVC would otherwise skip; one huge function can take
# 40+ minutes with it (Urban Reign). Files above the threshold keep MSVC's default handling, two at a time (memory).
set(STAR_HUGE_SOURCE_BYTES 900000 CACHE STRING "Generated files larger than this skip /d2OptimizeHugeFunctions")
set(STAR_HUGE_SOURCES "")
foreach(source IN LISTS STAR_GENERATED_SOURCES)
    file(SIZE "${source}" sourceBytes)
    if(sourceBytes GREATER STAR_HUGE_SOURCE_BYTES AND NOT source MATCHES "register_functions\\.cpp$")
        list(APPEND STAR_HUGE_SOURCES "${source}")
    endif()
endforeach()
if(STAR_HUGE_SOURCES)
    list(REMOVE_ITEM STAR_GENERATED_SOURCES ${STAR_HUGE_SOURCES})
endif()
list(LENGTH STAR_HUGE_SOURCES STAR_HUGE_COUNT)
message(STATUS "STAR: ${STAR_HUGE_COUNT} generated files over ${STAR_HUGE_SOURCE_BYTES} bytes go to star_game_code_huge")

set(STAR_HUGE_STUB "${CMAKE_CURRENT_BINARY_DIR}/star_generated/huge_stub.cpp")
file(WRITE "${STAR_HUGE_STUB}.tmp" "// Keeps star_game_code_huge non-empty.\nnamespace star { int hugeStub() { return 0; } }\n")
file(COPY_FILE "${STAR_HUGE_STUB}.tmp" "${STAR_HUGE_STUB}" ONLY_IF_DIFFERENT)
add_library(star_game_code_huge STATIC ${STAR_HUGE_SOURCES} "${STAR_HUGE_STUB}")
target_include_directories(star_game_code_huge PUBLIC "${STAR_GENERATED_DIR}")
target_link_libraries(star_game_code_huge PUBLIC ps2_runtime)
set_property(GLOBAL APPEND PROPERTY JOB_POOLS star_huge=2)
set_property(TARGET star_game_code_huge PROPERTY JOB_POOL_COMPILE star_huge)

add_library(star_game_code STATIC ${STAR_GENERATED_SOURCES})
target_link_libraries(star_game_code PUBLIC star_game_code_huge)
target_include_directories(star_game_code PUBLIC "${STAR_GENERATED_DIR}")
target_link_libraries(star_game_code PUBLIC ps2_runtime)
set_target_properties(star_game_code PROPERTIES UNITY_BUILD OFF)
target_precompile_headers(star_game_code PRIVATE
    "${STAR_RUNTIME_INCLUDE}/ps2_runtime_macros.h"
    "${STAR_RUNTIME_INCLUDE}/ps2_runtime.h"
    "${STAR_GENERATED_DIR}/ps2_recompiled_functions.h"
    "${STAR_GENERATED_DIR}/ps2_recompiled_stubs.h"
    "${STAR_RUNTIME_INCLUDE}/ps2_syscalls.h"
    "${STAR_RUNTIME_INCLUDE}/ps2_stubs.h"
)
if(MSVC)
    target_compile_options(star_game_code_huge PRIVATE /bigobj /fp:precise /GS- /W0)
    # No /GL over the generated code, ever (link time and memory blow up).
    target_compile_options(star_game_code PRIVATE /bigobj /fp:precise /GS- /d2OptimizeHugeFunctions /W0 /MP $<$<CONFIG:RelWithDebInfo>:/Ob2>)
    # The function table's initializer runs once at start-up: no optimizer, no precompiled header.
    set_source_files_properties("${STAR_GENERATED_DIR}/register_functions.cpp" PROPERTIES
        COMPILE_OPTIONS "/Od" SKIP_PRECOMPILE_HEADERS ON)
else()
    # GCC / Clang (Linux): the generated code puns guest memory between types, so no strict aliasing; no FMA
    # contraction (each guest float operation rounds on its own, as /fp:precise keeps it on Windows); its warnings
    # are the recompiler's, as /W0 says on Windows. No debug information (-g0, after RelWithDebInfo's -g): with it the
    # game code's DWARF came to 28 GB, past the 4 GB that 32-bit DWARF offsets reach, and bin/STAR failed to link
    # ("relocation truncated to fit: R_X86_64_32 against .debug_info"). STAR's own code and the runtime keep theirs.
    target_compile_options(star_game_code_huge PRIVATE -w -fno-strict-aliasing -ffp-contract=off -g0)
    target_compile_options(star_game_code PRIVATE -w -fno-strict-aliasing -ffp-contract=off -g0)
    set_source_files_properties("${STAR_GENERATED_DIR}/register_functions.cpp" PROPERTIES
        COMPILE_OPTIONS "-O0" SKIP_PRECOMPILE_HEADERS ON)
endif()

add_executable(star main.cpp star/sha256.cpp star/host_sampler.cpp star/game_fixes.cpp star/native_mpeg.cpp star/native_vu0.cpp star/window_watch.cpp star/frame_double.cpp star/settings_menu.cpp star/debug_menu.cpp star/shadow_volumes.cpp star/options.cpp star/bindings.cpp star/pad_map.cpp star/play_log.cpp star/wide_hud.cpp)
set_target_properties(star PROPERTIES OUTPUT_NAME STAR RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
target_link_libraries(star PRIVATE star_game_code ps2_runtime libmpeg2)
if(WIN32)
    # The program's icon and name for Windows (star/star.rc.in), with the version out of star/play_log.h.
    file(STRINGS star/play_log.h STAR_VERSION REGEX "kVersion = \"[0-9.]+\"")
    string(REGEX REPLACE ".*\"([0-9.]+)\".*" "\\1" STAR_VERSION "${STAR_VERSION}")
    if(NOT STAR_VERSION MATCHES "^[0-9]+\\.[0-9]+\\.[0-9]+$")
        message(FATAL_ERROR "STAR: no version like 1.2.3 found in src/star/play_log.h (\"${STAR_VERSION}\")")
    endif()
    string(REPLACE "." "," STAR_VERSION_COMMAS "${STAR_VERSION}.0")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/star/play_log.h")
    configure_file(star/star.rc.in "${CMAKE_CURRENT_BINARY_DIR}/star.rc" @ONLY)
    target_sources(star PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/star.rc")
    set_source_files_properties("${CMAKE_CURRENT_BINARY_DIR}/star.rc" PROPERTIES
        OBJECT_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/star/star.ico")
endif()
# The launcher (star/launcher.cpp): ImGui on the game's raylib window, as the runtime's F12 debugger (PS2X_ENABLE_DEBUG_UI).
if(TARGET rlImGui)
    target_sources(star PRIVATE star/launcher.cpp star/launcher_win32.cpp)
    target_link_libraries(star PRIVATE rlImGui)
    # The launcher's update (star/update.cpp): WinHTTP for the one request, and inflate (tinfl) from the miniz that
    # the runtime's libchdr brings along, to unpack the release zip.
    target_sources(star PRIVATE star/update.cpp star/update_win32.cpp)
    target_link_libraries(star PRIVATE miniz)
    target_include_directories(star PRIVATE "$<TARGET_PROPERTY:miniz,SOURCE_DIR>")
    if(WIN32)
        target_link_libraries(star PRIVATE winhttp shell32)
    endif()
    target_compile_definitions(star PRIVATE STAR_HAS_LAUNCHER=1)
endif()
target_include_directories(star PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}" "${CMAKE_SOURCE_DIR}/runtime/ps2xRuntime/src/lib")

if(PS2X_ENABLE_DEBUG_UI)
    target_sources(star PRIVATE "${CMAKE_SOURCE_DIR}/runtime/ps2xRuntime/src/lib/ps2_debug_panel.cpp")
    target_link_libraries(star PRIVATE rlImGui imgui)
    target_compile_definitions(star PRIVATE PS2X_ENABLE_DEBUG_UI=1)
endif()

if(MSVC)
    target_compile_options(star PRIVATE /fp:precise /W3 /utf-8)
    target_compile_definitions(star PRIVATE _CRT_SECURE_NO_WARNINGS)
    # /FORCE:MULTIPLE: WinAPI vs raylib CloseWindow clash. Large stack: deep guest call chains run on the host stack.
    # /LTCG: ps2_runtime is compiled with /GL in release mode (runtime/ps2xRuntime/cmake/ReleaseMode.cmake).
    target_link_options(star PRIVATE /FORCE:MULTIPLE /STACK:16777216 $<$<CONFIG:RelWithDebInfo>:/LTCG>)
    # No console window behind the game (as the runtime's own runner): the program writes its log itself
    # (star/play_log.cpp). A test's or a script's "STAR.exe > file" works as before.
    target_link_options(star PRIVATE $<$<OR:$<CONFIG:Release>,$<CONFIG:RelWithDebInfo>>:/SUBSYSTEM:WINDOWS>
                                     $<$<OR:$<CONFIG:Release>,$<CONFIG:RelWithDebInfo>>:/ENTRY:mainCRTStartup>)
    target_link_libraries(star PRIVATE dbghelp winmm)
elseif(UNIX AND NOT APPLE)
    # Linux: the libraries STAR ships (libSDL3.so.0, libpcsx2gs.so, libshaderc_shared.so.1) sit next to it, and
    # $ORIGIN finds them wherever the folder is moved. The program is plain "STAR" (OUTPUT_NAME above).
    target_compile_options(star PRIVATE -fno-strict-aliasing)
    target_link_libraries(star PRIVATE ${CMAKE_DL_LIBS})
    # GNU ld reads each static library once, in order: nothing in STAR's own code names the generated function table,
    # so register_functions.o (and with it the game code) would be dropped before ps2_runtime asks for the table.
    # MSVC's linker goes back for it; here the table is asked for up front.
    target_link_options(star PRIVATE "LINKER:--undefined=g_ps2RecompiledFunctionTable")
    set_target_properties(star PROPERTIES BUILD_WITH_INSTALL_RPATH ON INSTALL_RPATH "\$ORIGIN")
elseif(NINTENDO_SWITCH)
    # The Switch (switch/README.md): one static executable, turned into STAR.nro below. The function
    # table is asked for up front for the same reason as on Linux.
    target_compile_options(star PRIVATE -fno-strict-aliasing)
    target_link_options(star PRIVATE "LINKER:--undefined=g_ps2RecompiledFunctionTable")
    target_sources(star PRIVATE "${CMAKE_SOURCE_DIR}/switch/star_switch.cpp" "${CMAKE_SOURCE_DIR}/switch/prof_switch.cpp")
    target_link_options(star PRIVATE "LINKER:--wrap=__syscall_thread_create" "LINKER:--wrap=tmemWaitForPermission" "LINKER:--wrap=svcSendSyncRequest" "LINKER:--wrap=tmemClose")
    target_link_libraries(star PRIVATE nx m)
    # STAR.nro next to the executable (build-switch/bin): the homebrew menu's name, author, version and icon
    # (switch/icon.jpg, 256x256, drawn by switch/make_icon.py).
    add_custom_command(TARGET star POST_BUILD
        COMMAND "${DEVKITPRO}/tools/bin/nacptool" --create "STAR-NX: Shadow Tower Abyss" "STAR-NX" "0.9.4" "${CMAKE_BINARY_DIR}/bin/STAR.nacp"
        COMMAND "${DEVKITPRO}/tools/bin/elf2nro" "$<TARGET_FILE:star>" "${CMAKE_BINARY_DIR}/bin/STAR.nro" "--nacp=${CMAKE_BINARY_DIR}/bin/STAR.nacp"
                "--icon=${CMAKE_SOURCE_DIR}/switch/icon.jpg"
        # prof_syms.txt: the functions' addresses and names, for the profiler on the Switch (switch/prof_switch.cpp)
        COMMAND sh "${CMAKE_SOURCE_DIR}/switch/make_prof_syms.sh" "${DEVKITPRO}/devkitA64/bin/aarch64-none-elf-nm" "$<TARGET_FILE:star>" "${CMAKE_BINARY_DIR}/bin/prof_syms.txt"
        BYPRODUCTS "${CMAKE_BINARY_DIR}/bin/STAR.nacp" "${CMAKE_BINARY_DIR}/bin/STAR.nro" "${CMAKE_BINARY_DIR}/bin/prof_syms.txt"
        COMMENT "STAR.nro"
        VERBATIM)
endif()

# VU1 microcode compiled ahead of time (tools/build.py vu: the uploads captured with PS2X_VU1_CAPTURE and found in the
# program, through vu1_recomp, into generated/vu1). Code not compiled stays interpreted (slow: the first in-game runs
# were at a third of full speed, the VU1 thread all in the interpreter). As GHR's src/CMakeLists.txt.
file(GLOB STAR_VU1_SOURCES CONFIGURE_DEPENDS "${STAR_GENERATED_DIR}/vu1/*.cpp")
if(STAR_VU1_SOURCES)
    add_library(star_vu1_code STATIC ${STAR_VU1_SOURCES})
    target_include_directories(star_vu1_code PRIVATE "${CMAKE_SOURCE_DIR}/runtime/ps2xRuntime/src/lib/vu")
    target_link_libraries(star_vu1_code PUBLIC ps2_runtime)
    target_link_libraries(star PRIVATE star_vu1_code)
    target_compile_definitions(star PRIVATE STAR_HAS_VU1_PROGRAMS=1)
    if(MSVC)
        target_compile_options(star_vu1_code PRIVATE /bigobj /fp:precise /W0 /MP /d2OptimizeHugeFunctions $<$<CONFIG:RelWithDebInfo>:/Ob2>)
    else()
        target_compile_options(star_vu1_code PRIVATE -w -fno-strict-aliasing -ffp-contract=off -g0)
    endif()
    if(NINTENDO_SWITCH)
        # -O3, and line tables for the Switch profiler's instruction samples (switch/prof_switch.cpp, STAR_PROF_PCS)
        target_compile_options(star_vu1_code PRIVATE -O3 -g1)
    endif()
endif()

# A build on the stand-in game code (tools/linux/stub_game_code.py) says so next to the program; a real build removes
# the note a stub build left.
set(STAR_STUB_NOTE "${CMAKE_BINARY_DIR}/bin/STUB-GAME-CODE.txt")
if(EXISTS "${STAR_GENERATED_DIR}/STAR_STUB")
    message(STATUS "STAR: building on the STAND-IN game code (${STAR_GENERATED_DIR}); this STAR cannot play the game")
    file(WRITE "${STAR_STUB_NOTE}" "Built on the stand-in game code (tools/linux/stub_game_code.py): not a playable build.\n")
else()
    file(REMOVE "${STAR_STUB_NOTE}")
endif()

# SDL3.dll next to STAR.exe (controllers); libSDL3.so.0 next to STAR on Linux.
if(TARGET SDL3::SDL3-shared)
    add_custom_command(TARGET star POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:SDL3::SDL3-shared> $<TARGET_FILE_DIR:star>)
endif()
