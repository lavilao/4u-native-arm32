# libmain.so of the MH4U Android app: the native runtime (mh4n, with its app modules: SDL3 audio, input)
# and the app's own side (android_main.cpp). The game's code is NOT in here: the player builds it (on a PC, or on the
# phone with the builder below).
cmake_minimum_required(VERSION 3.25)
project(mh4u_android C CXX ASM)
set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# A 32-bit off_t stops at 2 GiB: on armeabi-v7a every read of the game's RomFS past 2 GiB failed on the host
# (the game then ran on the bytes it got and crashed). off_t is 64-bit with this, on Android and glibc alike.
# (before the modules below, so that every one of them sees the same off_t and struct stat)
if (CMAKE_SIZEOF_VOID_P EQUAL 4 AND NOT WIN32)
  add_compile_definitions(_FILE_OFFSET_BITS=64)
endif()

find_package(SDL3 3.4.18 CONFIG REQUIRED)
set(MH4N_TESTS OFF CACHE BOOL "" FORCE)
set(MH4N_APP ON CACHE BOOL "" FORCE)
add_subdirectory(${MH4N_DIR}/native mh4n)

# MH4U for PC (Windows x64): MH4U.exe, the same app with its own main and the PC's parts (pc/pc.cmake). Everything below
# is the Android app's alone.
if(NOT ANDROID)
  include(${CMAKE_CURRENT_SOURCE_DIR}/pc/pc.cmake)
  return()
endif()

add_library(main SHARED android_main.cpp controls.cpp padmap.cpp ui.cpp touch.cpp town.cpp third_party/imgui_backends/imgui_impl_sdlrenderer3.cpp perf_hint.c thread_place.c perfstats.cpp game_options.cpp settings_panel.cpp app_settings.cpp net_rooms.cpp net_lan.cpp game_keyboard.cpp gpu_driver.cpp content.cpp
            app_live.cpp crash_screen.cpp first_run.cpp shared_screens.cpp display_vsync.cpp present_pacing.cpp chat_app.cpp
            cache_clear.cpp verify_files.cpp diag.cpp frame_gen.cpp fsr1.cpp hunt_numbers.cpp hunt_bars.cpp quick_items.cpp unzip.c zipw.c
            weapon_tree_ui.cpp weapon_tree_panel.cpp second_screen.cpp)
# The port's chat (chat/, the same files as MHGU's runtime/chat; chat_app.cpp is this app's side of it): its keys and
# signatures with libsecp256k1 (third_party/secp256k1, MIT), its relays through the system's TLS (the app's ChatSocket)
set(CHAT_SRC chat/chat.cpp chat/chat_crypto.cpp chat/chat_json.cpp chat/chat_text.cpp chat/chat_overlay.cpp
             chat/chat_ws_android.cpp chat/chat_ws_win.cpp chat/chat_ws_none.cpp chat/chat_secp256k1.c)
target_sources(main PRIVATE ${CHAT_SRC})
set_property(SOURCE ${CHAT_SRC} APPEND PROPERTY INCLUDE_DIRECTORIES ${CMAKE_CURRENT_SOURCE_DIR}/chat
             ${CMAKE_CURRENT_SOURCE_DIR}/third_party/secp256k1 ${CMAKE_CURRENT_SOURCE_DIR}/third_party/secp256k1/include)
set_source_files_properties(chat/chat_secp256k1.c PROPERTIES COMPILE_OPTIONS "-O2;-w")
target_include_directories(main PRIVATE ${MH4N_DIR}/native/src ${MH4N_DIR}/port/src third_party/imgui_backends
                                       "${CMAKE_BINARY_DIR}/generated")
add_dependencies(main mh4n_version)
target_link_libraries(main PRIVATE mh4n::app mh4n_imgui SDL3::SDL3 android log)
# the screens straight from the renderer's buffers (shared_screens.cpp): EGL images and fences, GLES calls on SDL's context
target_link_libraries(main PRIVATE EGL GLESv2 nativewindow)
# A player's own GPU driver for an Adreno (gpu_driver.cpp): libadrenotools, BSD-2-Clause, commit 8fae8ce of
# github.com/bylaws/libadrenotools with its linkernsbypass at aa39758, the copy the MHGU port vendors. Its hook
# libraries (hook_impl, main_hook, file_redirect_hook, gsl_alloc_hook) go into the APK beside libmain.so
# (scripts/build_app.sh): they are opened from the app's nativeLibraryDir.
add_subdirectory(third_party/libadrenotools adrenotools)
target_link_libraries(main PRIVATE adrenotools)
foreach(hook hook_impl main_hook file_redirect_hook gsl_alloc_hook)
  target_link_options(${hook} PRIVATE -Wl,-z,max-page-size=16384)
endforeach()
# every registration of the runtime's modules has to survive (they are linked whole by mh4n::all);
# 16 KB pages for Android 15 devices
target_link_options(main PRIVATE -Wl,-z,max-page-size=16384 -Wl,--exclude-libs,ALL)
# The APK's minSdk is 28 (Android 9, as MHGU's): a libmain.so built for a newer API would not load there (ELF TLS and
# newer symbols). Configure with -DANDROID_PLATFORM=android-28.
if(ANDROID AND ANDROID_PLATFORM_LEVEL GREATER 28)
  message(FATAL_ERROR "ANDROID_PLATFORM is android-${ANDROID_PLATFORM_LEVEL}; the app's minSdk is 28: configure with -DANDROID_PLATFORM=android-28")
endif()
# The on-phone builder's two launchers (builder/toolrun.c, BuilderService.java): programs, named lib*.so so that they
# go into the APK's native library folder, the one place Android lets an app run a program from. libpyrun.so runs the
# CPython for Android the builder downloads, libzigcc.so runs Zig's C compiler; scripts/build_app.sh copies them into
# jniLibs beside libmain.so.
foreach(tool pyrun zigcc)
  add_executable(${tool} builder/toolrun.c)
  set_target_properties(${tool} PROPERTIES OUTPUT_NAME lib${tool} SUFFIX ".so")
  target_link_options(${tool} PRIVATE -Wl,-z,max-page-size=16384)
endforeach()
target_compile_definitions(pyrun PRIVATE TOOLRUN_PYTHON)
target_link_libraries(pyrun PRIVATE dl)
target_compile_definitions(zigcc PRIVATE TOOLRUN_ZIG)
