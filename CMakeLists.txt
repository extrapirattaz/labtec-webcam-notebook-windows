cmake_minimum_required(VERSION 3.20)
project(labtec_notebook_cam VERSION 1.1.0 LANGUAGES CXX RC)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")  # no VC++ redistributable needed
add_compile_definitions(UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX)
add_compile_options($<$<COMPILE_LANGUAGE:CXX>:/W4> $<$<COMPILE_LANGUAGE:CXX>:/permissive-> $<$<COMPILE_LANGUAGE:CXX>:/utf-8>)
# All programs in build/bin, without a per-configuration folder: the installer embeds the DLL from there.
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin/$<0:>)

add_library(zccore STATIC src/common/zcdev.cpp src/common/zcdiag.cpp)
target_include_directories(zccore PUBLIC src/common)

# Installer: binds the inbox WinUSB driver and creates the two virtual cameras. Single file: it carries the DLL.
set(VCAM_DLL "${CMAKE_BINARY_DIR}/bin/LabtecVcam.dll")
configure_file(src/zcbind/setup.rc.in ${CMAKE_BINARY_DIR}/setup.rc @ONLY)
add_executable(LabtecSetup src/zcbind/zcbind.cpp ${CMAKE_BINARY_DIR}/setup.rc)
target_compile_definitions(LabtecSetup PRIVATE LABTEC_VERSION="${PROJECT_VERSION}")
set_target_properties(LabtecSetup PROPERTIES LINK_FLAGS "/MANIFESTUAC:\"level='requireAdministrator'\"")

# Diagnostic tool.
add_executable(zcgrab src/zcgrab/zcgrab.cpp)
target_link_libraries(zcgrab zccore)

# Media Foundation virtual camera source, loaded by the Windows Camera Frame Server.
add_library(LabtecVcam SHARED src/vcam/vcam.cpp src/vcam/frames.cpp src/vcam/vcam.def)
target_link_libraries(LabtecVcam zccore)
add_dependencies(LabtecSetup LabtecVcam)
