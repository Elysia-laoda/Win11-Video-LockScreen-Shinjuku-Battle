#include "log.h"

#include <stdio.h>
#include <stdarg.h>
#include <string.h>

namespace lv {
namespace {

constexpr wchar_t kDirName[] = L"LogonVideo";

// ProgramData is always defined for both SYSTEM and interactive users, but we
// fall back rather than trust it, because a wrong path here would silently
// discard the only diagnostics we have at the logon screen.
bool ResolveUnderProgramData(const wchar_t* leaf, wchar_t* out, size_t cch) {
  wchar_t base[MAX_PATH] = {};
  DWORD n = GetEnvironmentVariableW(L"ProgramData", base, MAX_PATH);
  if (n == 0 || n >= MAX_PATH) {
    wcscpy_s(base, L"C:\\ProgramData");
  }
  if (leaf && *leaf) {
    return swprintf_s(out, cch, L"%s\\%s\\%s", base, kDirName, leaf) > 0;
  }
  return swprintf_s(out, cch, L"%s\\%s", base, kDirName) > 0;
}

bool EnsureDir(const wchar_t* path) {
  if (CreateDirectoryW(path, nullptr)) return true;
  return GetLastError() == ERROR_ALREADY_EXISTS;
}

}  // namespace

bool GetDataDir(wchar_t* out, size_t cch) {
  return ResolveUnderProgramData(nullptr, out, cch);
}

bool GetLogDir(wchar_t* out, size_t cch) {
  return ResolveUnderProgramData(L"logs", out, cch);
}

void Log(const wchar_t* channel, const wchar_t* fmt, ...) {
  wchar_t dir[MAX_PATH] = {};
  if (!GetDataDir(dir, MAX_PATH)) return;
  EnsureDir(dir);
  if (!GetLogDir(dir, MAX_PATH)) return;
  EnsureDir(dir);

  wchar_t path[MAX_PATH] = {};
  if (swprintf_s(path, L"%s\\%s.log", dir, channel) <= 0) return;

  // OPEN_ALWAYS + append: multiple processes and sessions write here, and the
  // contents are only ever inspected by a human.
  HANDLE h = CreateFileW(path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE,
                         nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (h == INVALID_HANDLE_VALUE) return;

  SYSTEMTIME st = {};
  GetLocalTime(&st);

  wchar_t body[1024] = {};
  va_list ap;
  va_start(ap, fmt);
  _vsnwprintf_s(body, _TRUNCATE, fmt, ap);
  va_end(ap);

  DWORD session = 0;
  ProcessIdToSessionId(GetCurrentProcessId(), &session);

  wchar_t line[1400] = {};
  int len = swprintf_s(line, L"%04u-%02u-%02u %02u:%02u:%02u.%03u pid=%lu tid=%lu session=%lu | %s\r\n",
                       st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond,
                       st.wMilliseconds, GetCurrentProcessId(), GetCurrentThreadId(),
                       session, body);
  if (len <= 0) {
    CloseHandle(h);
    return;
  }

  // UTF-8 with a byte-order mark, not UTF-16.
  //
  // The log used to be written as UTF-16LE with no BOM, which every text tool
  // then read as single-byte characters: "Get-Content", "Select-String",
  // "grep" and Notepad all showed the lines spaced out and misdecoded. A log
  // that needs a flag to be read is a log nobody reads. The BOM is written
  // once, when the file is created, which is what makes the reader pick UTF-8
  // without being told.
  LARGE_INTEGER size = {};
  if (GetFileSizeEx(h, &size) && size.QuadPart == 0) {
    DWORD written = 0;
    const BYTE bom[3] = {0xEF, 0xBB, 0xBF};
    WriteFile(h, bom, sizeof(bom), &written, nullptr);
  }

  char utf8[4096] = {};
  const int bytes = WideCharToMultiByte(CP_UTF8, 0, line, len, utf8, sizeof(utf8), nullptr, nullptr);
  if (bytes > 0) {
    DWORD written = 0;
    WriteFile(h, utf8, (DWORD)bytes, &written, nullptr);
  }
  CloseHandle(h);
}

}  // namespace lv
