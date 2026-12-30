# CEF Views edition: native built-in CEF Views UI, Qt Core/Network only.
# Cross-platform: Linux, macOS, Windows.

find_package(Qt6 REQUIRED COMPONENTS Core Network)
find_package(Python3 REQUIRED COMPONENTS Interpreter)

file(GLOB_RECURSE AGENT_FILES CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/agent/*")
set(CHROME_ASSETS_H "${CMAKE_CURRENT_BINARY_DIR}/chrome_assets.h")
add_custom_command(
  OUTPUT "${CHROME_ASSETS_H}"
  COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/scripts/embed-assets.py"
          "${CHROME_ASSETS_H}"
          "kIconPng=${CMAKE_CURRENT_SOURCE_DIR}/icon/thuthi-browser.png"
          "kChromeHtml=${CMAKE_SOURCE_DIR}/ui/chrome/chrome.html"
          "kNewTabHtml=${CMAKE_SOURCE_DIR}/ui/chrome/newtab.html"
          "kPopupHtml=${CMAKE_SOURCE_DIR}/ui/chrome/popup.html"
          "kAgentsHtml=${CMAKE_SOURCE_DIR}/ui/chrome/agents.html"
          "kSettingsHtml=${CMAKE_SOURCE_DIR}/ui/chrome/settings.html"
          "kErrorHtml=${CMAKE_SOURCE_DIR}/ui/chrome/error.html"
          "kTokensCss=${CMAKE_SOURCE_DIR}/ui/chrome/tokens.css"
          "kPageJs=${CMAKE_SOURCE_DIR}/ui/page/page.js"
          "kAgentFiles=${CMAKE_SOURCE_DIR}/agent"
  DEPENDS
    "${CMAKE_SOURCE_DIR}/scripts/embed-assets.py"
    "${CMAKE_CURRENT_SOURCE_DIR}/icon/thuthi-browser.png"
    "${CMAKE_SOURCE_DIR}/ui/chrome/chrome.html"
    "${CMAKE_SOURCE_DIR}/ui/chrome/newtab.html"
    "${CMAKE_SOURCE_DIR}/ui/chrome/popup.html"
    "${CMAKE_SOURCE_DIR}/ui/chrome/agents.html"
    "${CMAKE_SOURCE_DIR}/ui/chrome/settings.html"
    "${CMAKE_SOURCE_DIR}/ui/chrome/error.html"
    "${CMAKE_SOURCE_DIR}/ui/chrome/tokens.css"
    "${CMAKE_SOURCE_DIR}/ui/page/page.js"
    ${AGENT_FILES}
  COMMENT "Embedding thuthi-browser chrome UI assets"
  VERBATIM)

set(CEF_APP_TARGET "thuthi_browser_views")
set(MONOCYPHER_DIR "${CMAKE_SOURCE_DIR}/third_party/monocypher")
set(SQLITE_DIR "${CMAKE_SOURCE_DIR}/third_party/sqlite")
set(VIEWS_SRCS
  main.cpp
  agent_files.cpp
  agent_files.h
  all_tabs.cpp
  all_tabs.h
  app.cpp
  app.h
  ask_engine.cpp
  ask_engine.h
  browser_import.cpp
  browser_import.h
  browser_tab.cpp
  browser_tab.h
  browser_tabs.cpp
  browser_tabs.h
  cdp_server.cpp
  cdp_server.h
  chrome_ui.cpp
  chrome_ui.h
  control_server.cpp
  control_server.h
  edit_menu.cpp
  edit_menu.h
  page_script.cpp
  page_script.h
  favorites_merge.cpp
  favorites_merge.h
  link_address.cpp
  link_address.h
  page_files.cpp
  page_files.h
  pb_bridge.cpp
  pb_bridge.h
  logins_sync.cpp
  logins_sync.h
  phone_link.cpp
  phone_link.h
  safe_storage.cpp
  safe_storage.h
  search_suggestions.cpp
  search_suggestions.h
  site_data.cpp
  site_data.h
  suggestions.cpp
  suggestions.h
  tailnet.cpp
  tailnet.h
  thb_scheme.h
  views_window.cpp
  views_window.h
  url_util.cpp
  url_util.h
  user_data.cpp
  user_data.h
  updater.cpp
  updater.h
  vault.cpp
  vault.h
  version.cpp
  version.h
  "${MONOCYPHER_DIR}/monocypher.c"
  "${MONOCYPHER_DIR}/monocypher.h"
  "${MONOCYPHER_DIR}/monocypher-ed25519.c"
  "${MONOCYPHER_DIR}/monocypher-ed25519.h"
  "${SQLITE_DIR}/sqlite3.c"
  "${SQLITE_DIR}/sqlite3.h"
  "${CHROME_ASSETS_H}"
)
set(CMAKE_AUTOMOC ON)
# Not our code, so not our warnings.
set_source_files_properties("${MONOCYPHER_DIR}/monocypher.c"
  "${MONOCYPHER_DIR}/monocypher-ed25519.c" PROPERTIES
  SKIP_AUTOMOC ON COMPILE_OPTIONS "$<IF:$<C_COMPILER_ID:MSVC>,/w,-w>")
set_source_files_properties("${SQLITE_DIR}/sqlite3.c" PROPERTIES
  SKIP_AUTOMOC ON COMPILE_OPTIONS "$<IF:$<C_COMPILER_ID:MSVC>,/w,-w>"
  COMPILE_DEFINITIONS "SQLITE_THREADSAFE=2;SQLITE_DQS=0;SQLITE_OMIT_LOAD_EXTENSION;SQLITE_OMIT_DEPRECATED;SQLITE_DEFAULT_MEMSTATUS=0")

# One version for every platform, the phone included.
file(STRINGS "${CMAKE_SOURCE_DIR}/VERSION" THB_VERSION LIMIT_COUNT 1)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/VERSION")
set_source_files_properties(version.cpp PROPERTIES
  COMPILE_DEFINITIONS "THB_VERSION=\"${THB_VERSION}\"")
# On for what is packaged for others; see updater.h.
option(THB_SELF_UPDATE "The browser replaces its own folder by new releases" OFF)
if(THB_SELF_UPDATE)
  set_source_files_properties(updater.cpp PROPERTIES
    COMPILE_DEFINITIONS THB_SELF_UPDATE)
endif()

if(OS_LINUX)
  ADD_LOGICAL_TARGET("libcef_lib" "${CEF_LIB_DEBUG}" "${CEF_LIB_RELEASE}")
  # Reuse the runtime files already copied by the POC target.
  set(CEF_APP_OUT_DIR "${CMAKE_BINARY_DIR}/host/poc/Release")

  add_executable(${CEF_APP_TARGET} ${VIEWS_SRCS} linux_codecs.cpp)
  SET_EXECUTABLE_TARGET_PROPERTIES(${CEF_APP_TARGET})
  target_include_directories(${CEF_APP_TARGET} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_BINARY_DIR} ${MONOCYPHER_DIR} ${SQLITE_DIR})
  target_compile_options(${CEF_APP_TARGET} PRIVATE
    $<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-g>)
  # What libcef.so needs is next to it, and libffmpeg.so may need linux_codecs.cpp.
  target_link_options(${CEF_APP_TARGET} PRIVATE
    "-Wl,-rpath-link,${CEF_BINARY_DIR}" "-Wl,--export-dynamic-symbol=__isoc23_*")
  add_custom_command(TARGET ${CEF_APP_TARGET} POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
      "${CMAKE_SOURCE_DIR}/packaging/get-codecs.sh" "${CEF_APP_OUT_DIR}/")
  target_link_libraries(${CEF_APP_TARGET} PRIVATE
    Qt6::Core Qt6::Network
    libcef_lib libcef_dll_wrapper ${CEF_STANDARD_LIBS}
  )
  add_dependencies(${CEF_APP_TARGET} libcef_dll_wrapper cef_poc)

  set_target_properties(${CEF_APP_TARGET} PROPERTIES
    INSTALL_RPATH "$ORIGIN"
    BUILD_WITH_INSTALL_RPATH TRUE
    RUNTIME_OUTPUT_DIRECTORY ${CEF_APP_OUT_DIR}
  )

elseif(OS_WINDOWS)
  ADD_LOGICAL_TARGET("libcef_lib" "${CEF_LIB_DEBUG}" "${CEF_LIB_RELEASE}")
  SET_CEF_TARGET_OUT_DIR()

  if(USE_SANDBOX)
    # The sandbox is in the bootstrap.exe of CEF. It gets our name and loads the
    # DLL of the same name, which is the browser.
    add_library(${CEF_APP_TARGET} SHARED ${VIEWS_SRCS})
    SET_LIBRARY_TARGET_PROPERTIES(${CEF_APP_TARGET})
    add_custom_command(TARGET ${CEF_APP_TARGET} POST_BUILD
      COMMAND ${CMAKE_COMMAND} -E copy "${CEF_BINARY_DIR}/bootstrap.exe"
              "${CEF_TARGET_OUT_DIR}/${CEF_APP_TARGET}.exe"
      COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/scripts/set-exe-icon.py"
              "${CEF_TARGET_OUT_DIR}/${CEF_APP_TARGET}.exe"
              "${CMAKE_CURRENT_SOURCE_DIR}/icon/thuthi-browser.ico"
      VERBATIM)
  else()
    add_executable(${CEF_APP_TARGET} WIN32 ${VIEWS_SRCS} icon/thuthi-browser.rc)
    SET_EXECUTABLE_TARGET_PROPERTIES(${CEF_APP_TARGET})
  endif()
  target_include_directories(${CEF_APP_TARGET} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_BINARY_DIR} ${MONOCYPHER_DIR} ${SQLITE_DIR})
  target_compile_options(${CEF_APP_TARGET} PRIVATE
    $<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-g>)
  add_dependencies(${CEF_APP_TARGET} libcef_dll_wrapper)
  target_link_libraries(${CEF_APP_TARGET} PRIVATE
    Qt6::Core Qt6::Network
    libcef_lib libcef_dll_wrapper ${CEF_STANDARD_LIBS} bcrypt crypt32
  )
  set_target_properties(${CEF_APP_TARGET} PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY ${CEF_TARGET_OUT_DIR}
  )

  # Puts the next version in place after the browser has ended.
  add_executable(thuthi_browser_update WIN32 windows/update_helper.cpp
    icon/thuthi-browser.rc)
  set_target_properties(thuthi_browser_update PROPERTIES AUTOMOC OFF
    MSVC_RUNTIME_LIBRARY MultiThreaded
    RUNTIME_OUTPUT_DIRECTORY ${CEF_TARGET_OUT_DIR})
  target_compile_definitions(thuthi_browser_update PRIVATE UNICODE _UNICODE)
  add_dependencies(${CEF_APP_TARGET} thuthi_browser_update)

  COPY_FILES("${CEF_APP_TARGET}" "${CEF_BINARY_FILES}" "${CEF_BINARY_DIR}" "${CEF_TARGET_OUT_DIR}")
  COPY_FILES("${CEF_APP_TARGET}" "${CEF_RESOURCE_FILES}" "${CEF_RESOURCE_DIR}" "${CEF_TARGET_OUT_DIR}")

elseif(OS_MAC)
  SET_CEF_TARGET_OUT_DIR()
  set(CEF_APP "${CEF_TARGET_OUT_DIR}/${CEF_APP_TARGET}.app")
  set(CEF_HELPER_TARGET "${CEF_APP_TARGET}_Helper")
  set(CEF_HELPER_OUTPUT_NAME "thuthi_browser_views Helper")
  set(VERSION_SHORT "${THB_VERSION}")
  # For Info.plist.in. Without a name macOS guesses it from that of the folder.
  set(EXECUTABLE_NAME "${CEF_APP_TARGET}")
  set(PRODUCT_NAME "thuthi-browser")

  set_source_files_properties(mac/application_mac.mm mac/cookie_key.mm
    PROPERTIES SKIP_AUTOMOC ON)
  add_executable(${CEF_APP_TARGET} MACOSX_BUNDLE ${VIEWS_SRCS}
    mac/application_mac.h mac/application_mac.mm
    mac/cookie_key.h mac/cookie_key.mm icon/thuthi-browser.icns)
  set_source_files_properties(icon/thuthi-browser.icns PROPERTIES
    MACOSX_PACKAGE_LOCATION Resources)
  SET_EXECUTABLE_TARGET_PROPERTIES(${CEF_APP_TARGET})
  target_include_directories(${CEF_APP_TARGET} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_BINARY_DIR} ${MONOCYPHER_DIR} ${SQLITE_DIR})
  target_compile_options(${CEF_APP_TARGET} PRIVATE
    $<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-g>)
  add_dependencies(${CEF_APP_TARGET} libcef_dll_wrapper)
  target_link_libraries(${CEF_APP_TARGET} PRIVATE
    Qt6::Core Qt6::Network
    libcef_dll_wrapper ${CEF_STANDARD_LIBS} "-framework Security"
  )
  set_target_properties(${CEF_APP_TARGET} PROPERTIES
    MACOSX_BUNDLE_INFO_PLIST ${CMAKE_CURRENT_SOURCE_DIR}/mac/Info.plist.in
  )
  COPY_MAC_FRAMEWORK("${CEF_APP_TARGET}" "${CEF_BINARY_DIR}" "${CEF_APP}")

  foreach(_suffix_list ${CEF_HELPER_APP_SUFFIXES})
    string(REPLACE ":" ";" _suffix_list ${_suffix_list})
    list(GET _suffix_list 0 _name_suffix)
    list(GET _suffix_list 1 _target_suffix)
    list(GET _suffix_list 2 _plist_suffix)

    set(_helper_target "${CEF_HELPER_TARGET}${_target_suffix}")
    set(_helper_output_name "${CEF_HELPER_OUTPUT_NAME}${_name_suffix}")
    set(_helper_info_plist "${CMAKE_CURRENT_BINARY_DIR}/helper-Info${_target_suffix}.plist")
    file(READ "${CMAKE_CURRENT_SOURCE_DIR}/mac/helper-Info.plist.in" _plist_contents)
    string(REPLACE "\${EXECUTABLE_NAME}" "${_helper_output_name}" _plist_contents "${_plist_contents}")
    string(REPLACE "\${PRODUCT_NAME}" "${_helper_output_name}" _plist_contents "${_plist_contents}")
    string(REPLACE "\${BUNDLE_ID_SUFFIX}" "${_plist_suffix}" _plist_contents "${_plist_contents}")
    string(REPLACE "\${VERSION_SHORT}" "${VERSION_SHORT}" _plist_contents "${_plist_contents}")
    file(WRITE "${_helper_info_plist}" "${_plist_contents}")

    add_executable(${_helper_target} MACOSX_BUNDLE
      ${CMAKE_CURRENT_SOURCE_DIR}/mac/process_helper_mac.cc
      ${CMAKE_CURRENT_SOURCE_DIR}/page_script.cpp
      "${CHROME_ASSETS_H}")
    SET_EXECUTABLE_TARGET_PROPERTIES(${_helper_target})
    set_target_properties(${_helper_target} PROPERTIES AUTOMOC OFF)
    target_include_directories(${_helper_target} PRIVATE
      ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_BINARY_DIR})
    add_dependencies(${_helper_target} libcef_dll_wrapper)
    target_link_libraries(${_helper_target} PRIVATE
      libcef_dll_wrapper ${CEF_STANDARD_LIBS})
    set_target_properties(${_helper_target} PROPERTIES
      MACOSX_BUNDLE_INFO_PLIST "${_helper_info_plist}"
      OUTPUT_NAME "${_helper_output_name}"
    )
    add_dependencies(${CEF_APP_TARGET} "${_helper_target}")
    add_custom_command(TARGET ${CEF_APP_TARGET} POST_BUILD
      COMMAND ${CMAKE_COMMAND} -E copy_directory
              "${CEF_TARGET_OUT_DIR}/${_helper_output_name}.app"
              "${CEF_APP}/Contents/Frameworks/${_helper_output_name}.app"
      VERBATIM
    )
  endforeach()
endif()
