// Tes — lifecycle logging and crash reporting. See crash.h.
#include "crash.h"

#include <windows.h>
#include <dbghelp.h>
#include <shlobj.h>

#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <string>
#include <utility>
#include <vector>

static std::wstring g_dir;
static std::wstring g_logPath;
static std::wstring g_crashDir;

static std::wstring LocalAppData() {
    wchar_t* p = nullptr;
    std::wstring out;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &p))) {
        out = p;
        CoTaskMemFree(p);
    }
    if (out.empty()) {
        wchar_t buf[MAX_PATH];
        if (GetEnvironmentVariableW(L"LOCALAPPDATA", buf, MAX_PATH)) out = buf;
    }
    return out;
}

static void Stamp(wchar_t* buf, unsigned n) {
    SYSTEMTIME t;
    GetLocalTime(&t);
    swprintf_s(buf, n, L"%04d-%02d-%02d %02d:%02d:%02d", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
}

void CrashLog(const wchar_t* fmt, ...) {
    if (g_logPath.empty()) return;
    wchar_t body[1024];
    va_list a;
    va_start(a, fmt);
    _vsnwprintf_s(body, _TRUNCATE, fmt, a);
    va_end(a);
    wchar_t ts[32];
    Stamp(ts, 32);
    FILE* f = nullptr;
    if (_wfopen_s(&f, g_logPath.c_str(), L"a") != 0) return;
    fwprintf_s(f, L"[%s] %s\r\n", ts, body);
    fclose(f);
}

// Keep only the newest 5 minidumps.
static void PruneOldDumps() {
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((g_crashDir + L"\\tes-*.dmp").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    std::vector<std::pair<FILETIME, std::wstring>> found;
    do {
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
            found.push_back({ fd.ftCreationTime, g_crashDir + L"\\" + fd.cFileName });
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    std::sort(found.begin(), found.end(),
              [](const auto& a, const auto& b) { return CompareFileTime(&a.first, &b.first) < 0; });
    for (size_t i = 0; i + 5 < found.size(); ++i) DeleteFileW(found[i].second.c_str());
}

static void WriteMiniDump(EXCEPTION_POINTERS* ep) {
    if (g_crashDir.empty()) return;
    SYSTEMTIME t;
    GetLocalTime(&t);
    wchar_t name[64];
    swprintf_s(name, 64, L"tes-%04d%02d%02d-%02d%02d%02d.dmp", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
    std::wstring path = g_crashDir + L"\\" + name;
    FILE* f = nullptr;
    if (_wfopen_s(&f, path.c_str(), L"wb") != 0) return;
    MINIDUMP_EXCEPTION_INFORMATION ei{};
    ei.ThreadId = GetCurrentThreadId();
    ei.ExceptionPointers = ep;
    ei.ClientPointers = FALSE;
    BOOL ok = MiniDumpWriteDump(GetCurrentProcess(), GetCurrentProcessId(), (HANDLE)f,
                                (MINIDUMP_TYPE)(MiniDumpWithFullMemory | MiniDumpWithHandleData),
                                ep ? &ei : nullptr, nullptr, nullptr);
    fclose(f);
    if (!ok) DeleteFileW(path.c_str());
}

static LONG WINAPI CrashFilter(EXCEPTION_POINTERS* ep) {
    DWORD code = ep && ep->ExceptionRecord ? ep->ExceptionRecord->ExceptionCode : 0;
    const void* addr = ep && ep->ExceptionRecord ? ep->ExceptionRecord->ExceptionAddress : nullptr;
    CrashLog(L"CRASH: unhandled exception code=0x%08X at %p", code, addr);
    WriteMiniDump(ep);
    return EXCEPTION_EXECUTE_HANDLER;
}

static void CrashTerminate() {
    CrashLog(L"CRASH: uncaught C++ exception (std::terminate)");
    WriteMiniDump(nullptr);
    _Exit(3);
}

static std::wstring SentinelPath() { return g_dir + L"\\intentional-exit"; }

void CrashMarkIntentionalExit() {
    if (g_dir.empty()) return;
    wchar_t ts[32];
    Stamp(ts, 32);
    FILE* f = nullptr;
    if (_wfopen_s(&f, SentinelPath().c_str(), L"w") == 0) {
        fwprintf_s(f, L"intentional exit at %s\r\n", ts);
        fclose(f);
    }
}

void CrashClearIntentionalExit() { DeleteFileW(SentinelPath().c_str()); }

void CrashInit() {
    std::wstring base = LocalAppData();
    if (base.empty()) return;
    g_dir = base + L"\\Tes";
    CreateDirectoryW(g_dir.c_str(), nullptr);
    g_logPath = g_dir + L"\\tes.log";
    g_crashDir = g_dir + L"\\crashes";
    CreateDirectoryW(g_crashDir.c_str(), nullptr);
    PruneOldDumps();
    SetUnhandledExceptionFilter(CrashFilter);
    std::set_terminate(CrashTerminate);
}
