#include "page_script.h"

#include "chrome_assets.h"
#include "include/cef_v8.h"

namespace {

class Tell : public CefV8Handler {
 public:
  Tell(CefRefPtr<CefFrame> frame, const std::string& origin)
      : frame_(frame), origin_(origin) {}

  bool Execute(const CefString& name,
               CefRefPtr<CefV8Value> object,
               const CefV8ValueList& arguments,
               CefRefPtr<CefV8Value>& retval,
               CefString& exception) override {
    if (arguments.size() != 2 || !frame_->IsValid()) return true;
    CefRefPtr<CefProcessMessage> message =
        CefProcessMessage::Create(kPageMessage);
    message->GetArgumentList()->SetString(0, arguments[0]->GetStringValue());
    message->GetArgumentList()->SetString(1, arguments[1]->GetStringValue());
    message->GetArgumentList()->SetString(2, origin_);
    frame_->SendProcessMessage(PID_BROWSER, message);
    return true;
  }

 private:
  CefRefPtr<CefFrame> frame_;
  const std::string origin_;
  IMPLEMENT_REFCOUNTING(Tell);
};

bool IsWebPage(const std::string& url) {
  // An empty frame may be written into by its parent.
  return url.rfind("http://", 0) == 0 || url.rfind("https://", 0) == 0 ||
         url.rfind("file://", 0) == 0 || url.empty() || url == "about:blank" ||
         url == "about:srcdoc";
}

}  // namespace

void PageScriptHandler::OnContextCreated(CefRefPtr<CefBrowser> browser,
                                         CefRefPtr<CefFrame> frame,
                                         CefRefPtr<CefV8Context> context) {
  if (!IsWebPage(frame->GetURL().ToString())) return;
  CefRefPtr<CefV8Value> script;
  CefRefPtr<CefV8Exception> error;
  // Asked before any script of the page could change the answer. Its address
  // does not tell: a sandboxed page has that of its site.
  CefRefPtr<CefV8Value> answer;
  if (!context->Eval("self.origin", CefString(), 0, answer, error) || !answer ||
      !answer->IsString()) {
    return;
  }
  const std::string origin = answer->GetStringValue().ToString();
  if (!context->Eval(std::string(thuthi_assets::kPageJs,
                                 thuthi_assets::kPageJsSize),
                     CefString(), 0, script, error) ||
      !script || !script->IsFunction()) {
    return;
  }
  CefRefPtr<CefV8Value> receive = script->ExecuteFunctionWithContext(
      // The name must not be empty, or there is no function.
      context, nullptr, {CefV8Value::CreateFunction("tell", new Tell(frame, origin))});
  if (receive && receive->IsFunction()) {
    pages_[frame->GetIdentifier().ToString()] = {context, receive, origin};
  }
}

void PageScriptHandler::OnContextReleased(CefRefPtr<CefBrowser> browser,
                                          CefRefPtr<CefFrame> frame,
                                          CefRefPtr<CefV8Context> context) {
  // The next page of the frame may have its context already.
  const auto page = pages_.find(frame->GetIdentifier().ToString());
  if (page != pages_.end() && page->second.context->IsSame(context)) {
    pages_.erase(page);
  }
}

bool PageScriptHandler::OnProcessMessageReceived(
    CefRefPtr<CefBrowser> browser,
    CefRefPtr<CefFrame> frame,
    CefProcessId source_process,
    CefRefPtr<CefProcessMessage> message) {
  if (message->GetName().ToString() != kPageMessage) return false;
  const auto found = pages_.find(frame->GetIdentifier().ToString());
  if (found == pages_.end()) return true;
  const Page page = found->second;
  CefRefPtr<CefListValue> arguments = message->GetArgumentList();
  const bool fill = arguments->GetString(0).ToString() == "fill";
  // Checked out here: in there the page could be listening.
  if (fill && arguments->GetString(3).ToString() != page.origin) return true;
  page.context->Enter();
  CefV8ValueList values = {CefV8Value::CreateString(arguments->GetString(0)),
                           CefV8Value::CreateString(arguments->GetString(1))};
  if (fill) values.push_back(CefV8Value::CreateString(arguments->GetString(2)));
  page.receive->ExecuteFunction(nullptr, values);
  page.context->Exit();
  return true;
}
