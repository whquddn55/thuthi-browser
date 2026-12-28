#include "ask_engine.h"

#include <QCoreApplication>
#include <QJsonDocument>

#include "include/cef_devtools_message_observer.h"

namespace {

class Answer : public CefDevToolsMessageObserver {
 public:
  using Done = std::function<void(const std::optional<QJsonObject>&)>;

  static void ask(CefRefPtr<CefBrowser> browser, const char* method,
                  CefRefPtr<CefDictionaryValue> params, Done done) {
    CefRefPtr<Answer> answer = new Answer(std::move(done));
    answer->registration_ =
        browser->GetHost()->AddDevToolsMessageObserver(answer);
    const int id =
        browser->GetHost()->ExecuteDevToolsMethod(0, method, params);
    answer->id_ = id;
    if (id == 0) answer->finish(std::nullopt);
  }

  void OnDevToolsMethodResult(CefRefPtr<CefBrowser> browser, int message_id,
                              bool success, const void* result,
                              size_t result_size) override {
    // Some are answered before the call returns.
    if (id_ && message_id != id_) return;
    if (!success) {
      finish(std::nullopt);
      return;
    }
    finish(QJsonDocument::fromJson(
               QByteArray(static_cast<const char*>(result),
                          static_cast<qsizetype>(result_size)))
               .object());
  }
  void OnDevToolsAgentDetached(CefRefPtr<CefBrowser> browser) override {
    finish(std::nullopt);
  }

 private:
  explicit Answer(Done done) : done_(std::move(done)) {}

  void finish(const std::optional<QJsonObject>& result) {
    if (!done_) return;
    // Not from inside the call, which is still using this observer.
    QMetaObject::invokeMethod(
        QCoreApplication::instance(),
        [self = CefRefPtr<Answer>(this), done = std::exchange(done_, nullptr),
         result]() {
          self->registration_ = nullptr;
          done(result);
        },
        Qt::QueuedConnection);
  }

  int id_ = 0;
  Done done_;
  CefRefPtr<CefRegistration> registration_;

  IMPLEMENT_REFCOUNTING(Answer);
};

}  // namespace

void AskEngine(CefRefPtr<CefBrowser> browser, const char* method,
               CefRefPtr<CefDictionaryValue> params,
               std::function<void(const std::optional<QJsonObject>&)> done) {
  Answer::ask(browser, method, params, std::move(done));
}
