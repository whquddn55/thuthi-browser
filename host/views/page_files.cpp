#include "page_files.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonObject>
#include <QUrl>
#include <algorithm>
#include <cmath>

#include "all_tabs.h"
#include "ask_engine.h"
#include "browser_tab.h"
#include "browser_tabs.h"
#include "user_data.h"

namespace {

// Pictures larger than this come out empty.
constexpr double kLongest = 16000;

void Finish(DownloadEntry entry, bool ok) {
  entry.state = ok ? "completed" : "failed";
  AllTabs::instance()->updateDownload(entry, nullptr);
}

bool Write(const DownloadEntry& entry, const QByteArray& data) {
  QFile file(entry.path);
  return !data.isEmpty() && file.open(QIODevice::WriteOnly) &&
         file.write(data) == data.size();
}

class PdfDone : public CefPdfPrintCallback {
 public:
  explicit PdfDone(DownloadEntry entry) : entry_(std::move(entry)) {}
  void OnPdfPrintFinished(const CefString& path, bool ok) override {
    Finish(entry_, ok);
  }

 private:
  const DownloadEntry entry_;
  IMPLEMENT_REFCOUNTING(PdfDone);
};

void TakePicture(CefRefPtr<CefBrowser> browser, const DownloadEntry& entry,
                 CefRefPtr<CefDictionaryValue> how,
                 std::function<void(const QByteArray&)> picture) {
  how->SetString("format", "png");
  AskEngine(browser, "Page.captureScreenshot", how,
            [entry, picture](const std::optional<QJsonObject>& result) {
              const QByteArray png =
                  result ? QByteArray::fromBase64(
                               result->value("data").toString().toLatin1())
                         : QByteArray();
              const bool ok = Write(entry, png);
              Finish(entry, ok);
              if (ok && picture) picture(png);
            });
}

}  // namespace

const char* SuffixOf(PageFile kind) {
  switch (kind) {
    case PageFile::kPdf:
      return ".pdf";
    case PageFile::kPage:
      return ".mhtml";
    default:
      return ".png";
  }
}

QString FreePathFor(const BrowserTab* tab, PageFile kind) {
  QString raw = tab->title().trimmed();
  if (raw.isEmpty()) raw = QUrl(tab->url()).host();
  QString name;
  for (const QChar c : std::as_const(raw)) {
    name.append(c.isLetterOrNumber() || c == ' ' || c == '-' || c == '_' ? c
                                                                         : '_');
  }
  name = name.simplified().left(80).trimmed();
  if (name.isEmpty()) name = "page";
  const QDir dir(DownloadsDir());
  const QString suffix = QLatin1String(SuffixOf(kind));
  QString path = dir.filePath(name + suffix);
  for (int n = 1; QFileInfo::exists(path); ++n) {
    path = dir.filePath(QStringLiteral("%1 (%2)%3").arg(name).arg(n).arg(suffix));
  }
  return path;
}

void SavePageFile(BrowserTab* tab, PageFile kind, const QString& path,
                  std::function<void(const QByteArray&)> picture) {
  CefRefPtr<CefBrowser> browser = tab->browser();
  if (!browser) return;
  // Those of the engine count up from 1.
  static qint64 next_id = -1;
  DownloadEntry entry;
  entry.id = next_id--;
  entry.is_private = tab->manager()->isPrivate();
  entry.name = QFileInfo(path).fileName();
  entry.path = path;
  entry.state = "in_progress";
  AllTabs::instance()->updateDownload(entry, tab->manager());

  CefRefPtr<CefDictionaryValue> how = CefDictionaryValue::Create();
  switch (kind) {
    case PageFile::kPdf: {
      CefPdfPrintSettings settings;
      settings.print_background = true;
      browser->GetHost()->PrintToPDF(path.toStdString(), settings,
                                     new PdfDone(entry));
      break;
    }
    case PageFile::kPage:
      how->SetString("format", "mhtml");
      AskEngine(browser, "Page.captureSnapshot", how,
                [entry](const std::optional<QJsonObject>& result) {
                  Finish(entry,
                         result && Write(entry, result->value("data")
                                                    .toString()
                                                    .toUtf8()));
                });
      break;
    case PageFile::kPicture:
      TakePicture(browser, entry, how, picture);
      break;
    case PageFile::kLongPicture:
      AskEngine(
          browser, "Page.getLayoutMetrics", nullptr,
          [browser, entry, how,
           picture](const std::optional<QJsonObject>& result) {
            const QJsonObject size =
                result ? result->value("cssContentSize").toObject()
                       : QJsonObject();
            const double height = size.value("height").toDouble();
            if (height <= 0) {
              Finish(entry, false);
              return;
            }
            DownloadEntry noted = entry;
            if (height > kLongest) {
              noted.note = QStringLiteral("페이지가 길어 위쪽만 담음");
            }
            CefRefPtr<CefDictionaryValue> clip = CefDictionaryValue::Create();
            clip->SetDouble("x", 0);
            clip->SetDouble("y", 0);
            clip->SetDouble("width", size.value("width").toDouble());
            clip->SetDouble("height", std::min(height, kLongest));
            clip->SetDouble("scale", 1);
            how->SetDictionary("clip", clip);
            how->SetBool("captureBeyondViewport", true);
            TakePicture(browser, noted, how, picture);
          });
      break;
  }
}
