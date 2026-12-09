// Tes — starting with administrator rights. See admin.h.
#include "admin.h"
#include "crash.h"

#include <windows.h>
#include <sddl.h>

#include <cwchar>
#include <vector>

namespace {

const wchar_t* kRunKey = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
const wchar_t* kTaskName = L"Tes";

std::wstring SystemCommand(const std::wstring& args) {
    wchar_t dir[MAX_PATH];
    GetSystemDirectoryW(dir, MAX_PATH);
    return L"\"" + std::wstring(dir) + L"\\schtasks.exe\" " + args;
}

// Runs a command without a console window and waits for it.
bool RunHidden(const std::wstring& cmd, DWORD& exitCode) {
    STARTUPINFOW si{ sizeof(si) };
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION pi{};
    std::wstring line = cmd;
    if (!CreateProcessW(nullptr, line.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi))
        return false;
    WaitForSingleObject(pi.hProcess, 30000);
    GetExitCodeProcess(pi.hProcess, &exitCode);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return exitCode == 0;
}

std::wstring UserSid() {
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return {};
    DWORD size = 0;
    GetTokenInformation(token, TokenUser, nullptr, 0, &size);
    std::vector<BYTE> buf(size);
    std::wstring sid;
    if (GetTokenInformation(token, TokenUser, buf.data(), size, &size)) {
        LPWSTR text = nullptr;
        if (ConvertSidToStringSidW(((TOKEN_USER*)buf.data())->User.Sid, &text)) {
            sid = text;
            LocalFree(text);
        }
    }
    CloseHandle(token);
    return sid;
}

std::wstring XmlEscape(const std::wstring& s) {
    std::wstring out;
    for (wchar_t c : s) {
        switch (c) {
        case L'&': out += L"&amp;"; break;
        case L'<': out += L"&lt;"; break;
        case L'>': out += L"&gt;"; break;
        case L'"': out += L"&quot;"; break;
        default: out += c;
        }
    }
    return out;
}

// Writes the task XML to a temporary file (UTF-16, as Task Scheduler expects).
bool WriteTaskXml(const std::wstring& exe, const std::wstring& sid, std::wstring& path, std::wstring& error) {
    std::wstring xml =
        L"<?xml version=\"1.0\" encoding=\"UTF-16\"?>\r\n"
        L"<Task version=\"1.2\" xmlns=\"http://schemas.microsoft.com/windows/2004/02/mit/task\">\r\n"
        L"  <RegistrationInfo>\r\n"
        L"    <Description>Starts Tes with administrator rights so windows that run as administrator can be snapped.</Description>\r\n"
        L"  </RegistrationInfo>\r\n"
        L"  <Triggers>\r\n"
        L"    <LogonTrigger>\r\n"
        L"      <Enabled>true</Enabled>\r\n"
        L"    </LogonTrigger>\r\n"
        L"  </Triggers>\r\n"
        L"  <Principals>\r\n"
        L"    <Principal id=\"Author\">\r\n"
        L"      <UserId>" + XmlEscape(sid) + L"</UserId>\r\n"
        L"      <LogonType>InteractiveToken</LogonType>\r\n"
        L"      <RunLevel>HighestAvailable</RunLevel>\r\n"
        L"    </Principal>\r\n"
        L"  </Principals>\r\n"
        L"  <Settings>\r\n"
        L"    <MultipleInstancesPolicy>IgnoreNew</MultipleInstancesPolicy>\r\n"
        L"    <DisallowStartIfOnBatteries>false</DisallowStartIfOnBatteries>\r\n"
        L"    <StopIfGoingOnBatteries>false</StopIfGoingOnBatteries>\r\n"
        L"    <AllowHardTerminate>true</AllowHardTerminate>\r\n"
        L"    <StartWhenAvailable>false</StartWhenAvailable>\r\n"
        L"    <RunOnlyIfNetworkAvailable>false</RunOnlyIfNetworkAvailable>\r\n"
        L"    <IdleSettings>\r\n"
        L"      <StopOnIdleEnd>false</StopOnIdleEnd>\r\n"
        L"      <RestartOnIdle>false</RestartOnIdle>\r\n"
        L"    </IdleSettings>\r\n"
        L"    <AllowStartOnDemand>true</AllowStartOnDemand>\r\n"
        L"    <Enabled>true</Enabled>\r\n"
        L"    <Hidden>false</Hidden>\r\n"
        L"    <RunOnlyIfIdle>false</RunOnlyIfIdle>\r\n"
        L"    <WakeToRun>false</WakeToRun>\r\n"
        L"    <ExecutionTimeLimit>PT0S</ExecutionTimeLimit>\r\n"
        L"    <Priority>7</Priority>\r\n"
        L"  </Settings>\r\n"
        L"  <Actions Context=\"Author\">\r\n"
        L"    <Exec>\r\n"
        L"      <Command>" + XmlEscape(exe) + L"</Command>\r\n"
        L"    </Exec>\r\n"
        L"  </Actions>\r\n"
        L"</Task>\r\n";

    wchar_t dir[MAX_PATH];
    GetTempPathW(MAX_PATH, dir);
    path = std::wstring(dir) + L"tes-task-" + std::to_wstring(GetCurrentProcessId()) + L".xml";
    HANDLE f = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) {
        error = L"could not write a temporary file";
        return false;
    }
    const wchar_t bom = 0xFEFF;
    DWORD n = 0;
    BOOL ok = WriteFile(f, &bom, sizeof(bom), &n, nullptr) &&
              WriteFile(f, xml.data(), (DWORD)(xml.size() * sizeof(wchar_t)), &n, nullptr);
    CloseHandle(f);
    if (!ok) {
        DeleteFileW(path.c_str());
        error = L"could not write a temporary file";
    }
    return ok != FALSE;
}

