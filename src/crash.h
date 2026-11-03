// Tes — lifecycle logging and crash reporting.
//
// %LOCALAPPDATA%\Tes\tes.log records start, stop (and why), reloads and crashes.
// Unhandled exceptions and uncaught C++ exceptions are written as minidumps into
// %LOCALAPPDATA%\Tes\crashes (the newest 5 are kept).
#pragma once

// Creates the data dirs and installs the crash handlers. Call once at startup.
void CrashInit();

// Appends one timestamped line to tes.log. Safe to call from a crash handler.
void CrashLog(const wchar_t* fmt, ...);

// Records that the user intentionally quit, so the watchdog does not restart Tes
// until the next logon (when the sentinel is removed).
void CrashMarkIntentionalExit();

// Clears the intentional-exit mark. Called when the app starts for real.
void CrashClearIntentionalExit();
