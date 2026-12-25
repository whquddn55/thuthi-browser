// CEF macOS helper process entry point (see CEF cefsimple).
#include "include/cef_app.h"
#include "include/wrapper/cef_library_loader.h"
#include "page_script.h"
#include "thb_scheme.h"

#if defined(CEF_USE_SANDBOX)
#include "include/cef_sandbox_mac.h"
#endif

namespace {

class HelperApp : public CefApp {
 public:
  void OnRegisterCustomSchemes(
      CefRawPtr<CefSchemeRegistrar> registrar) override {
    RegisterThbScheme(registrar);
  }
  CefRefPtr<CefRenderProcessHandler> GetRenderProcessHandler() override {
    return page_script_;
  }

 private:
  const CefRefPtr<CefRenderProcessHandler> page_script_ =
      new PageScriptHandler();
  IMPLEMENT_REFCOUNTING(HelperApp);
};

}  // namespace

int main(int argc, char* argv[]) {
#if defined(CEF_USE_SANDBOX)
  CefScopedSandboxContext sandbox_context;
  if (!sandbox_context.Initialize(argc, argv)) {
    return 1;
  }
#endif
  CefScopedLibraryLoader library_loader;
  if (!library_loader.LoadInHelper()) {
    return 1;
  }
  CefMainArgs main_args(argc, argv);
  return CefExecuteProcess(main_args, new HelperApp(), nullptr);
}