// The running copy holds "Local\Tes.SingleInstance" until it exits. The new copy must wait for it,
// or it would see "Tes is already running" instead of taking over.
bool WaitForOldInstance(DWORD timeoutMs) {
    for (DWORD waited = 0; waited < timeoutMs; waited += 100) {
        HANDLE m = OpenMutexW(SYNCHRONIZE, FALSE, L"Local\\Tes.SingleInstance");
        if (!m) return true;
        CloseHandle(m);
        Sleep(100);
    }
    return false;
}

// Starts Tes as a child of this (elevated) process, so it keeps the administrator token.
bool StartElevated(const std::wstring& exe) {
    STARTUPINFOW si{ sizeof(si) };
    PROCESS_INFORMATION pi{};
    std::wstring line = L"\"" + exe + L"\"";
    if (!CreateProcessW(exe.c_str(), line.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) return false;
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return true;
}

// Asks the (normally running) Explorer to start Tes, which gives it a normal, non-elevated token.
bool StartUnelevated(const std::wstring& exe) {
    std::wstring params = L"\"" + exe + L"\"";
    return (INT_PTR)ShellExecuteW(nullptr, L"open", L"explorer.exe", params.c_str(), nullptr, SW_SHOWNORMAL) > 32;
}

}  // namespace

bool RunEntryExists() {
    wchar_t buf[MAX_PATH * 2];
    DWORD size = sizeof(buf);
    return RegGetValueW(HKEY_CURRENT_USER, kRunKey, L"Tes", RRF_RT_REG_SZ, nullptr, buf, &size) == ERROR_SUCCESS;
}

bool SetRunEntry(const std::wstring& exe, bool on) {
    HKEY k;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kRunKey, 0, KEY_SET_VALUE, &k) != ERROR_SUCCESS) return false;
    LSTATUS r;
    if (on) {
        std::wstring v = L"\"" + exe + L"\"";
        r = RegSetValueExW(k, L"Tes", 0, REG_SZ, (const BYTE*)v.c_str(), (DWORD)((v.size() + 1) * sizeof(wchar_t)));
    } else {
        r = RegDeleteValueW(k, L"Tes");
        if (r == ERROR_FILE_NOT_FOUND) r = ERROR_SUCCESS;
    }
    RegCloseKey(k);
    return r == ERROR_SUCCESS;
}

