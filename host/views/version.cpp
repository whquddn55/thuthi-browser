#include "version.h"

#include <QVersionNumber>

namespace {
// The test of the update makes a later version of a finished program by
// changing the number in the file. Hence the words in front of it to find it
// by, and volatile: a number the compiler has copied elsewhere would stay.
constexpr char kWords[] = "thuthi-browser version ";
const volatile char kVersion[] = "thuthi-browser version " THB_VERSION;
}  // namespace

QString AppVersion() {
  QString version;
  for (size_t i = sizeof(kWords) - 1; kVersion[i]; ++i) {
    version += QLatin1Char(kVersion[i]);
  }
  return version;
}

bool IsLaterVersion(const QString& a, const QString& b) {
  return QVersionNumber::fromString(a) > QVersionNumber::fromString(b);
}
