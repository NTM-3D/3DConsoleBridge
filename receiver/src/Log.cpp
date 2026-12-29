#include "Log.h"

#include <cstdarg>
#include <cstdio>
#include <mutex>
#include <string>
#include <windows.h>

namespace {
FILE *OpenLog() {
  wchar_t path[MAX_PATH] = {};
  GetModuleFileNameW(nullptr, path, MAX_PATH);
  std::wstring file(path);
  file = file.substr(0, file.find_last_of(L"\\/") + 1) + L"3DConsoleBridge.log";
  if (FILE *f = _wfopen(file.c_str(), L"w"))
    return f;
  GetTempPathW(MAX_PATH, path);
  return _wfopen((std::wstring(path) + L"3DConsoleBridge.log").c_str(), L"w");
}
} // namespace

void Log(const char *format, ...) {
  static std::mutex lock;
  std::lock_guard<std::mutex> guard(lock);
  static FILE *file = OpenLog();
  if (!file)
    return;
  SYSTEMTIME t;
  GetLocalTime(&t);
  fprintf(file, "%02d:%02d:%02d.%03d  ", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds);
  va_list args;
  va_start(args, format);
  vfprintf(file, format, args);
  va_end(args);
  fputc('\n', file);
  fflush(file);
}
