#include "search_suggestions.h"

#include <QCoreApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPointer>
#include <QRegularExpression>
#include <QUrl>

#include "url_util.h"

namespace {

constexpr int kDelay = 60;        // ms, while more keys are coming
constexpr int kGiveUp = 1500;     // ms
constexpr size_t kMaxAnswer = 256 * 1024;
constexpr int kMaxText = 100;

class Transfer : public CefURLRequestClient {
 public:
  explicit Transfer(std::function<void(const QByteArray&)> done)
      : done_(std::move(done)) {}

  void OnRequestComplete(CefRefPtr<CefURLRequest> request) override {
    CefRefPtr<CefResponse> response = request->GetResponse();
    const bool fine = request->GetRequestStatus() == UR_SUCCESS && response &&
                      response->GetStatus() == 200;
    done_(fine ? data_ : QByteArray());
  }
  void OnUploadProgress(CefRefPtr<CefURLRequest>, int64_t, int64_t) override {}
  void OnDownloadProgress(CefRefPtr<CefURLRequest>, int64_t, int64_t) override {
  }
  void OnDownloadData(CefRefPtr<CefURLRequest> request, const void* data,
                      size_t size) override {
    if (static_cast<size_t>(data_.size()) + size > kMaxAnswer) {
      request->Cancel();
      return;
    }
    data_.append(static_cast<const char*>(data), static_cast<qsizetype>(size));
  }
  bool GetAuthCredentials(bool, const CefString&, int, const CefString&,
                          const CefString&,
                          CefRefPtr<CefAuthCallback>) override {
    return false;
  }

 private:
  const std::function<void(const QByteArray&)> done_;
  QByteArray data_;
  IMPLEMENT_REFCOUNTING(Transfer);
};

QString Address(const QString& text, const QString& engine) {
  // For tests, which must not ask anyone.
  const QString own = qEnvironmentVariable("CB_SUGGEST_URL");
  const QString base =
      !own.isEmpty() ? own
      : engine == "naver"
          ? "https://ac.search.naver.com/nx/"
            "ac?st=100&r_format=json&r_enc=UTF-8&q_enc=UTF-8&q="
      : engine == "bing"
          ? "https://api.bing.com/qsonhs.aspx?mkt=ko-KR&q="
          : "https://www.google.com/complete/"
            "search?client=chrome&ie=utf-8&oe=utf-8&q=";
  return base + QString::fromLatin1(QUrl::toPercentEncoding(text));
}

// Each engine answers in its own way.
QStringList Read(const QByteArray& answer) {
  QStringList found;
  const QJsonDocument json = QJsonDocument::fromJson(answer);
  if (json.isArray()) {  // Google: [text, [words], [], [], {types}]
    const QJsonArray words = json.array().at(1).toArray();
    const QJsonArray types =
        json.array().at(4).toObject().value("google:suggesttype").toArray();
    for (int i = 0; i < words.size(); ++i) {
      if (i < types.size() && types.at(i).toString() != "QUERY") continue;
      found.append(words.at(i).toString());
    }
  } else if (json.object().contains("AS")) {  // Bing
    for (const QJsonValue& part :
         json.object().value("AS").toObject().value("Results").toArray()) {
      for (const QJsonValue& line : part.toObject().value("Suggests").toArray()) {
        found.append(line.toObject().value("Txt").toString());
      }
    }
  } else {  // Naver: {items: [[[word], [word]]]}
    for (const QJsonValue& part : json.object().value("items").toArray()) {
      for (const QJsonValue& line : part.toArray()) {
        found.append(line.toArray().at(0).toString());
      }
    }
  }
  for (QString& word : found) word = word.simplified().left(kMaxText);
  found.removeAll(QString());
  found.removeDuplicates();
  return found;
}

}  // namespace

SearchSuggestions::SearchSuggestions(QObject* parent) : QObject(parent) {
  delay_.setSingleShot(true);
  delay_.callOnTimeout(this, &SearchSuggestions::send);
  give_up_.setSingleShot(true);
  give_up_.callOnTimeout(this, &SearchSuggestions::cancel);
}

bool SearchSuggestions::mayAsk(const QString& text) {
  const QString typed = text.trimmed();
  if (typed.isEmpty() || typed.size() > kMaxText || LooksLikeUrl(typed)) {
    return false;
  }
  static const QRegularExpression kScheme(
      QStringLiteral("^[a-zA-Z][a-zA-Z0-9+.-]*:"));
  if (typed.contains('@') || typed.contains('/') || typed.contains('\\') ||
      kScheme.match(typed).hasMatch()) {
    return false;
  }
  // "192.168.0" and "intranet.exam" are on their way to being an address.
  return typed.contains(' ') || !typed.contains('.');
}

void SearchSuggestions::ask(
    const QString& text, const QString& engine,
    std::function<void(const QStringList& found)> done) {
  cancel();
  text_ = text.trimmed();
  engine_ = engine;
  done_ = std::move(done);
  delay_.start(kDelay);
}

void SearchSuggestions::cancel() {
  delay_.stop();
  give_up_.stop();
  done_ = nullptr;
  if (CefRefPtr<CefURLRequest> request = std::exchange(request_, nullptr)) {
    request->Cancel();
  }
}

void SearchSuggestions::send() {
  CefRefPtr<CefRequest> request = CefRequest::Create();
  request->SetURL(Address(text_, engine_).toStdString());
  request->SetMethod("GET");
  // Without the flag for it, neither cookies nor logins go along.
  request->SetFlags(UR_FLAG_NO_RETRY_ON_5XX);
  give_up_.start(kGiveUp);
  request_ = CefURLRequest::Create(
      request,
      new Transfer([self = QPointer(this), text = text_](const QByteArray& data) {
        if (!self || !self->done_ || self->text_ != text || data.isEmpty()) {
          return;
        }
        const auto done = std::exchange(self->done_, nullptr);
        self->give_up_.stop();
        self->request_ = nullptr;
        done(Read(data));
      }),
      nullptr);
}
