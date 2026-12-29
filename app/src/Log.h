#pragma once

#include <string>

// The path of a file in the program's own folder, the only place it writes to.
std::wstring BesideProgram(const wchar_t *name);

// Writes a line to 3DConsoleBridge.log while that is turned on.
void Log(const char *format, ...);

// The log starts anew each time it is turned on, with the first lines since the program
// started. Returns false if the file can't be written.
bool SetLogging(bool on);
