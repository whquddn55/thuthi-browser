#include "url_util.h"

#include <QHostAddress>
#include <QRegularExpression>
#include <QUrl>

namespace {

struct HostPort {
  QString host;
  bool has_port = false;
};

HostPort SplitHost(const QString& raw) {
  static const QRegularExpression kEnd(QStringLiteral("[/?#]"));
  QString authority = raw.section(kEnd, 0, 0);
  HostPort out;
  if (authority.startsWith('[')) {
    const int close = authority.indexOf(']');
    out.host = authority.mid(1, close - 1);
    out.has_port = close > 0 && authority.mid(close + 1).startsWith(':');
    return out;
  }
  static const QRegularExpression kPort(QStringLiteral(":(\\d{1,5})$"));
  const QRegularExpressionMatch m = kPort.match(authority);
  if (m.hasMatch() && m.captured(1).toInt() <= 65535) {
    out.has_port = true;
    authority.chop(m.capturedLength());
  }
  out.host = authority;
  return out;
}

bool IsIpLiteral(const QString& host) {
  // QHostAddress accepts shorthand such as "1.2"; require a full IPv4.
  static const QRegularExpression kV4(
      QStringLiteral("^\\d{1,3}(\\.\\d{1,3}){3}$"));
  if (kV4.match(host).hasMatch()) return !QHostAddress(host).isNull();
  return host.contains(':') && !QHostAddress(host).isNull();
}

bool IsLocalHost(const HostPort& hp) {
  return hp.host.compare("localhost", Qt::CaseInsensitive) == 0 ||
         hp.host.endsWith(".localhost", Qt::CaseInsensitive) ||
         IsIpLiteral(hp.host) ||
         (hp.has_port && !hp.host.isEmpty() && !hp.host.contains('.'));
}

bool HasScheme(const QString& raw) {
  static const QRegularExpression kHierarchical(
      QStringLiteral("^[a-zA-Z][a-zA-Z0-9+.-]*://"));
  static const QRegularExpression kOpaque(QStringLiteral(
      "^(about|data|blob|javascript|view-source|mailto|chrome|thb):"),
      QRegularExpression::CaseInsensitiveOption);
  return kHierarchical.match(raw).hasMatch() || kOpaque.match(raw).hasMatch();
}

}  // namespace

QString NormalizeUrl(const QString& raw) {
  const QString text = raw.trimmed();
  if (text.isEmpty() || HasScheme(text)) return text;
  if (text.startsWith('/')) return QUrl::fromLocalFile(text).toString();
  return (IsLocalHost(SplitHost(text)) ? "http://" : "https://") + text;
}

bool LooksLikeUrl(const QString& raw) {
  const QString text = raw.trimmed();
  if (text.isEmpty()) return false;
  if (HasScheme(text)) return true;
  static const QRegularExpression kSpace(QStringLiteral("\\s"));
  if (text.contains(kSpace)) return false;
  if (text.startsWith('/')) return text.size() > 1;
  const HostPort hp = SplitHost(text);
  if (IsLocalHost(hp)) return true;
  // A dotted name whose last label could be a TLD ("example.com", "한글.한국").
  static const QRegularExpression kDomain(QStringLiteral(
      "^([\\p{L}\\p{N}_-]+\\.)+[\\p{L}][\\p{L}\\p{N}-]+$"),
      QRegularExpression::UseUnicodePropertiesOption);
  return kDomain.match(hp.host).hasMatch();
}

QString SearchUrl(const QString& query, const QString& engine) {
  const QString q = QString::fromLatin1(QUrl::toPercentEncoding(query));
  if (engine == "google") return "https://www.google.com/search?q=" + q;
  if (engine == "naver") {
    return "https://search.naver.com/search.naver?query=" + q;
  }
  return "https://www.bing.com/search?q=" + q;
}

QString ResolveAddressInput(const QString& raw, const QString& engine) {
  const QString text = raw.trimmed();
  if (text.isEmpty()) return QString();
  return LooksLikeUrl(text) ? NormalizeUrl(text) : SearchUrl(text, engine);
}
