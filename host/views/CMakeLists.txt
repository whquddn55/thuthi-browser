# CEF Views edition: native built-in CEF Views UI, Qt Core/Network only.
# Cross-platform: Linux, macOS, Windows.

find_package(Qt6 REQUIRED COMPONENTS Core Network)
find_package(Python3 REQUIRED COMPONENTS Interpreter)

set(CHROME_ASSETS_H "${CMAKE_CURRENT_BINARY_DIR}/chrome_assets.h")
add_custom_command(
  OUTPUT "${CHROME_ASSETS_H}"
  COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/scripts/embed-assets.py"
          "${CHROME_ASSETS_H}"
          "kChromeHtml=${CMAKE_SOURCE_DIR}/ui/chrome/chrome.html"
          "kNewTabHtml=${CMAKE_SOURCE_DIR}/ui/chrome/newtab.html"
          "kPopupHtml=${CMAKE_SOURCE_DIR}/ui/chrome/popup.html"
          "kSettingsHtml=${CMAKE_SOURCE_DIR}/ui/chrome/settings.html"
          "kErrorHtml=${CMAKE_SOURCE_DIR}/ui/chrome/error.html"
          "kTokensCss=${CMAKE_SOURCE_DIR}/ui/chrome/tokens.css"
          "kPbBridge=${CMAKE_SOURCE_DIR}/scripts/pb-bridge.mjs"
  DEPENDS
    "${CMAKE_SOURCE_DIR}/scripts/embed-assets.py"
    "${CMAKE_SOURCE_DIR}/ui/chrome/chrome.html"
    "${CMAKE_SOURCE_DIR}/ui/chrome/newtab.html"
    "${CMAKE_SOURCE_DIR}/ui/chrome/popup.html"
    "${CMAKE_SOURCE_DIR}/ui/chrome/settings.html"
    "${CMAKE_SOURCE_DIR}/ui/chrome/error.html"
    "${CMAKE_SOURCE_DIR}/ui/chrome/tokens.css"
    "${CMAKE_SOURCE_DIR}/scripts/pb-bridge.mjs"
  COMMENT "Embedding thuthi-browser chrome UI assets"
  VERBATIM)

set(CEF_APP_TARGET "thuthi_browser_views")
set(VIEWS_SRCS
  main.cpp
  app.cpp
  app.h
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
  pb_bridge.cpp
  pb_bridge.h
  thb_scheme.h
  views_window.cpp
  views_window.h
  url_util.cpp
  url_util.h
  "${CHROME_ASSETS_H}"
)
set(CMAKE_AUTOMOC ON)

if(OS_LINUX)
  ADD_LOGICAL_TARGET("libcef_lib" "${CEF_LIB_DEBUG}" "${CEF_LIB_RELEASE}")
  # Reuse the runtime files already copied by the POC target.
  set(CEF_APP_OUT_DIR "${CMAKE_BINARY_DIR}/host/poc/Release")

  add_executable(${CEF_APP_TARGET} ${VIEWS_SRCS})
  SET_EXECUTABLE_TARGET_PROPERTIES(${CEF_APP_TARGET})
  target_include_directories(${CEF_APP_TARGET} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_BINARY_DIR})
  target_compile_options(${CEF_APP_TARGET} PRIVATE
    $<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-g>)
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

  add_executable(${CEF_APP_TARGET} WIN32 ${VIEWS_SRCS})
  SET_EXECUTABLE_TARGET_PROPERTIES(${CEF_APP_TARGET})
  target_include_directories(${CEF_APP_TARGET} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_BINARY_DIR})
  target_compile_options(${CEF_APP_TARGET} PRIVATE
    $<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-g>)
  add_dependencies(${CEF_APP_TARGET} libcef_dll_wrapper)
  target_link_libraries(${CEF_APP_TARGET} PRIVATE
    Qt6::Core Qt6::Network
    libcef_lib libcef_dll_wrapper ${CEF_STANDARD_LIBS}
  )
  set_target_properties(${CEF_APP_TARGET} PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY ${CEF_TARGET_OUT_DIR}
  )
  COPY_FILES("${CEF_APP_TARGET}" "${CEF_BINARY_FILES}" "${CEF_BINARY_DIR}" "${CEF_TARGET_OUT_DIR}")
  COPY_FILES("${CEF_APP_TARGET}" "${CEF_RESOURCE_FILES}" "${CEF_RESOURCE_DIR}" "${CEF_TARGET_OUT_DIR}")

elseif(OS_MAC)
  SET_CEF_TARGET_OUT_DIR()
  set(CEF_APP "${CEF_TARGET_OUT_DIR}/${CEF_APP_TARGET}.app")
  set(CEF_HELPER_TARGET "${CEF_APP_TARGET}_Helper")
  set(CEF_HELPER_OUTPUT_NAME "thuthi_browser_views Helper")
  set(VERSION_SHORT "0.1.0")

  add_executable(${CEF_APP_TARGET} MACOSX_BUNDLE ${VIEWS_SRCS})
  SET_EXECUTABLE_TARGET_PROPERTIES(${CEF_APP_TARGET})
  target_include_directories(${CEF_APP_TARGET} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_BINARY_DIR})
  target_compile_options(${CEF_APP_TARGET} PRIVATE
    $<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-g>)
  add_dependencies(${CEF_APP_TARGET} libcef_dll_wrapper)
  target_link_libraries(${CEF_APP_TARGET} PRIVATE
    Qt6::Core Qt6::Network
    libcef_dll_wrapper ${CEF_STANDARD_LIBS}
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
      ${CMAKE_CURRENT_SOURCE_DIR}/mac/process_helper_mac.cc)
    SET_EXECUTABLE_TARGET_PROPERTIES(${_helper_target})
    target_include_directories(${_helper_target} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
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
