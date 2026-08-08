cmake_minimum_required(VERSION 3.22.1)

project(omim C CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_C_STANDARD 17)
# Our code does not rely on gnu extensions.
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_C_EXTENSIONS OFF)

set(CMAKE_C_VISIBILITY_PRESET hidden)
set(CMAKE_CXX_VISIBILITY_PRESET hidden)
set(CMAKE_VISIBILITY_INLINES_HIDDEN ON)

set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# Fixes warning ld: warning: ignoring duplicate libraries on Mac and Windows.
if (POLICY CMP0156)
  cmake_policy(SET CMP0156 NEW)
endif()

set(OMIM_ROOT ${CMAKE_SOURCE_DIR})
set(CMAKE_MODULE_PATH ${CMAKE_MODULE_PATH} "${OMIM_ROOT}/cmake")

set(CMAKE_POSITION_INDEPENDENT_CODE ON)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})

include(OmimPlatform)
include(OmimOptions)
include(OmimConfig)
include(OmimHelpers)
include(OmimTesting)

if (PLATFORM_WEB)
  # Qt's own wasmTarget interface (QtWasmHelpers.cmake) applies -pthread only to targets
  # that link Qt -- but a pthread/shared-memory WASM binary requires EVERY object file
  # compiled with matching atomics/bulk-memory support, including leaf C/C++ 3rd-party
  # libraries (BLAKE3, freetype, libtess2, ...) that never link Qt at all. Apply globally.
  add_compile_options(-pthread)
  # Native WASM exception handling, not the legacy JS-emulated (SjLj-style) mechanism
  # behind -sNO_DISABLE_EXCEPTION_CATCHING: confirmed empirically that catch(RootException
  # const&) -- exactly matching Reader::OpenException's real declared hierarchy -- does not
  # trigger under the legacy mechanism, even though the C++ code is unquestionably correct
  # (same catch clause used identically on every other platform). -fwasm-exceptions is
  # Emscripten's modern, recommended replacement and needs to be a compile flag on every
  # translation unit (not link-only) to emit correct exception tables.
  # Tried native WASM exceptions (-fwasm-exceptions + -sSUPPORT_LONGJMP=wasm) to fix a
  # catch-by-base-class mismatch under this flag (see #10/#11) -- turned out non-viable:
  # Qt's official prebuilt wasm_multithread binaries (libQt6Core.a, bundled libpng, etc.)
  # were themselves compiled with the legacy JS/SjLj exception model, and mixing exception
  # ABIs at link time is impossible (undefined emscripten_longjmp/__resumeException).
  # We can't recompile Qt's distribution, so we're stuck with the legacy mechanism here.
  add_compile_options(-fexceptions)
  # Qt only requests MAX_WEBGL_VERSION=2, which leaves Emscripten to pick its default GL
  # library variant -- a proc-address-resolution one that doesn't export glMapBufferRange/
  # glDebugMessageCallback/etc as direct symbols, which is what drape's GLFunctions calls
  # by name. FULL_ES3 selects the variant that links them directly.
  # --bind (embind) is needed for Qt6Gui's qlocalfileapi.cpp (File System Access API JS
  # interop, used by native file dialogs) -- Qt doesn't add this flag itself.
  # NO_DISABLE_EXCEPTION_CATCHING: exceptions ARE thrown and reach the top level correctly
  # (confirmed empirically -- readable message, correct stack trace), but do not appear to
  # be caught by an exact-type catch(RootException const&) matching the thrown type's real
  # declared hierarchy. Root cause not yet identified -- tracked as a follow-up, not a
  # speculative fix chased through further expensive full rebuilds here.
  add_link_options(-sFULL_ES3=1 --bind -sNO_DISABLE_EXCEPTION_CATCHING -sEXPORTED_RUNTIME_METHODS=FS)
endif()

if (APPLE AND NOT ("${CMAKE_SYSTEM_NAME}" STREQUAL Android))
  # OBJC/OBJCXX are needed to skip m/mm files in Unity builds.
  # https://gitlab.kitware.com/cmake/cmake/-/issues/21963
  enable_language(OBJC)
  set(CMAKE_OBJC_EXTENSIONS OFF)
  set(CMAKE_OBJC_STANDARD 23)
  set(CMAKE_OBJC_FLAGS -fobjc-arc)
  set(CMAKE_OBJC_VISIBILITY_PRESET hidden)
  enable_language(OBJCXX)
  set(CMAKE_OBJCXX_EXTENSIONS OFF)
  set(CMAKE_OBJCXX_STANDARD 23)
  set(CMAKE_OBJCXX_FLAGS -fobjc-arc)
  set(CMAKE_OBJCXX_VISIBILITY_PRESET hidden)
endif()

message(STATUS "Using compiler ${CMAKE_CXX_COMPILER_ID} ${CMAKE_CXX_COMPILER_VERSION}")

