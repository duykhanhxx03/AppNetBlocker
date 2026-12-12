cmake_minimum_required(VERSION 3.20)
project(AppNetBlocker CXX RC)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
# static CRT: the exe runs without the VC++ redistributable
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

# Development only: build without the UAC prompt (blocking will not work).
option(ANB_ASINVOKER "Build with an asInvoker manifest (UI testing only)" OFF)
if(ANB_ASINVOKER)
  set(ANB_LEVEL "asInvoker")
else()
  set(ANB_LEVEL "requireAdministrator")
endif()
configure_file(res/app.manifest.in ${CMAKE_BINARY_DIR}/app.manifest @ONLY)

# ---- WinUI 3 (Windows App SDK) ------------------------------------------------
# The C++/WinRT headers for WinUI are generated from the SDK's metadata with the
# cppwinrt.exe that ships in the Windows SDK, so they match its winrt/base.h.
set(WASDK_DIR ${CMAKE_SOURCE_DIR}/third_party/windowsappsdk)
set(WINRT_GEN_DIR ${CMAKE_BINARY_DIR}/winrt-gen)
unset(CPPWINRT_EXE CACHE)   # follow the SDK that this configure run uses, not a cached one
find_program(CPPWINRT_EXE cppwinrt HINTS "$ENV{WindowsSdkVerBinPath}/x64" REQUIRED)
# Regenerate when the Windows SDK (and with it cppwinrt.exe) changes: headers
# from another cppwinrt version do not compile against the SDK's base.h.
set(WINRT_STAMP "")
if(EXISTS ${WINRT_GEN_DIR}/generated-with.txt)
  file(READ ${WINRT_GEN_DIR}/generated-with.txt WINRT_STAMP)
endif()
if(NOT WINRT_STAMP STREQUAL "${CPPWINRT_EXE}" OR NOT EXISTS ${WINRT_GEN_DIR}/winrt/Microsoft.UI.Xaml.Controls.h)
  message(STATUS "Generating C++/WinRT headers for the Windows App SDK")
  file(REMOVE_RECURSE ${WINRT_GEN_DIR})
  execute_process(
    COMMAND ${CPPWINRT_EXE} -input ${WASDK_DIR}/winmd -reference sdk -output ${WINRT_GEN_DIR}
    RESULT_VARIABLE CPPWINRT_RESULT)
  if(NOT CPPWINRT_RESULT EQUAL 0)
    message(FATAL_ERROR "cppwinrt failed: ${CPPWINRT_RESULT}")
  endif()
  file(WRITE ${WINRT_GEN_DIR}/generated-with.txt "${CPPWINRT_EXE}")
endif()

add_executable(AppNetBlocker WIN32
  src/main.cpp
  src/wfp.cpp
  src/tracker.cpp
  src/config.cpp
  res/app.rc
  ${CMAKE_BINARY_DIR}/app.manifest)

set_source_files_properties(res/app.rc PROPERTIES OBJECT_DEPENDS "${CMAKE_SOURCE_DIR}/res/app.ico")

target_include_directories(AppNetBlocker PRIVATE ${WINRT_GEN_DIR} ${WASDK_DIR}/include)
target_compile_definitions(AppNetBlocker PRIVATE UNICODE _UNICODE)
target_compile_options(AppNetBlocker PRIVATE /utf-8 /W3 /permissive- /bigobj)
target_link_options(AppNetBlocker PRIVATE /MANIFESTUAC:NO)
target_link_libraries(AppNetBlocker PRIVATE
  ${WASDK_DIR}/lib/x64/Microsoft.WindowsAppRuntime.Bootstrap.lib
  windowsapp fwpuclnt tdh comdlg32 shell32 secur32 advapi32 rpcrt4 user32 gdi32 version)

# the bootstrapper DLL must sit next to the exe
add_custom_command(TARGET AppNetBlocker POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E copy_if_different
          ${WASDK_DIR}/bin/x64/Microsoft.WindowsAppRuntime.Bootstrap.dll $<TARGET_FILE_DIR:AppNetBlocker>)