bool CreateAdminLogonTask(const std::wstring& exe, std::wstring& error) {
    std::wstring sid = UserSid();
    if (sid.empty()) {
        error = L"could not read the user account";
        return false;
    }
    std::wstring xmlPath;
    if (!WriteTaskXml(exe, sid, xmlPath, error)) return false;
    DWORD code = 0;
    bool ok = RunHidden(SystemCommand(L"/Create /TN \"" + std::wstring(kTaskName) + L"\" /XML \"" + xmlPath + L"\" /F"), code);
    DeleteFileW(xmlPath.c_str());
    if (!ok) error = L"Task Scheduler returned error " + std::to_wstring(code);
    return ok;
}

bool DeleteAdminTask(std::wstring& error) {
    DWORD code = 0;
    if (RunHidden(SystemCommand(L"/Delete /TN \"" + std::wstring(kTaskName) + L"\" /F"), code)) return true;
    // Deleting a task that isn't there is fine (first run, or already removed by hand).
    DWORD query = 0;
    if (!RunHidden(SystemCommand(L"/Query /TN \"" + std::wstring(kTaskName) + L"\""), query)) return true;
    error = L"Task Scheduler returned error " + std::to_wstring(code);
    return false;
}

bool RunSelfElevated(const std::wstring& exe, const std::wstring& args) {
    SHELLEXECUTEINFOW sei{ sizeof(sei) };
    sei.fMask = SEE_MASK_NOCLOSEPROCESS;
    sei.lpVerb = L"runas";
    sei.lpFile = exe.c_str();
    sei.lpParameters = args.c_str();
    sei.nShow = SW_SHOWNORMAL;
    if (!ShellExecuteExW(&sei)) return false;
    if (sei.hProcess) CloseHandle(sei.hProcess);
    return true;
}

bool RunAdminSetup(const std::wstring& cmdLine, const std::wstring& exe, const std::wstring& iniPath) {
    const wchar_t* at = wcsstr(cmdLine.c_str(), L"--admin-setup");
    if (!at) return false;
    bool enable = wcsstr(at, L"enable") != nullptr;
    bool keepAutostart = wcsstr(at, L"auto=1") != nullptr;
    std::wstring error;

    if (enable) {
        bool ok = CreateAdminLogonTask(exe, error);
        if (ok) {
            WritePrivateProfileStringW(L"tes", L"run_as_admin", L"1", iniPath.c_str());
            WritePrivateProfileStringW(L"tes", L"start_with_windows", L"1", iniPath.c_str());
            SetRunEntry(exe, false);  // one autostart entry only: the task
        } else {
            // Keep Tes usable with the rights it has now, and keep Start with Windows as it was.
            WritePrivateProfileStringW(L"tes", L"run_as_admin", L"0", iniPath.c_str());
            WritePrivateProfileStringW(L"tes", L"start_with_windows", keepAutostart ? L"1" : L"0", iniPath.c_str());
            SetRunEntry(exe, keepAutostart);
            MessageBoxW(nullptr,
                        (L"Tes could not register the elevated startup task (" + error +
                         L").\n\nTes keeps running with administrator rights for now, but will not start elevated at logon.")
                            .c_str(),
                        L"Tes", MB_ICONWARNING);
        }
    } else {
        if (!DeleteAdminTask(error)) {
            // Removing the task failed: keep everything as it is, and stay elevated rather than
            // leaving a task behind that would start a second copy at the next logon.
            MessageBoxW(nullptr,
                        (L"Tes could not remove the elevated startup task (" + error +
                         L").\n\nTes keeps running with administrator rights.")
                            .c_str(),
                        L"Tes", MB_ICONWARNING);
            CrashLog(L"admin-setup: disable failed, %s", error.c_str());
            if (WaitForOldInstance(15000)) StartElevated(exe);
            return true;
        }
        WritePrivateProfileStringW(L"tes", L"run_as_admin", L"0", iniPath.c_str());
        bool autostart = GetPrivateProfileIntW(L"tes", L"start_with_windows", 1, iniPath.c_str()) != 0;
        SetRunEntry(exe, autostart);
    }

    CrashLog(L"admin-setup: %s, %s", enable ? L"enable" : L"disable", error.empty() ? L"ok" : error.c_str());
    if (!WaitForOldInstance(15000)) {
        CrashLog(L"admin-setup: the old instance is still running, not starting a new one");
        return true;
    }
    if (!(enable ? StartElevated(exe) : StartUnelevated(exe)))
        CrashLog(L"admin-setup: could not start Tes again, error %lu", GetLastError());
    return true;
}
