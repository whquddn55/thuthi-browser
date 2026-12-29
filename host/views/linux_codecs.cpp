#include "linux_codecs.h"

#include <dlfcn.h>

#include <QCoreApplication>
#include <QProcess>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>

void GetCodecs() {
  // Of the engine's FFmpeg, when that is a file of its own.
  using Find = const void* (*)(int);
  const auto find =
      reinterpret_cast<Find>(dlsym(RTLD_DEFAULT, "avcodec_find_decoder"));
  constexpr int kH264 = 27;  // AV_CODEC_ID_H264
  if (!find || find(kH264)) return;
  QProcess::startDetached(
      "/bin/sh", {QCoreApplication::applicationDirPath() + "/get-codecs.sh"});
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
