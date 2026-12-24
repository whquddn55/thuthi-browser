#pragma once

#include "include/cef_scheme.h"

// thb://chrome serves the embedded browser UI and its local control API. It is
// internal only: no TCP port, and not reachable from web pages. Every process
// has to register it, including the macOS helper apps.
inline void RegisterThbScheme(CefRawPtr<CefSchemeRegistrar> registrar) {
  registrar->AddCustomScheme(
      "thb", CEF_SCHEME_OPTION_STANDARD | CEF_SCHEME_OPTION_SECURE |
                 CEF_SCHEME_OPTION_DISPLAY_ISOLATED |
                 CEF_SCHEME_OPTION_CORS_ENABLED |
                 CEF_SCHEME_OPTION_FETCH_ENABLED);
}