if (CMAKE_UNITY_BUILD)
  message(STATUS "Using Unity Build with batch ${CMAKE_UNITY_BUILD_BATCH_SIZE}, use -DCMAKE_UNITY_BUILD=OFF to disable it.")
endif()

if (USE_CCACHE)
  find_program(CCACHE_PROGRAM ccache HINTS /usr/local/bin/)
  if (CCACHE_PROGRAM)
    message(STATUS "Using ccache, use -DUSE_CCACHE=OFF to disable it.")
    set_property(GLOBAL PROPERTY RULE_LAUNCH_COMPILE "${CCACHE_PROGRAM}")
    set_property(GLOBAL PROPERTY RULE_LAUNCH_LINK "${CCACHE_PROGRAM}")
    set(CMAKE_C_COMPILER_LAUNCHER   "${CCACHE_PROGRAM}")
    set(CMAKE_CXX_COMPILER_LAUNCHER "${CCACHE_PROGRAM}")
  endif()
endif()

if(${PLATFORM_MAC})
  set(XCODE_ATTRIBUTE_CLANG_ENABLE_OBJC_ARC YES)
endif()

# Global compile options for all configurations.
if (MSVC)
  add_compile_options(/utf-8)
  add_link_options(/INCREMENTAL:NO)
else()
  add_compile_options(-ffast-math $<$<CXX_COMPILER_ID:GNU>:-Wno-psabi>)
endif()

if (PLATFORM_WIN)
  add_definitions(
    -DWIN32_LEAN_AND_MEAN
    -DNOMINMAX
  )
endif()

# Built-in CMake configurations: Debug, Release, RelWithDebInfo, MinSizeRel.
# Use generator expressions so this also works with multi-config generators
# (Xcode, Visual Studio, Ninja Multi-Config) where CMAKE_BUILD_TYPE is empty
# at configure time and the active config is only known per-build.
add_compile_definitions(
  $<$<CONFIG:Debug>:DEBUG>
  $<$<OR:$<CONFIG:Release>,$<CONFIG:RelWithDebInfo>,$<CONFIG:MinSizeRel>>:RELEASE>
)
if (NOT MSVC)
  add_compile_options(
    $<$<CONFIG:Debug>:-fno-omit-frame-pointer>
    $<$<OR:$<CONFIG:Release>,$<CONFIG:RelWithDebInfo>,$<CONFIG:MinSizeRel>>:-O3>
  )
endif()

# For single-config generators we can still validate CMAKE_BUILD_TYPE early.
get_property(_is_multi_config GLOBAL PROPERTY GENERATOR_IS_MULTI_CONFIG)
if (NOT _is_multi_config)
  if (NOT CMAKE_BUILD_TYPE STREQUAL "Debug" AND NOT CMAKE_BUILD_TYPE MATCHES "Rel")
    message(FATAL_ERROR "Unknown build type: " ${CMAKE_BUILD_TYPE})
  endif()
  message(STATUS "Build type: " ${CMAKE_BUILD_TYPE})
else()
  message(STATUS "Multi-config generator: build type selected per-build (Debug/Release/RelWithDebInfo/MinSizeRel)")
endif()

if (PLATFORM_LINUX OR PLATFORM_ANDROID)
  find_program(LLD_FOUND ld.lld)
  if (LLD_FOUND)
    message(STATUS "Using ld.lld linker")
    set(CMAKE_EXE_LINKER_FLAGS "-fuse-ld=lld")
  else()
    find_program(GOLD_FOUND ld.gold)
    if (GOLD_FOUND)
      message(STATUS "Using ld.gold")
      set(CMAKE_EXE_LINKER_FLAGS "-fuse-ld=gold")
    endif()
  endif()
endif()

if (NOT PYTHON_VERSION)
  # FDroid build server has 3.5.3 Python installed.
  set(PYTHON_VERSION 3.5)
endif()

# End of setting environment variables

find_package(Threads REQUIRED)

# Scripts

