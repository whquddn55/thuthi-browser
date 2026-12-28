#pragma once

#include <QObject>
#include <QString>
#include <QStringList>
#include <QTimer>
#include <functional>

#include "include/cef_urlrequest.h"

// How a search that is being typed may go on, from the search engine. This is
// the only thing typed into the address bar that leaves the browser before
// Enter, and only if the setting is on. No cookies go along.
class SearchSuggestions : public QObject {
  Q_OBJECT

 public:
  explicit SearchSuggestions(QObject* parent);

  // Whether |text| is nothing but words to search for: no address, no part of
  // one, nothing with an account in it.
  static bool mayAsk(const QString& text);
  // |done| is called once, soon, unless something else is asked before. It is
  // not called when there is no answer.
  void ask(const QString& text, const QString& engine,
           std::function<void(const QStringList& found)> done);
  void cancel();

 private:
  void send();

  QString text_;
  QString engine_;
  std::function<void(const QStringList&)> done_;
  CefRefPtr<CefURLRequest> request_;
  QTimer delay_;
  QTimer give_up_;
};
