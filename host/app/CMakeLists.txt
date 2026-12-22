# Qt Quick (QML) shell + CEF off-screen browser.

find_package(Qt6 REQUIRED COMPONENTS Core Gui Qml Quick Network)

set(CEF_APP_TARGET "thuthi_browser_app")
set(CMAKE_AUTOMOC ON)

if(OS_LINUX)
  ADD_LOGICAL_TARGET("libcef_lib" "${CEF_LIB_DEBUG}" "${CEF_LIB_RELEASE}")

  # Reuse the runtime files already copied by the POC target so we do not
  # duplicate the 1.5GB libcef.so in the build tree.
  set(CEF_APP_OUT_DIR "${CMAKE_BINARY_DIR}/host/poc/Release")

  add_executable(${CEF_APP_TARGET}
    main.cpp
    app.cpp
    app.h
    browser_tab.cpp
    browser_tab.h
    browser_tabs.cpp
    browser_tabs.h
    cdp_server.cpp
    cdp_server.h
    control_server.cpp
    control_server.h
    cef_view.cpp
    cef_view.h
  )
  SET_EXECUTABLE_TARGET_PROPERTIES(${CEF_APP_TARGET})
  target_include_directories(${CEF_APP_TARGET} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
  target_compile_options(${CEF_APP_TARGET} PRIVATE -g)
  target_compile_definitions(${CEF_APP_TARGET} PRIVATE
    APP_QML_MAIN="${CMAKE_SOURCE_DIR}/ui/qml/main.qml"
  )
  target_link_libraries(${CEF_APP_TARGET} PRIVATE
    Qt6::Core Qt6::Gui Qt6::Qml Qt6::Quick Qt6::Network
    libcef_lib libcef_dll_wrapper ${CEF_STANDARD_LIBS}
  )
  add_dependencies(${CEF_APP_TARGET} libcef_dll_wrapper cef_poc)

  set_target_properties(${CEF_APP_TARGET} PROPERTIES
    INSTALL_RPATH "$ORIGIN"
    BUILD_WITH_INSTALL_RPATH TRUE
    RUNTIME_OUTPUT_DIRECTORY ${CEF_APP_OUT_DIR}
  )
endif()