if (NOT PLATFORM_IPHONE AND NOT PLATFORM_ANDROID)
  list(APPEND qt_components Core Network)
  if (NOT SKIP_QT_GUI OR BUILD_TESTING)
    list(APPEND qt_components Widgets)
  endif()
  if (NOT SKIP_QT_GUI)
    list(APPEND qt_components Gui Xml Svg OpenGL OpenGLWidgets)
  endif()
  # PATHS are hard-coded hints where to look for qt6 in addition to other places.
  find_package(Qt6 COMPONENTS REQUIRED ${qt_components} OPTIONAL_COMPONENTS Positioning PATHS $ENV{QT_PATH} /opt/homebrew/opt/qt@6 /usr/local/opt/qt@6 /usr/lib/x86_64-linux-gnu/qt6)

  set(MINIMUM_REQUIRED_QT_VERSION 6.4.0)
  if (Qt6Widgets_VERSION VERSION_LESS ${MINIMUM_REQUIRED_QT_VERSION})
    message(FATAL_ERROR "Unsupported Qt version: ${Qt6Widgets_VERSION}, the minimum required is ${MINIMUM_REQUIRED_QT_VERSION}")
  else()
    message(STATUS "Found Qt version: ${Qt6Widgets_VERSION}")
  endif()

  if (PLATFORM_LINUX AND Qt6_DIR MATCHES "/\\.?linuxbrew/")
    message(WARNING
      "Qt6 was found under Homebrew (Linuxbrew) at ${Qt6_DIR}.\n"
      "Linuxbrew's Qt6 libraries embed a DT_RPATH that forces Linuxbrew's bundled "
      "Mesa libGL.so.1 to be loaded at runtime, bypassing the system libglvnd dispatcher. "
      "On systems with the NVIDIA proprietary driver this silently falls back to software "
      "rendering (llvmpipe) and then crashes in qtoglcontextfactory.cpp when creating "
      "an offscreen GL surface.\n"
      "Recommended: install Qt6 from your distribution "
      "(e.g. 'apt install qt6-base-dev qt6-positioning-dev', "
      "'dnf install qt6-qtbase-devel qt6-qtpositioning-devel') and reconfigure.\n"
      "Workaround: run the binary with LD_PRELOAD pointing at the system libGL, e.g. "
      "LD_PRELOAD=/usr/lib/x86_64-linux-gnu/libGL.so.1 (Debian/Ubuntu) or "
      "LD_PRELOAD=/usr/lib64/libGL.so.1 (Fedora/RHEL).")
  endif()
endif()

# To allow #include "base/file_name.hpp" in all sources.
include_directories("${CMAKE_HOME_DIRECTORY}" "${CMAKE_HOME_DIRECTORY}/libs" "${CMAKE_HOME_DIRECTORY}/tools")

if (USE_PCH)
  message(STATUS "Precompiled headers are ON")
  set(OMIM_PCH_TARGET_NAME "omim_pch")
  add_precompiled_headers(
    ${OMIM_ROOT}/precompiled_headers.hpp
    ${OMIM_PCH_TARGET_NAME}
  )
endif()

if (WITH_SYSTEM_PROVIDED_3PARTY)
  # Should be on the root level, not in 3party, so tests can get these dependencies.
  find_package(ICU COMPONENTS uc i18n data REQUIRED)
  find_package(Freetype REQUIRED)
  find_package(harfbuzz REQUIRED)

  set(GFLAGS_USE_TARGET_NAMESPACE ON)
  find_package(gflags REQUIRED)

  find_package(expat CONFIG REQUIRED)

  find_package(pugixml REQUIRED)
  find_package(utf8cpp REQUIRED)
  find_package(Boost REQUIRED)
  if (BUILD_TESTING)
    find_package(GTest REQUIRED)
  endif()

  # Otherwise zlib-ng is built from 3party/zlib-ng (see 3party/CMakeLists.txt) as
  # a drop-in replacement -- system zlib is not available out of the box on Windows.
  find_package(ZLIB REQUIRED)
endif()

# Include 3party dependencies.
add_subdirectory(3party)

# Not needed for the usual build process, but it fixes QtCreator editor,
# that doesn't see gflags/gflags.h in binary dir (gflags has tricky cmake configuration).
if (PLATFORM_DESKTOP AND NOT WITH_SYSTEM_PROVIDED_3PARTY)
  include_directories("${PROJECT_BINARY_DIR}/3party/gflags/include")
endif()

# Used in qt/ and shaders/
find_package(Python3 REQUIRED COMPONENTS Interpreter)

add_subdirectory(libs)

if (PLATFORM_DESKTOP AND NOT PLATFORM_WEB)
  # dev_sandbox (needs GLFW/X11 native windowing) and tools/ (openlr, poly_borders,
  # track_analyzing -- plain add_subdirectory calls not gated by SKIP_TOOLS) are native
  # CLI/dev tooling with no browser equivalent and nothing in qt/ depends on them.
  add_subdirectory(dev_sandbox)
  add_subdirectory(tools)
endif()

if (PLATFORM_DESKTOP)
  # Unlike dev_sandbox/tools above, generator is a real library dependency of qt/
  # (borders::LoadBorders) -- not just a CLI-tool container. Its own CLI executables
  # (generator_tool etc.) are still skipped for PLATFORM_WEB via SKIP_TOOLS, set in
  # the wasm CMake preset.
  add_subdirectory(generator)
endif()

if (PLATFORM_DESKTOP AND NOT SKIP_QT_GUI)
  add_subdirectory(qt)
endif()

omim_add_test_subdirectory(libs/qt_tstfrm)

if (PLATFORM_ANDROID)
  add_subdirectory(android/sdk/src/main/cpp)
endif()
