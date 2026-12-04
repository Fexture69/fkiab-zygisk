cmake_minimum_required(VERSION 3.28)
project(fkiab C CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Debug logging switch, set by build.ps1 (-Release flips it OFF).
# ON  -> FKIAB_DEBUG=1: log macros + flog are live (logcat under the config's
#        tag_native/tag_js + a per-app debug log file named by config's
#        debug_log). The lsplant static lib logs under tag GgPlant too.
# OFF -> every log call site compiles out (no strings, no calls); lsplant
#        gets LOG_DISABLED. There is no runtime log switch in the binary.
option(FKIAB_DEBUG "emit debug logging (logcat + per-app debug log file)" ON)

if(NOT ANDROID_PLATFORM)
    set(ANDROID_PLATFORM android-26)
endif()

# ── Dobby (static, inline hooker for LSPlant) ───────────────────
set(DOBBY_GENERATE_SHARED OFF CACHE INTERNAL "" FORCE)
set(DOBBY_DEBUG OFF CACHE INTERNAL "" FORCE)
add_subdirectory(external/dobby)
if(NOT FKIAB_DEBUG)
    # release: dobby's log backend compiles out (its LOGGING_DISABLE switch;
    # logging.c.o becomes unreferenced and drops out of the link entirely)
    target_compile_definitions(dobby PRIVATE LOGGING_DISABLE)
endif()

# ── LSPlant (static) ────────────────────────────────────────────
set(LSPLANT_BUILD_SHARED OFF CACHE INTERNAL "" FORCE)
add_subdirectory(external/lsplant/lsplant/src/main/jni lsplant_build)
target_compile_definitions(lsplant_static PRIVATE LOG_TAG=\"GgPlant\")
if(NOT FKIAB_DEBUG)
    target_compile_definitions(lsplant_static PRIVATE LOG_DISABLED)
endif()

# ── DexKit Core (static) — NOT linked: its vendored slicer shares the
# ir::/dex::/slicer:: namespaces with lsplant's dex_builder and the weak
# COMDAT ctors collide at link time (wrong-layout ir::DexFile::DexFile got
# picked, corrupting strings_indexes). Runtime uses the AAR's libdexkit.so
# via dlopen + RegisterNatives instead (see jni/java_bridge.cpp). ──────────
# set(EXECUTABLE_TEST OFF CACHE INTERNAL "" FORCE)
# add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/../DexKit-2.3.0/Core dexkit_build)

# ── xDL (static) ────────────────────────────────────────────────
set(XDL_CPP ${CMAKE_CURRENT_SOURCE_DIR}/external/xdl/xdl/src/main/cpp)
add_library(xdl STATIC
    ${XDL_CPP}/xdl.c
    ${XDL_CPP}/xdl_iterate.c
    ${XDL_CPP}/xdl_linker.c
    ${XDL_CPP}/xdl_lzma.c
    ${XDL_CPP}/xdl_util.c
)
target_include_directories(xdl PUBLIC ${XDL_CPP}/include)
target_link_libraries(xdl log dl)

# ── Our module ──────────────────────────────────────────────────
# frida-gum gumjs devkit (built by tools/build-frida-gum-devkit.sh; overridable
# via -DGUM_DEVKIT=... which build.ps1 passes when -GumDir/FRIDA_GUM_DEVKIT used)
set(GUM_DEVKIT "${CMAKE_CURRENT_SOURCE_DIR}/out/frida-gum-built" CACHE PATH "frida-gum gumjs devkit directory")

add_library(fkiab SHARED
    ${CMAKE_CURRENT_SOURCE_DIR}/jni/main.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/jni/atexit.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/jni/util.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/jni/config.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/jni/project_paths.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/jni/remapper.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/jni/inject.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/jni/child_gating.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/jni/gum_runner.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/jni/java_bridge.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/jni/billing.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/jni/js_api.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/jni/lsplant_init.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/jni/maps_hide.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/jni/sysapp.cpp
)

if(FKIAB_DEBUG)
    target_compile_definitions(fkiab PRIVATE FKIAB_DEBUG=1)
endif()

target_include_directories(fkiab PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/jni
    ${CMAKE_CURRENT_SOURCE_DIR}/jni/include
    ${GUM_DEVKIT}
    ${GUM_DEVKIT}/stub-include
    ${XDL_CPP}/include
    ${CMAKE_CURRENT_SOURCE_DIR}/external/lsplant/lsplant/src/main/jni/include
    ${CMAKE_CURRENT_SOURCE_DIR}/external/dobby/include
)

target_compile_options(fkiab PRIVATE
    -fPIC -O2 -fno-exceptions -fno-rtti
    -ffunction-sections -fdata-sections -fvisibility=hidden
    -Wall -Wno-deprecated-declarations -Wno-nontrivial-memcall
)

target_link_libraries(fkiab PRIVATE
    lsplant_static
    dobby
    xdl
    log dl
    -static-libstdc++
    -Wl,--gc-sections
    -Wl,--exclude-libs,ALL
    ${GUM_DEVKIT}/libfrida-gumjs.a
)
