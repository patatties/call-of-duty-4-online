cmake_minimum_required(VERSION 3.16)
project(cod4-online CXX C RC)

# Call of Duty 4 is a 32-bit game, so everything here is built for 32-bit Windows.
if(NOT CMAKE_SIZEOF_VOID_P EQUAL 4)
  message(FATAL_ERROR "Bouw 32-bit (MSVC: -A Win32, MinGW: i686-w64-mingw32).")
endif()

file(STRINGS "${CMAKE_SOURCE_DIR}/VERSION" COD4ONLINE_VERSION LIMIT_COUNT 1)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
add_compile_definitions(COD4ONLINE_VERSION="${COD4ONLINE_VERSION}" UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX
                        _WIN32_WINNT=0x0601)

if(MINGW)
  set(STATIC_FLAGS -static -static-libgcc -static-libstdc++ $<$<CONFIG:Release>:-s>)
endif()
if(MSVC)
  set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

add_library(common STATIC src/common/dat.cpp src/common/util.cpp src/common/cdkey.cpp)
target_link_libraries(common PUBLIC shell32 ole32 uuid crypt32)

add_library(minhook STATIC
  third_party/minhook/src/buffer.c
  third_party/minhook/src/hook.c
  third_party/minhook/src/trampoline.c
  third_party/minhook/src/hde/hde32.c)

# The launcher: "CoD4 MW 1.7.exe"
add_executable(launcher WIN32 src/launcher/main.cpp src/launcher/pack.cpp src/launcher/update.cpp src/launcher/brand.cpp src/launcher/prelauncher.cpp src/launcher/feedback.cpp
               src/launcher/serverstab.cpp src/launcher/browser.cpp src/launcher/serverproto.cpp src/launcher/steamlobby.cpp
               src/launcher/launcher.rc)
set_target_properties(launcher PROPERTIES OUTPUT_NAME "CoD4 MW 1.7")
target_link_libraries(launcher PRIVATE common winhttp bcrypt advapi32 user32 gdi32 comctl32 uxtheme ws2_32 ${STATIC_FLAGS})
if(MINGW)
  target_link_options(launcher PRIVATE -municode)
endif()

# The mod: loaded by the game as d3d9.dll
add_library(mod SHARED src/mod/dllmain.cpp src/mod/vfs.cpp src/mod/registry.cpp src/mod/overlay.cpp
            src/mod/net.cpp src/mod/steam.cpp src/mod/patches.cpp src/mod/cod4x.cpp src/mod/voice.cpp
            src/mod/mac.cpp src/mod/macmouse.cpp src/mod/shaderwarm.cpp src/mod/threads.cpp src/mod/present.cpp src/mod/managed.cpp src/mod/framelimit.cpp src/mod/d3d9.def)
set_target_properties(mod PROPERTIES OUTPUT_NAME "d3d9" PREFIX "")
target_link_libraries(mod PRIVATE common minhook shell32 shlwapi advapi32 crypt32 ws2_32 user32 ole32 uuid ${STATIC_FLAGS})
