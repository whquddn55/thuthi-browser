#include "linux_codecs.h"

#include <dlfcn.h>
#include <unistd.h>

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QProcess>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>

#include "app.h"

void GetCodecs(char* argv[]) {
  // Of the engine's FFmpeg, when that is a file of its own.
  using Find = const void* (*)(int);
  const auto find =
      reinterpret_cast<Find>(dlsym(RTLD_DEFAULT, "avcodec_find_decoder"));
  constexpr int kH264 = 27;  // AV_CODEC_ID_H264
  if (!find || find(kH264)) return;

  const QStringList script{QCoreApplication::applicationDirPath() +
                           "/get-codecs.sh"};
  // Versions before 0.7.1 do not get them when they update. So the first start
  // waits, once: without a connection it would be slow every time.
  QFile tried(ProfileDir() + "/codecs-tried");
  if (!tried.exists() && QDir().mkpath(ProfileDir()) &&
      tried.open(QIODevice::WriteOnly)) {
    tried.close();
    QProcess get;
    get.setProcessChannelMode(QProcess::ForwardedChannels);
    get.start("/bin/sh", script);
    if (!get.waitForFinished(15000)) {
      get.kill();
      get.waitForFinished();
    } else if (get.exitStatus() == QProcess::NormalExit &&
               get.exitCode() == 0) {
      execv(qPrintable(QCoreApplication::applicationFilePath()), argv);
    }
  }
  QProcess::startDetached("/bin/sh", script);
}

// Canonical's FFmpeg is built for glibc 2.38 and takes these from it, the same
// functions under a new name. Older systems get them from here: the program
// itself is where names are looked up first.
#if !__GLIBC_PREREQ(2, 38)
#pragma GCC visibility push(default)
extern "C" {
long __isoc23_strtol(const char* text, char** end, int base) {
  return strtol(text, end, base);
}
unsigned long __isoc23_strtoul(const char* text, char** end, int base) {
  return strtoul(text, end, base);
}
long long __isoc23_strtoll(const char* text, char** end, int base) {
  return strtoll(text, end, base);
}
unsigned long long __isoc23_strtoull(const char* text, char** end, int base) {
  return strtoull(text, end, base);
}
int __isoc23_sscanf(const char* text, const char* format, ...) {
  va_list arguments;
  va_start(arguments, format);
  const int count = vsscanf(text, format, arguments);
  va_end(arguments);
  return count;
}
}
#pragma GCC visibility pop
#endif
