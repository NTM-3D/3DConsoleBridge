#include "Log.h"

#include <cstdarg>
#include <cstdio>
#include <mutex>
#include <vector>
#include <windows.h>

namespace {
std::mutex g_lock;
FILE *g_file = nullptr;
std::vector<std::string> g_early; // for the case that the log is turned on later
} // namespace

std::wstring BesideProgram(const wchar_t *name) {
  std::wstring path(32768, L'\0'); // the longest that Windows allows
  path.resize(GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size())));
  return path.substr(0, path.find_last_of(L"\\/") + 1) + name;
}

bool SetLogging(bool on) {
  std::lock_guard<std::mutex> guard(g_lock);
  if (g_file)
    fclose(g_file);
  g_file = on ? _wfopen(BesideProgram(L"3DConsoleBridge.log").c_str(), L"w") : nullptr;
  if (g_file) {
    for (const std::string &line : g_early)
      fputs(line.c_str(), g_file);
    fflush(g_file);
  }
  return !on || g_file;
}

void Log(const char *format, ...) {
  std::lock_guard<std::mutex> guard(g_lock);
  if (!g_file && g_early.size() >= 1000)
    return;
  SYSTEMTIME t;
  GetLocalTime(&t);
  char line[1024];
  const int start = snprintf(line, sizeof(line), "%02d:%02d:%02d.%03d  ", t.wHour, t.wMinute,
                             t.wSecond, t.wMilliseconds);
  va_list args;
  va_start(args, format);
  vsnprintf(line + start, sizeof(line) - start, format, args);
  va_end(args);
  const std::string text = std::string(line) + "\n";
  if (g_early.size() < 1000)
    g_early.push_back(text);
  if (g_file) {
    fputs(text.c_str(), g_file);
    fflush(g_file);
  }
}
