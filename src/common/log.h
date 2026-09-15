// Minimal append-only logger shared by the provider and the overlay.
//
// The provider runs inside LogonUI.exe, so this file must not depend on
// anything beyond kernel32 and must never throw, allocate unboundedly, or
// block. Every failure path is best-effort: logging must never be the reason
// the logon screen breaks.
#pragma once

#include <windows.h>

namespace lv {

// Writes one line to <ProgramData>\LogonVideo\logs\<channel>.log.
// Safe to call from DllMain-adjacent code; no CRT allocation of consequence.
void Log(const wchar_t* channel, const wchar_t* fmt, ...);

// Absolute path of the log directory. Empty when ProgramData cannot be
// resolved (never expected on a real Windows install).
bool GetLogDir(wchar_t* out, size_t cch);

// Absolute path of <ProgramData>\LogonVideo. Used by install/uninstall too.
bool GetDataDir(wchar_t* out, size_t cch);

}  // namespace lv
