cmake_minimum_required(VERSION 3.21)
project(thuthi_browser LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Pick the CEF binary distribution for this platform/arch. Run
# scripts/fetch-cef.sh <platform> to download the matching minimal build.
if(APPLE)
  if(CMAKE_OSX_ARCHITECTURES MATCHES "arm64")
    set(CB_CEF_PLATFORM "macosarm64")
  else()
    set(CB_CEF_PLATFORM "macosx64")
  endif()
elseif(WIN32)
  if(CMAKE_SIZEOF_VOID_P EQUAL 8)
    set(CB_CEF_PLATFORM "windows64")
  else()
    set(CB_CEF_PLATFORM "windows32")
  endif()
else()
  set(CB_CEF_PLATFORM "linux64")
endif()

if(NOT DEFINED CEF_ROOT OR CEF_ROOT STREQUAL "")
  file(GLOB _CEF_CANDIDATES
    "${CMAKE_CURRENT_SOURCE_DIR}/third_party/cef/cef_binary_*_${CB_CEF_PLATFORM}_*")
  if(_CEF_CANDIDATES)
    list(GET _CEF_CANDIDATES 0 CEF_ROOT)
  else()
    message(FATAL_ERROR
      "No CEF binary distribution for ${CB_CEF_PLATFORM} under third_party/cef. "
      "Run: scripts/fetch-cef.sh ${CB_CEF_PLATFORM}")
  endif()
endif()
message(STATUS "CEF_ROOT=${CEF_ROOT}")

set(CMAKE_MODULE_PATH ${CMAKE_MODULE_PATH} "${CEF_ROOT}/cmake")
find_package(CEF REQUIRED)
add_subdirectory(${CEF_LIBCEF_DLL_WRAPPER_PATH} libcef_dll_wrapper)

# CEF Views edition is the cross-platform app (Linux, macOS, Windows).
add_subdirectory(host/views)

# The QML OSR edition and the simple POC are currently Linux-only prototypes.
if(OS_LINUX)
  add_subdirectory(host/poc)
  add_subdirectory(host/app)
endif()
