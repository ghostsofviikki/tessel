// Running Tes with administrator rights, needed to move elevated windows (UIPI blocks a normal
// process from moving them with SetWindowPos).
#pragma once
#include <string>

// HKCU\...\Run entry, used when Tes starts without administrator rights.
bool RunEntryExists();
bool SetRunEntry(const std::wstring& exe, bool on);

// A Task Scheduler logon task is the only way to start elevated without a UAC prompt at logon.
bool CreateAdminLogonTask(const std::wstring& exe, std::wstring& error);
bool DeleteAdminTask(std::wstring& error);

// Starts this exe with the "runas" verb (a UAC prompt when Tes is not already elevated).
bool RunSelfElevated(const std::wstring& exe, const std::wstring& args);

// Entry point for "tes.exe --admin-setup enable|disable". Runs in the elevated copy, changes
// the logon task, then starts Tes again (elevated after enable, normally after disable).
// A command line with no --admin-setup is ignored (returns false).
bool RunAdminSetup(const std::wstring& cmdLine, const std::wstring& exe, const std::wstring& iniPath);
