#pragma once

// Appends a line to 3DConsoleBridge.log next to the program, or in the temp
// folder when that can't be written. Started anew each time the program runs.
void Log(const char *format, ...);
