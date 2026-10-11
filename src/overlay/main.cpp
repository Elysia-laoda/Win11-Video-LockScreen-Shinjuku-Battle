// overlay.exe -- renders a video fullscreen with D3D11 + DirectComposition.
//
// Why this shape:
//
//   * DirectComposition rather than plain D3D presentation, because the target
//     is the logon screen, which is composited by DWM. A swap chain handed to
//     DComp is composited the same way an ordinary window is, so no driver
//     trickery is needed to be visible before a user is signed in.
//
//   * Media Foundation decoding into system memory rather than DXVA. Hardware
//     decode availability is exactly the kind of thing that differs between a
//     signed-in desktop and the logon desktop, so the software-decode path is
//     the one that behaves the same in both. At 720p/22.5fps the per-frame
//     upload is ~3.7 MB, which is not worth optimising away.
//
//   * No CRT-dependent code in the frame path beyond what is statically linked,
//     for the same reason the provider links the CRT statically.
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include <windows.h>
#include <shellapi.h>
#include <mmsystem.h>
#include <d2d1.h>
#include <d3d11.h>
#include <dxgi1_2.h>
#include <dcomp.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mferror.h>

#include <time.h>

#include <algorithm>
#include <random>
#include <stdio.h>
#include <string>
#include <vector>

// Writing the emergency-stop flag on Ctrl+Alt+F11.
#pragma comment(lib, "advapi32.lib")
// PlaySound, for the audio-path experiment.
#pragma comment(lib, "winmm.lib")

#include "../common/log.h"
#include "audio.h"

// The logging helper lives in lv; this file's own code is in an anonymous
// namespace, so bring the name in rather than qualifying every call.
using lv::Log;

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "dcomp.lib")
#pragma comment(lib, "mfplat.lib")
#pragma comment(lib, "mfreadwrite.lib")
#pragma comment(lib, "mfuuid.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "shell32.lib")

namespace {

constexpr wchar_t kChannel[] = L"overlay";

// Monitor enumeration has to use a file-scope callback: EnumDisplayMonitors
// takes a plain function pointer, and capturing the index in a lambda would
// require a captureless conversion we do not need.
struct FindMonitor {
  int index;      // zero-based monitor index requested
  int seen;       // running count during enumeration
  HMONITOR found;
};

BOOL CALLBACK EnumMonitorProc(HMONITOR h, HDC, LPRECT, LPARAM param) {
  FindMonitor* find = (FindMonitor*)param;
  if (find->seen == find->index) {
    find->found = h;
    return FALSE;  // stop enumerating
  }
  find->seen++;
  return TRUE;
}

bool FindMediaWav(wchar_t* out, size_t cch) {
  WIN32_FIND_DATAW found = {};
  HANDLE search = FindFirstFileW(L"C:\\Windows\\Media\\*.wav", &found);
  if (search == INVALID_HANDLE_VALUE) return false;
  swprintf_s(out, cch, L"C:\\Windows\\Media\\%s", found.cFileName);
  FindClose(search);
  return true;
}

// The one place the video-to-screen fit is decided.
//
// Both the live composition and the still-image export call this, because the
// two are only interchangeable if they agree about the camera: the OS shows its
// own picture before the scene composites and again after it leaves, and a
// still that frames the video differently makes that switch visible.
float FitScale(unsigned videoWidth, unsigned videoHeight, float monW, float monH) {
  float scale = monW / (float)videoWidth;
  const float byHeight = monH / (float)videoHeight;
  if (byHeight < scale) scale = byHeight;
  return scale;
}

// The rect of the monitor the scene is to cover: 0 means the primary one.
RECT TargetMonitorRect(int monitorIndex) {
  RECT target = {};
  MONITORINFO mi = {};
  mi.cbSize = sizeof(mi);
  HMONITOR mon = nullptr;
  if (monitorIndex > 0) {
    FindMonitor find = {monitorIndex - 1, 0, nullptr};
    EnumDisplayMonitors(nullptr, nullptr, &EnumMonitorProc, (LPARAM)&find);
    mon = find.found;
    if (!mon) {
      Log(kChannel, L"monitor %d not present; using primary", monitorIndex);
    }
  }
  if (!mon) mon = MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY);
  if (GetMonitorInfoW(mon, &mi)) {
    target = mi.rcMonitor;
  } else {
    target = {0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN)};
  }
  return target;
}

// Bilinear resample of one BGRA frame onto a black canvas, at the same scale
// and offsets the live composition uses. Rows are top-down, matching the frame
// the decoder hands us.
// How good a frame would look as a still: bright and colourful beats dark and
// flat, which is the whole difference between a usable lock screen image and a
// rectangle of black. Sampled coarsely -- this ranks frames, it does not
// measure them.
double ScoreFrame(const BYTE* src, int srcStride, int srcW, int srcH) {
  double luma = 0.0;
  int colourful = 0;
  int n = 0;
  for (int y = 0; y < srcH; y += 8) {
    const BYTE* row = src + (size_t)y * srcStride;
    for (int x = 0; x < srcW; x += 8) {
      const BYTE b = row[(size_t)x * 4 + 0];
      const BYTE g = row[(size_t)x * 4 + 1];
      const BYTE r = row[(size_t)x * 4 + 2];
      luma += (0.114 * b + 0.587 * g + 0.299 * r);
      const int mx = r > g ? (r > b ? r : b) : (g > b ? g : b);
      const int mn = r < g ? (r < b ? r : b) : (g < b ? g : b);
      if (mx - mn > 30) colourful++;
      n++;
    }
  }
  if (n == 0) return 0.0;
  luma /= n;
  return luma + 80.0 * ((double)colourful / (double)n);
}

void ComposeStill(BYTE* dst, int dstStride, int dstW, int dstH, const BYTE* src, int srcStride,
                  int srcW, int srcH, float scale, float offsetX, float offsetY) {
  for (int y = 0; y < dstH; ++y) {
    memset(dst + (size_t)y * dstStride, 0, (size_t)dstW * 4);
  }
  if (scale <= 0.0f || srcW <= 0 || srcH <= 0) return;

  const int x0 = (int)(offsetX + 0.5f);
  const int y0 = (int)(offsetY + 0.5f);
  const int outW = (int)((float)srcW * scale + 0.5f);
  const int outH = (int)((float)srcH * scale + 0.5f);

  for (int y = 0; y < outH; ++y) {
    const int dy = y0 + y;
    if (dy < 0 || dy >= dstH) continue;
    float sy = ((float)y + 0.5f) / scale - 0.5f;
    int iy = (int)sy;
    float fy = sy - (float)iy;
    if (iy < 0) {
      iy = 0;
      fy = 0.0f;
    }
    int iy2 = iy + 1;
    if (iy2 > srcH - 1) iy2 = srcH - 1;

    BYTE* drow = dst + (size_t)dy * dstStride;
    for (int x = 0; x < outW; ++x) {
      const int dx = x0 + x;
      if (dx < 0 || dx >= dstW) continue;
      float sx = ((float)x + 0.5f) / scale - 0.5f;
      int ix = (int)sx;
      float fx = sx - (float)ix;
      if (ix < 0) {
        ix = 0;
        fx = 0.0f;
      }
      int ix2 = ix + 1;
      if (ix2 > srcW - 1) ix2 = srcW - 1;

      const BYTE* p00 = src + (size_t)iy * srcStride + (size_t)ix * 4;
      const BYTE* p10 = src + (size_t)iy * srcStride + (size_t)ix2 * 4;
      const BYTE* p01 = src + (size_t)iy2 * srcStride + (size_t)ix * 4;
      const BYTE* p11 = src + (size_t)iy2 * srcStride + (size_t)ix2 * 4;
      BYTE* d = drow + (size_t)dx * 4;
      for (int c = 0; c < 3; ++c) {
        const float top = (float)p00[c] + ((float)p10[c] - (float)p00[c]) * fx;
        const float bottom = (float)p01[c] + ((float)p11[c] - (float)p01[c]) * fx;
        d[c] = (BYTE)(top + (bottom - top) * fy + 0.5f);
      }
      d[3] = 255;
    }
  }
}

// Plays a Windows .wav through winmm, looping, alongside the XAudio2 stream.
//
// This exists to answer one question that no amount of reasoning settles:
// whether *any* audio from a process on the logon screen reaches the speakers.
// XAudio2 and winmm take different paths through the audio stack, so playing
// both at once separates "our audio path is wrong" from "nothing is audible
// here at all". If the wav is heard, the fix is to switch APIs; if neither is
// heard, the boundary belongs to the environment and the feature should run
// silent at the logon screen by design rather than by accident.
void PlayTestSound() {
  wchar_t wav[MAX_PATH] = {};
  if (!FindMediaWav(wav, MAX_PATH)) {
    Log(kChannel, L"test sound: no .wav found in C:\\Windows\\Media");
    return;
  }
  BOOL ok = PlaySoundW(wav, nullptr, SND_ASYNC | SND_LOOP | SND_FILENAME | SND_NODEFAULT);
  Log(kChannel, L"test sound: PlaySound('%s') -> %d (winmm path, not XAudio2)", wav, ok ? 1 : 0);
}

// Returns true if any key or mouse button has been pressed since the previous
// call.
//
// GetLastInputInfo is deliberately not used for this. It reports one timestamp
// for all input, so pure mouse movement is indistinguishable from a keypress --
// and on a lock screen that meant the scene vanished whenever the mouse was
// nudged. The low bit of GetAsyncKeyState is "pressed since the last call",
// which gives real edge detection, and movement has no virtual key at all so it
// is excluded by construction.
//
// The whole range is scanned even after a hit is found: the low bit is only
// cleared for keys that are actually queried, so skipping would leave stale
// edges to fire later.
// One pass over the key table, used for every question about input in this
// frame, because GetAsyncKeyState clears the low bit when it is read: asking
// twice in one frame means the second asker sees nothing.
//
// "ctrl", "alt" and "f11" are true when the key is down *or* was pressed since
// the last pass. Down alone is what a person produces (they hold a chord), but
// an injected chord can arrive as three separate events that a 45 ms frame loop
// never samples together -- and the escape hatch has to work for both.
struct InputSample {
  bool any = false;   // something was pressed since the last pass
  bool ctrl = false;
  bool alt = false;
  bool f11 = false;
  wchar_t keys[160] = {};  // the edge-triggering virtual keys, for the log
};

InputSample SampleInput() {
  InputSample s;
  size_t used = 0;
  for (int vk = 0x01; vk <= 0xFE; ++vk) {
    const SHORT state = GetAsyncKeyState(vk);
    const bool edge = (state & 0x0001) != 0;
    const bool down = (state & 0x8000) != 0;
    if (edge) {
      s.any = true;
      if (used + 8 < ARRAYSIZE(s.keys)) {
        used += swprintf_s(s.keys + used, ARRAYSIZE(s.keys) - used, L"%s0x%02X",
                           used ? L"," : L"", vk);
      }
    }
    if (!edge && !down) continue;
    // Both the generic and the left/right specific virtual keys, because which
    // one carries the state depends on the keyboard and on how the key arrived.
    if (vk == VK_CONTROL || vk == VK_LCONTROL || vk == VK_RCONTROL) s.ctrl = true;
    if (vk == VK_MENU || vk == VK_LMENU || vk == VK_RMENU) s.alt = true;
    if (vk == VK_F11) s.f11 = true;
  }
  return s;
}

// Minutes the emergency stop parks the scene for when HoldMinutes is unset.
constexpr DWORD kDefaultHoldMinutes = 15;

DWORD ReadRegistryDword(const wchar_t* name, DWORD fallback) {
  DWORD value = 0;
  DWORD cb = sizeof(value);
  if (RegGetValueW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\LogonVideo", name, RRF_RT_REG_DWORD, nullptr,
                   &value, &cb) != ERROR_SUCCESS) {
    return fallback;
  }
  return value;
}

// The emergency stop stands the scene down for a while, then lets it come back
// on its own.
//
// It used to write the permanent HKLM\SOFTWARE\LogonVideo\Disabled flag, and
// that flag means exactly what its name says. The consequence showed up in use:
// a single press of Ctrl+Alt+F11 during a test silenced the scene at every
// later boot and every later lock, permanently, with the only trace sitting in
// one log line. On a machine whose whole point is that the picture is simply
// there, a panic button must not be a one-way door.
//
// Ctrl+Alt+F11 therefore parks the scene for HoldMinutes (default 15). The
// permanent switch still exists and is untouched by this path: scripts\disable.cmd
// sets Disabled, scripts\enable.cmd clears it, scripts\status.cmd reports both.
void SetEmergencyHold() {
  DWORD minutes = ReadRegistryDword(L"HoldMinutes", kDefaultHoldMinutes);
  if (minutes < 1) minutes = 1;
  if (minutes > 1440) minutes = 1440;

  HKEY key = nullptr;
  if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\LogonVideo", 0, nullptr, 0, KEY_SET_VALUE,
                      nullptr, &key, nullptr) != ERROR_SUCCESS) {
    Log(kChannel, L"emergency stop: could not open the registry key to park for %u minutes",
        minutes);
    return;
  }
  // Unix seconds in a QWORD: any script can read it and subtract, and the value
  // survives a reboot without piling up other state.
  LARGE_INTEGER until = {};
  until.QuadPart = (LONGLONG)time(nullptr) + (LONGLONG)minutes * 60;
  RegSetValueExW(key, L"HoldUntil", 0, REG_QWORD, (const BYTE*)&until.QuadPart,
                 sizeof(until.QuadPart));
  RegCloseKey(key);
  Log(kChannel,
      L"emergency stop: scene parked for %u minutes (HoldUntil=%lld); it returns by itself -- "
      L"use scripts\\disable.cmd for a permanent off",
      minutes, (long long)until.QuadPart);
}

struct Options {
  // The playlist, in the order given. --file may repeat; --order random
  // shuffles these once at startup, and the shuffled order is logged.
  std::vector<std::wstring> files;
  std::wstring desktop;       // empty = whatever desktop the process starts on
  std::wstring saveFirstFrame;  // optional: write the first decoded frame as .bmp
  std::wstring extractStill;    // optional: write a screen-sized still, then exit
  int stillWidth = 0;   // canvas for --extract-still; 0 = ask the monitor
  int stillHeight = 0;
  bool stillScan = false;  // pick the best-looking frame instead of the first
  int monitor = 0;
  int seekMs = 0;       // skip this far into the stream before presenting
  bool mute = false;    // decode audio but send it nowhere audible
  bool testSound = false;  // diagnostic: also play a wav via winmm
  DWORD parentPid = 0;  // the logon UI's pid; when it exits, so do we
  int handbackSeconds = 0;  // unconditional safety handback; 0 = auto (two passes)
  int restoreAfterMs = 3000;  // input hides the scene; it returns after this much quiet
  int runSeconds = 0;   // 0 = until dismissed
  int runFrames = 0;    // 0 = until dismissed
  int logEveryFrames = 30;
  bool randomOrder = false;   // shuffle the playlist before playing it
  bool exitWhenDone = false;  // after the last entry, hand the screen back
  bool loopPlaylist = false;  // repeat the whole playlist instead of ending
};

void LogHr(const wchar_t* what, HRESULT hr) {
  Log(kChannel, L"%s failed hr=0x%08X", what, (unsigned)hr);
}

bool ParseArgs(int argc, wchar_t** argv, Options* o) {
  for (int i = 1; i < argc; ++i) {
    std::wstring a = argv[i];
    auto next = [&](std::wstring* out) -> bool {
      if (i + 1 >= argc) return false;
      *out = argv[++i];
      return true;
    };
    if (a == L"--file") {
      // Repeatable: every --file adds one playlist entry, in the order given.
      std::wstring v;
      if (!next(&v)) return false;
      o->files.push_back(v);
    } else if (a == L"--desktop") {
      if (!next(&o->desktop)) return false;
    } else if (a == L"--save-first-frame") {
      if (!next(&o->saveFirstFrame)) return false;
    } else if (a == L"--extract-still") {
      if (!next(&o->extractStill)) return false;
    } else if (a == L"--still-scan") {
      // Frame 0 of a video is often a fade-in, and a lock screen showing a
      // black rectangle is worse than no still at all. With this, several
      // positions are sampled and the brightest, most coloured frame wins.
      o->stillScan = true;
    } else if (a == L"--still-size") {
      // WxH. Needed because the still may be baked from a session that has no
      // display of its own (session 0 over WinRM), where the monitor rectangle
      // this process can see is a placeholder rather than the real screen.
      std::wstring v;
      if (!next(&v)) return false;
      unsigned w = 0, h = 0;
      if (swscanf_s(v.c_str(), L"%ux%u", &w, &h) != 2 || w == 0 || h == 0) {
        Log(kChannel, L"--still-size takes WxH, not '%s'", v.c_str());
        return false;
      }
      o->stillWidth = (int)w;
      o->stillHeight = (int)h;
    } else if (a == L"--order") {
      // random | listed. The provider forwards HKLM\SOFTWARE\LogonVideo\PlayOrder.
      std::wstring v;
      if (!next(&v)) return false;
      if (_wcsicmp(v.c_str(), L"random") == 0) {
        o->randomOrder = true;
      } else if (_wcsicmp(v.c_str(), L"listed") == 0) {
        o->randomOrder = false;
      } else {
        Log(kChannel, L"--order takes 'random' or 'listed', not '%s'", v.c_str());
        return false;
      }
    } else if (a == L"--exit-when-done") {
      // After the last entry has played, hand the screen back instead of
      // looping. This is the playlist's whole point: two clips, then done.
      o->exitWhenDone = true;
      o->loopPlaylist = false;
    } else if (a == L"--loop") {
      o->loopPlaylist = true;
      o->exitWhenDone = false;
    } else if (a == L"--monitor") {
      std::wstring v;
      if (!next(&v)) return false;
      o->monitor = _wtoi(v.c_str());
    } else if (a == L"--seek-ms") {
      std::wstring v;
      if (!next(&v)) return false;
      o->seekMs = _wtoi(v.c_str());
    } else if (a == L"--handback-seconds") {
      // A blunt safety net, independent of input detection: however wrong the
      // rest of this program is, the screen comes back after this long.
      std::wstring v;
      if (!next(&v)) return false;
      o->handbackSeconds = _wtoi(v.c_str());
    } else if (a == L"--test-sound") {
      // Diagnostic: also play a Windows .wav through winmm, to tell a broken
      // audio path from an environment where nothing is audible.
      o->testSound = true;
    } else if (a == L"--parent-pid") {
      std::wstring v;
      if (!next(&v)) return false;
      o->parentPid = (DWORD)_wtoi(v.c_str());
    } else if (a == L"--restore-after-ms") {
      // How long the scene stays out of the way after input. 0 means "never
      // come back", i.e. the old dismiss-and-exit behaviour.
      std::wstring v;
      if (!next(&v)) return false;
      o->restoreAfterMs = _wtoi(v.c_str());
    } else if (a == L"--mute") {
      // The logon screen should be silent: audio before authentication is a
      // security and expectation problem, not a feature. The decode path is
      // still exercised so the log distinguishes muted from broken.
      o->mute = true;
    } else if (a == L"--seconds") {
      std::wstring v;
      if (!next(&v)) return false;
      o->runSeconds = _wtoi(v.c_str());
    } else if (a == L"--frames") {
      std::wstring v;
      if (!next(&v)) return false;
      o->runFrames = _wtoi(v.c_str());
    } else if (a == L"--log-every") {
      std::wstring v;
      if (!next(&v)) return false;
      o->logEveryFrames = _wtoi(v.c_str());
      if (o->logEveryFrames <= 0) o->logEveryFrames = 30;
    } else {
      Log(kChannel, L"unknown argument: %s", a.c_str());
      return false;
    }
  }
  return !o->files.empty();
}

// ---------------------------------------------------------------------------
// Attach to a named desktop. Must happen before this thread creates any window,
// and the caller needs the access rights for that desktop -- a normal user
// process cannot open "Winlogon"; only a process already running inside the
// logon screen can.
// ---------------------------------------------------------------------------
bool AttachToDesktop(const std::wstring& name) {
  if (name.empty()) return true;

  HDESK desk = OpenDesktopW(name.c_str(), 0, FALSE,
                            DESKTOP_READOBJECTS | DESKTOP_WRITEOBJECTS | DESKTOP_CREATEWINDOW |
                                DESKTOP_SWITCHDESKTOP | DESKTOP_ENUMERATE | GENERIC_ALL);
  if (!desk) {
    Log(kChannel, L"OpenDesktop('%s') failed err=%lu", name.c_str(), GetLastError());
    return false;
  }
  if (!SetThreadDesktop(desk)) {
    Log(kChannel, L"SetThreadDesktop('%s') failed err=%lu", name.c_str(), GetLastError());
    CloseDesktop(desk);
    return false;
  }
  Log(kChannel, L"attached to desktop '%s'", name.c_str());
  return true;
}

void WriteBmp(const std::wstring& path, const BYTE* bgra, UINT width, UINT height) {
  const UINT rowBytes = width * 4;
  const UINT imageBytes = rowBytes * height;
  const UINT headerBytes = 14 + 40;

  HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                         FILE_ATTRIBUTE_NORMAL, nullptr);
  if (h == INVALID_HANDLE_VALUE) {
    Log(kChannel, L"WriteBmp: cannot open %s err=%lu", path.c_str(), GetLastError());
    return;
  }

  BYTE fileHeader[14] = {'B', 'M'};
  UINT fileSize = headerBytes + imageBytes;
  memcpy(fileHeader + 2, &fileSize, 4);
  UINT pixelOffset = headerBytes;
  memcpy(fileHeader + 10, &pixelOffset, 4);

  BYTE infoHeader[40] = {};
  UINT hdrSize = 40;
  memcpy(infoHeader + 0, &hdrSize, 4);
  LONG w = (LONG)width, hgt = (LONG)height;
  memcpy(infoHeader + 4, &w, 4);
  memcpy(infoHeader + 8, &hgt, 4);
  WORD planes = 1, bpp = 32;
  memcpy(infoHeader + 12, &planes, 2);
  memcpy(infoHeader + 14, &bpp, 2);
  memcpy(infoHeader + 20, &imageBytes, 4);

  DWORD written = 0;
  WriteFile(h, fileHeader, 14, &written, nullptr);
  WriteFile(h, infoHeader, 40, &written, nullptr);
  // Bottom-up BMP: DIB rows run bottom-to-top, and our frame is already
  // top-down, so emit the scanlines in reverse.
  for (LONG y = (LONG)height - 1; y >= 0; --y) {
    WriteFile(h, bgra + (size_t)y * rowBytes, rowBytes, &written, nullptr);
  }
  CloseHandle(h);
  Log(kChannel, L"wrote first frame to %s (%ux%u, %u bytes)", path.c_str(), width, height,
      imageBytes);
}

// ---------------------------------------------------------------------------
class Overlay {
 public:
  ~Overlay() { Cleanup(); }

  bool Init(const Options& opt) {
    m_opt = opt;
    m_playlist = opt.files;

    // Every entry is opened once before anything is shown, so a playlist that
    // cannot be played fails at startup with a log line rather than halfway
    // through a lock screen.
    if (!ScanPlaylist()) return false;

    // Shuffled once here and written to the log: a random order that cannot be
    // read back is indistinguishable from a bug the next time it is seen.
    if (m_opt.randomOrder && m_playlist.size() > 1) {
      std::mt19937 rng((unsigned)GetTickCount64());
      std::shuffle(m_playlist.begin(), m_playlist.end(), rng);
    }
    wchar_t order[2048] = {};
    for (size_t i = 0; i < m_playlist.size(); ++i) {
      if (i) wcscat_s(order, L" -> ");
      wcscat_s(order, m_playlist[i].c_str());
    }
    Log(kChannel, L"playlist: %zu entries, order=%s, exitWhenDone=%d, total %lld ms: %s",
        m_playlist.size(), m_opt.randomOrder ? L"random" : L"listed", m_opt.exitWhenDone ? 1 : 0,
        (long long)m_totalDurationMs, order);

    m_index = 0;
    if (!OpenVideo(m_playlist[0])) return false;

    // Started after the video type is negotiated, and deliberately not part of
    // the success path: a machine with no working output device still shows the
    // picture. Failure is recorded in the log and nothing else changes.
    m_audio.Start(m_reader, m_opt.mute);

    D3D_FEATURE_LEVEL level = {};
    const D3D_FEATURE_LEVEL wanted[] = {D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1,
                                        D3D_FEATURE_LEVEL_10_0};
    HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr,
                                   D3D11_CREATE_DEVICE_BGRA_SUPPORT, wanted,
                                   ARRAYSIZE(wanted), D3D11_SDK_VERSION, &m_d3d, &level,
                                   &m_ctx);
    if (FAILED(hr)) {
      // A software rasteriser is a poor substitute but it is the difference
      // between a picture and a black screen on a machine with no usable GPU,
      // which is a real possibility on the logon desktop.
      Log(kChannel, L"hardware D3D11 unavailable (hr=0x%08X); trying WARP", (unsigned)hr);
      hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                             wanted, ARRAYSIZE(wanted), D3D11_SDK_VERSION, &m_d3d, &level, &m_ctx);
      if (FAILED(hr)) {
        LogHr(L"D3D11CreateDevice(WARP)", hr);
        return false;
      }
      m_warp = true;
    }
    Log(kChannel, L"D3D11 device ok featureLevel=0x%04X warp=%d", (unsigned)level, m_warp ? 1 : 0);

    if (!CreateWindowAndComposition()) return false;
    if (!BuildPipeline()) return false;

    WatcherOnParent();

    m_startTick = GetTickCount64();
    return true;
  }

  // Ends this process the moment the logon UI does.
  //
  // This is the reliable form of "my turn is over". Polling whether our desktop
  // is still the displayed one depends on OpenInputDesktop succeeding, and when
  // it fails there is no way to tell "still visible" from "cannot check" -- the
  // earlier attempt treated that as "still visible" and so never exited. The
  // parent handle has no such ambiguity: the logon UI launched us, and when it
  // goes away the wait returns. Deterministic, and no polling.
  void WatcherOnParent() {
    if (m_opt.parentPid == 0) {
      Log(kChannel, L"no parent pid supplied; parent-exit watch disabled");
      return;
    }
    HANDLE parent = OpenProcess(SYNCHRONIZE, FALSE, m_opt.parentPid);
    if (!parent) {
      Log(kChannel, L"OpenProcess(parent %lu) failed err=%lu; watch disabled", m_opt.parentPid,
          GetLastError());
      return;
    }
    Log(kChannel, L"watching parent pid %lu; this process ends when it does", m_opt.parentPid);

    struct Watch { HANDLE handle; };
    Watch* watch = new (std::nothrow) Watch{parent};
    if (!watch) return;
    // The thread parameter is a captureless lambda; the handle is carried in
    // the struct rather than captured, because a capturing lambda cannot be
    // used as a thread entry point.
    CreateThread(
        nullptr, 0,
        [](LPVOID param) -> DWORD {
          Watch* w = (Watch*)param;
          WaitForSingleObject(w->handle, INFINITE);
          Log(kChannel, L"parent process ended (logon UI gone); exiting so no audio "
                        L"outlives the picture");
          // Deliberately abrupt: the point is to stop feeding audio to a device
          // nobody is watching, and every write to the log is already flushed.
          // ExitProcess is declared noreturn, so this lambda needs no return
          // statement: control cannot reach the end of it. (An explicit
          // "return 0" here is dead code and MSVC says so -- and the build is
          // meant to be silent.)
          ExitProcess(0);
        },
        watch, 0, nullptr);
  }

  int Run() {
    bool savedFirstFrame = m_opt.saveFirstFrame.empty();
    const double frameDurationMs = m_frameDurationMs;
    ULONGLONG nextDue = GetTickCount64();
    int framesPresented = 0;
    m_lastInputTick = GetTickCount64();

    Log(kChannel, L"run start: entry 1/%zu %ux%u %.3f fps exitWhenDone=%d (seconds=%d frames=%d)",
        m_playlist.size(), m_videoWidth, m_videoHeight, m_fps, m_opt.exitWhenDone ? 1 : 0,
        m_opt.runSeconds, m_opt.runFrames);

    while (!m_quit) {
      if (!PumpMessages()) break;

      // While hidden nothing is decoded or queued, so no sound is produced for
      // a picture nobody can see. "Audio with no video" was an observed symptom
      // with no explanation in the logs; keeping the two in lockstep removes
      // that possibility from this side of the problem entirely.
      if (!m_hidden) {
        if (!DecodeAndPresent()) break;
        ++framesPresented;

        // Audio follows the picture, never the other way round.
        m_audio.Pump(m_lastTimestampMs);
      }
      if (m_resyncPacing) {
        nextDue = GetTickCount64();
        m_resyncPacing = false;
      }

      if (!savedFirstFrame && !m_opt.saveFirstFrame.empty() && m_lastFrameBgra) {
        WriteBmp(m_opt.saveFirstFrame, m_lastFrameBgra, m_videoWidth, m_videoHeight);
        savedFirstFrame = true;
      }

      if (framesPresented % m_opt.logEveryFrames == 0) {
        Log(kChannel, L"presented %d frames (last ts=%lld ms)", framesPresented,
            (long long)(m_lastTimestampMs));
      }

      if (m_opt.runFrames > 0 && framesPresented >= m_opt.runFrames) {
        Log(kChannel, L"frame budget reached (%d)", m_opt.runFrames);
        break;
      }
      if (m_opt.runSeconds > 0 &&
          GetTickCount64() - m_startTick >= (ULONGLONG)m_opt.runSeconds * 1000) {
        Log(kChannel, L"time budget reached (%d s)", m_opt.runSeconds);
        break;
      }

      // Pace against the frame timestamps. The first frame is presented
      // immediately so the screen is never blank longer than necessary.
      nextDue += (ULONGLONG)frameDurationMs;
      ULONGLONG now = GetTickCount64();
      if (nextDue > now) Sleep((DWORD)(nextDue - now));
    }

    if (m_emergencyStop) SetEmergencyHold();

    Log(kChannel, L"run end: decoded=%d presented=%d presentFailures=%d audioActive=%d "
                  L"audioSubmitted=%lld audioSamplesPlayed=%llu audioQueuedMs=%lld audioStatus=%s exit=%s",
        framesPresented, m_presentOk, m_presentFailures, m_audio.active() ? 1 : 0,
        m_audio.submitted(), m_audio.samplesPlayed(), m_audio.queuedMs(), m_audio.status(),
        m_emergencyStop ? L"emergency-stop"
                        : (!m_exitReason.empty() ? m_exitReason.c_str()
                                                 : (m_quit ? L"dismissed" : L"budget")));
    return framesPresented > 0 ? 0 : 2;
  }

 private:
  // --- video ---------------------------------------------------------------

  // Opens every playlist entry once, purely to find out whether it opens and
  // how long it is. Nothing is drawn from these reads; the caller reopens the
  // first entry for playback.
  //
  // Doing this up front is what turns "the second clip is missing or corrupt"
  // into a startup failure with a log line, instead of a lock screen that goes
  // black one clip in.
  bool ScanPlaylist() {
    for (size_t i = 0; i < m_playlist.size(); ++i) {
      if (!OpenVideo(m_playlist[i])) {
        Log(kChannel, L"playlist entry %zu cannot be opened: %s", i + 1, m_playlist[i].c_str());
        return false;
      }
      m_durations.push_back(m_durationMs);
      m_totalDurationMs += m_durationMs;
      Log(kChannel, L"playlist entry %zu/%zu: %s (%ux%u, %.3f fps, %lld ms)", i + 1,
          m_playlist.size(), m_playlist[i].c_str(), m_videoWidth, m_videoHeight, m_fps,
          (long long)m_durationMs);
    }
    if (m_reader) {
      m_reader->Release();
      m_reader = nullptr;
    }
    return true;
  }

  // Opens one source file and negotiates its output type. Called once per
  // playlist entry, plus once more for the first entry when playback starts.
  bool OpenVideo(const std::wstring& path) {
    if (m_reader) {
      m_reader->Release();
      m_reader = nullptr;
    }

    HRESULT hr = MFStartup(MF_VERSION, MFSTARTUP_LITE);
    if (FAILED(hr)) {
      LogHr(L"MFStartup", hr);
      return false;
    }
    m_mfStarted = true;

    IMFAttributes* attrs = nullptr;
    hr = MFCreateAttributes(&attrs, 2);
    if (FAILED(hr)) {
      LogHr(L"MFCreateAttributes", hr);
      return false;
    }
    // Advanced video processing lets the source reader hand us RGB32 directly,
    // so no colour-conversion code of our own is in the path.
    attrs->SetUINT32(MF_SOURCE_READER_ENABLE_ADVANCED_VIDEO_PROCESSING, TRUE);
    attrs->SetUINT32(MF_READWRITE_ENABLE_HARDWARE_TRANSFORMS, FALSE);

    hr = MFCreateSourceReaderFromURL(path.c_str(), attrs, &m_reader);
    attrs->Release();
    if (FAILED(hr)) {
      LogHr(L"MFCreateSourceReaderFromURL", hr);
      return false;
    }

    // Reset what the previous entry left behind, so a failed negotiation
    // cannot inherit the last file's geometry.
    m_videoWidth = 0;
    m_videoHeight = 0;
    m_fps = 0.0;
    m_durationMs = 0;

    IMFMediaType* out = nullptr;
    if (SUCCEEDED(MFCreateMediaType(&out))) {
      out->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
      out->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32);
      hr = m_reader->SetCurrentMediaType((DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, nullptr, out);
      out->Release();
      if (FAILED(hr)) {
        LogHr(L"SetCurrentMediaType(RGB32)", hr);
        return false;
      }
    }

    IMFMediaType* actual = nullptr;
    if (SUCCEEDED(m_reader->GetCurrentMediaType((DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, &actual))) {
      MFGetAttributeSize(actual, MF_MT_FRAME_SIZE, &m_videoWidth, &m_videoHeight);
      UINT32 num = 0, den = 0;
      if (SUCCEEDED(MFGetAttributeRatio(actual, MF_MT_FRAME_RATE, &num, &den)) && num > 0) {
        m_fps = (double)num / (double)den;
      }
      // Log the negotiated type: this is the first thing to check if the
      // picture is wrong rather than absent. Data1 is logged as hex because the
      // FourCC packs into it and the bytes are usually not printable.
      GUID sub = {};
      actual->GetGUID(MF_MT_SUBTYPE, &sub);
      LONG stride = 0;
      MFGetStrideForBitmapInfoHeader(sub.Data1, m_videoWidth, &stride);
      Log(kChannel, L"negotiated output: %ux%u fps=%.3f subtype.Data1=0x%08X stride=%ld",
          m_videoWidth, m_videoHeight, m_fps, (unsigned)sub.Data1, stride);
      actual->Release();
    }

    if (m_videoWidth == 0 || m_videoHeight == 0 || m_fps <= 0.0) {
      Log(kChannel, L"could not determine video geometry");
      return false;
    }
    m_frameDurationMs = 1000.0 / m_fps;

    // Whole-file duration, which the handback default is derived from. Read
    // here rather than hardcoded so that swapping the source video carries its
    // own correct safety timeout with it.
    PROPVARIANT duration = {};
    if (SUCCEEDED(m_reader->GetPresentationAttribute((DWORD)MF_SOURCE_READER_MEDIASOURCE,
                                                     MF_PD_DURATION, &duration)) &&
        duration.vt == VT_UI8) {
      m_durationMs = (LONGLONG)(duration.uhVal.QuadPart / 10000);  // 100ns -> ms
    }
    Log(kChannel, L"media duration %lld ms; handback window %llu ms", m_durationMs,
        (unsigned long long)(m_durationMs * 2));

    if (m_opt.seekMs > 0) {
      // Seeking exists so a frame from the middle of the file can be inspected.
      // That is how a correct decode is told apart from a video that merely
      // happens to open on a black frame.
      PROPVARIANT pos = {};
      pos.vt = VT_I8;
      pos.hVal.QuadPart = (LONGLONG)m_opt.seekMs * 10000;  // ms -> 100ns units
      HRESULT seekHr = m_reader->SetCurrentPosition(GUID_NULL, pos);
      Log(kChannel, L"seek to %d ms hr=0x%08X", m_opt.seekMs, (unsigned)seekHr);
    }

    // One staging texture with CPU write access. Frames arrive in system
    // memory, so this is the upload target for every frame.
    D3D11_TEXTURE2D_DESC td = {};
    td.Width = m_videoWidth;
    td.Height = m_videoHeight;
    td.MipLevels = 1;
    td.ArraySize = 1;
    td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_DYNAMIC;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    td.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    // (created lazily after the device exists; see CreateWindowAndComposition)
    m_uploadDesc = td;
    return true;
  }

  bool DecodeAndPresent() {
    DWORD streamIndex = 0, flags = 0;
    LONGLONG timestamp = 0;
    IMFSample* sample = nullptr;
    HRESULT hr = m_reader->ReadSample((DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, 0, &streamIndex,
                                      &flags, &timestamp, &sample);
    if (FAILED(hr)) {
      LogHr(L"ReadSample", hr);
      return false;
    }

    if (flags & MF_SOURCE_READERF_ENDOFSTREAM) {
      if (sample) sample->Release();
      // One entry has finished. What happens next belongs to the playlist:
      // move on, wrap, or hand the screen back.
      return OnEndOfStream();
    }
    if (flags & MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED) {
      Log(kChannel, L"note: media type changed mid-stream");
    }
    if (!sample) return true;  // gap; nothing to show this tick

    IMFMediaBuffer* buffer = nullptr;
    hr = sample->GetBufferByIndex(0, &buffer);
    if (SUCCEEDED(hr)) {
      BYTE* scan0 = nullptr;
      LONG pitch = 0;
      IMF2DBuffer* as2d = nullptr;
      if (SUCCEEDED(buffer->QueryInterface(IID_PPV_ARGS(&as2d)))) {
        hr = as2d->Lock2D(&scan0, &pitch);
        if (SUCCEEDED(hr)) {
          UploadFrame(scan0, pitch);
          as2d->Unlock2D();
        }
        as2d->Release();
      } else {
        BYTE* p = nullptr;
        DWORD cb = 0;
        hr = buffer->Lock(&p, nullptr, &cb);
        if (SUCCEEDED(hr)) {
          UploadFrame(p, (LONG)(m_videoWidth * 4));
          buffer->Unlock();
        }
      }
      buffer->Release();
    }
    sample->Release();

    m_lastTimestampMs = timestamp / 10000;
    return true;
  }

  // Called when one playlist entry reaches its end. Returns false when the run
  // ends here rather than continuing with another entry.
  //
  // The audio is dropped at every transition: the tail of the previous entry
  // must not overlap the head of the next one, and each entry carries its own
  // audio format.
  bool OnEndOfStream() {
    m_audio.Flush();

    if (m_index + 1 < m_playlist.size()) {
      Log(kChannel, L"end of entry %zu/%zu: %s", m_index + 1, m_playlist.size(),
          m_playlist[m_index].c_str());
      return SwitchTo(m_index + 1);
    }

    if (m_opt.exitWhenDone || !m_opt.loopPlaylist) {
      Log(kChannel, L"playlist finished: %zu entr%s played; handing the screen back",
          m_playlist.size(), m_playlist.size() == 1 ? L"y" : L"ies");
      m_exitReason = L"playlist-complete";
      return false;
    }

    m_loopCount++;
    Log(kChannel, L"playlist loop %d: back to the first entry", m_loopCount);
    return SwitchTo(0);
  }

  // Moves playback to another playlist entry: new reader, new audio, and a new
  // composition pipeline when the geometry changed.
  bool SwitchTo(size_t index) {
    m_audio.Stop();

    if (!OpenVideo(m_playlist[index])) {
      Log(kChannel, L"cannot open playlist entry %zu: %s", index + 1, m_playlist[index].c_str());
      m_exitReason = L"playlist-open-failed";
      return false;
    }
    m_index = index;

    if (m_videoWidth != m_builtWidth || m_videoHeight != m_builtHeight) {
      Log(kChannel, L"entry geometry %ux%u differs from the running %ux%u; rebuilding the pipeline",
          m_videoWidth, m_videoHeight, m_builtWidth, m_builtHeight);
      if (!BuildPipeline()) {
        m_exitReason = L"pipeline-rebuild-failed";
        return false;
      }
    }

    m_audio.Start(m_reader, m_opt.mute);
    m_resyncPacing = true;
    Log(kChannel, L"now playing entry %zu/%zu: %s", index + 1, m_playlist.size(),
        m_playlist[index].c_str());
    return true;
  }

  // MF hands back RGB32 frames bottom-up (negative pitch) as often as not.
  // Normalising here keeps the rest of the code free of that detail.
  void UploadFrame(BYTE* scan0, LONG pitch) {
    if (!m_upload || !scan0) return;

    const UINT width = m_videoWidth;
    const UINT height = m_videoHeight;
    const BYTE* src = scan0;
    LONG absPitch = pitch;
    if (pitch < 0) {
      src = scan0 + (LONGLONG)pitch * (height - 1);
      absPitch = -pitch;
    }
    if (m_firstPitchLogged < 2) {
      Log(kChannel, L"frame buffer: scan0=%p pitch=%ld -> src=%p absPitch=%ld", scan0, pitch, src,
          absPitch);
      m_firstPitchLogged++;
    }

    D3D11_MAPPED_SUBRESOURCE mapped = {};
    if (FAILED(m_ctx->Map(m_upload, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) return;

    BYTE* dst = (BYTE*)mapped.pData;
    const size_t rowBytes = (size_t)width * 4;
    const size_t copyBytes = rowBytes < (size_t)absPitch ? rowBytes : (size_t)absPitch;
    for (UINT y = 0; y < height; ++y) {
      memcpy(dst + (size_t)y * mapped.RowPitch, src + (size_t)y * absPitch, copyBytes);
    }
    if (m_captureForBmp) {
      // A tightly packed top-down copy, used only when a still was requested.
      size_t need = rowBytes * height;
      if (!m_lastFrameBgra || m_lastFrameBgraBytes < need) {
        delete[] m_lastFrameBgra;
        m_lastFrameBgra = new BYTE[need];
        m_lastFrameBgraBytes = need;
      }
      for (UINT y = 0; y < height; ++y) {
        memcpy(m_lastFrameBgra + (size_t)y * rowBytes, src + (size_t)y * absPitch, copyBytes);
      }
      m_captureForBmp = false;
    }
    m_ctx->Unmap(m_upload, 0);

    // Blit the upload texture into the swap chain back buffer. Both are the
    // video's dimensions, which CopyResource requires.
    ID3D11Texture2D* back = nullptr;
    HRESULT hr = m_swapChain->GetBuffer(0, IID_PPV_ARGS(&back));
    if (FAILED(hr)) {
      if (m_presentFailures++ < 3) LogHr(L"GetBuffer", hr);
      return;
    }
    m_ctx->CopyResource(back, m_upload);
    back->Release();

    DXGI_PRESENT_PARAMETERS pp = {};
    hr = m_swapChain->Present1(1, 0, &pp);
    if (FAILED(hr)) {
      // Surfaced rather than swallowed: a failing present alongside a rising
      // frame counter is exactly the shape of bug that looks like success.
      if (m_presentFailures++ < 3) LogHr(L"Present1", hr);
      return;
    }
    m_presentOk++;

    if (!m_windowShown) {
      ShowWindow(m_hwnd, SW_SHOWNOACTIVATE);
      m_windowShown = true;
      Log(kChannel, L"first frame presented; window shown");
      LogForeground(L"first-show");
    }
  }

  // --- graphics ------------------------------------------------------------
  bool CreateWindowAndComposition() {
    // The window is a plain popup covering the monitor. WS_EX_TOOLWINDOW keeps
    // it out of the taskbar and Alt+Tab, which matters because on the logon
    // desktop there is no shell to manage it.
    m_hwnd = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, L"STATIC", L"",
                             WS_POPUP, 0, 0, 100, 100, nullptr, nullptr, GetModuleHandleW(nullptr),
                             nullptr);
    if (!m_hwnd) {
      Log(kChannel, L"CreateWindowEx failed err=%lu", GetLastError());
      return false;
    }

    // Size to the requested monitor, falling back to the primary one.
    const RECT target = TargetMonitorRect(m_opt.monitor);
    Log(kChannel, L"window target rect %ld,%ld %ldx%ld", target.left, target.top,
        target.right - target.left, target.bottom - target.top);

    m_target = target;

    // DComp is driven by the same DXGI device that renders the swap chain.
    IDXGIDevice* dcompDeviceSource = nullptr;
    HRESULT hr = m_d3d->QueryInterface(IID_PPV_ARGS(&dcompDeviceSource));
    if (FAILED(hr)) {
      LogHr(L"QI IDXGIDevice for DComp", hr);
      return false;
    }
    hr = DCompositionCreateDevice(dcompDeviceSource, IID_PPV_ARGS(&m_dcomp));
    dcompDeviceSource->Release();
    if (FAILED(hr)) {
      LogHr(L"DCompositionCreateDevice", hr);
      return false;
    }

    hr = m_dcomp->CreateTargetForHwnd(m_hwnd, TRUE, &m_dcompTarget);
    if (FAILED(hr)) {
      LogHr(L"CreateTargetForHwnd", hr);
      return false;
    }
    hr = m_dcomp->CreateVisual(&m_visual);
    if (FAILED(hr)) {
      LogHr(L"CreateVisual", hr);
      return false;
    }
    hr = m_dcompTarget->SetRoot(m_visual);
    if (FAILED(hr)) {
      LogHr(L"SetRoot", hr);
      return false;
    }

    m_captureForBmp = !m_opt.saveFirstFrame.empty();

    // Position now, but stay hidden until a frame has actually been presented.
    // Showing the window first would put a black rectangle over the screen for
    // as long as the first decode takes, and would do so even if decoding then
    // failed outright.
    SetWindowPos(m_hwnd, HWND_TOPMOST, target.left, target.top, target.right - target.left,
                 target.bottom - target.top, SWP_NOACTIVATE | SWP_NOOWNERZORDER);
    Log(kChannel, L"window positioned; hidden until the first frame is presented");
    return true;
  }

  // --- composition ---------------------------------------------------------
  //
  // Builds everything whose size depends on the video: the swap chain, the
  // CPU-writable upload texture, and the transform that fits the video inside
  // the monitor.
  //
  // A playlist can change geometry between entries, and this has to be
  // rebuildable for that reason. Two facts force the sizes:
  //
  //   The swap chain is sized to the video, not to the screen. This is
  //   load-bearing: ID3D11DeviceContext::CopyResource requires source and
  //   destination to have identical dimensions, so a screen-sized back buffer
  //   can never receive a video-sized frame. It fails quietly, Present still
  //   succeeds, and the result is a black screen with a log that claims frames
  //   were presented. Scaling is left to DirectComposition instead, which does
  //   it on the GPU while compositing.
  bool BuildPipeline() {
    DXGI_SWAP_CHAIN_DESC1 sd = {};
    sd.Width = m_videoWidth;
    sd.Height = m_videoHeight;
    sd.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    sd.SampleDesc.Count = 1;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.BufferCount = 2;
    sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
    sd.Scaling = DXGI_SCALING_STRETCH;
    sd.AlphaMode = DXGI_ALPHA_MODE_IGNORE;

    // Retire the previous geometry's objects first: the visual must not keep a
    // reference to a swap chain that is about to be replaced.
    if (m_visual) m_visual->SetContent(nullptr);
    if (m_swapChain) {
      m_swapChain->Release();
      m_swapChain = nullptr;
    }
    if (m_upload) {
      m_upload->Release();
      m_upload = nullptr;
    }

    IDXGIDevice* dxgiDevice = nullptr;
    HRESULT hr = m_d3d->QueryInterface(IID_PPV_ARGS(&dxgiDevice));
    if (FAILED(hr)) {
      LogHr(L"QI IDXGIDevice", hr);
      return false;
    }
    IDXGIAdapter* adapter = nullptr;
    dxgiDevice->GetAdapter(&adapter);
    IDXGIFactory2* factory = nullptr;
    if (adapter) adapter->GetParent(IID_PPV_ARGS(&factory));

    if (factory) {
      hr = factory->CreateSwapChainForComposition(m_d3d, &sd, nullptr, &m_swapChain);
      if (FAILED(hr)) LogHr(L"CreateSwapChainForComposition", hr);
      factory->Release();
    }
    if (adapter) adapter->Release();
    dxgiDevice->Release();
    if (!m_swapChain) return false;

    hr = m_visual->SetContent(m_swapChain);
    if (FAILED(hr)) {
      LogHr(L"SetContent", hr);
      return false;
    }

    // Fit the video inside the monitor without distorting it, and centre the
    // result. Letterboxing rather than stretching: the source is 16:9 and
    // screens are often 16:10, and a stretched picture is immediately wrong in
    // a way bars are not.
    const RECT target = m_target;
    const float monW = (float)(target.right - target.left);
    const float monH = (float)(target.bottom - target.top);
    const float scale = FitScale(m_videoWidth, m_videoHeight, monW, monH);
    const float offsetX = (monW - (float)m_videoWidth * scale) / 2.0f;
    const float offsetY = (monH - (float)m_videoHeight * scale) / 2.0f;
    D2D1_MATRIX_3X2_F transform = {};
    transform._11 = scale;
    transform._22 = scale;
    transform._31 = offsetX;
    transform._32 = offsetY;
    hr = m_visual->SetTransform(transform);
    if (FAILED(hr)) {
      LogHr(L"SetTransform", hr);
      return false;
    }
    Log(kChannel, L"visual transform scale=%.4f offset=%.1f,%.1f (monitor %.0fx%.0f, video %ux%u)",
        scale, offsetX, offsetY, monW, monH, m_videoWidth, m_videoHeight);

    hr = m_dcomp->Commit();
    if (FAILED(hr)) {
      LogHr(L"Commit", hr);
      return false;
    }

    hr = m_d3d->CreateTexture2D(&m_uploadDesc, nullptr, &m_upload);
    if (FAILED(hr)) {
      LogHr(L"CreateTexture2D(upload)", hr);
      return false;
    }

    m_builtWidth = m_videoWidth;
    m_builtHeight = m_videoHeight;
    return true;
  }

  bool PumpMessages() {
    MSG msg = {};
    while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
      if (msg.message == WM_QUIT) return false;
      TranslateMessage(&msg);
      DispatchMessageW(&msg);
    }

    // One sample per frame, shared by the escape hatch and by the input check.
    const InputSample in = SampleInput();

    // Ctrl+Alt+F11: the escape hatch. Checked first so a stuck scene can always
    // be ended, whatever else is wrong.
    if (in.ctrl && in.alt && in.f11) {
      Log(kChannel, L"EMERGENCY STOP: Ctrl+Alt+F11 seen; parking the scene and handing back");
      m_emergencyStop = true;
      m_quit = true;
      return false;
    }

    const bool input = in.any;
    const ULONGLONG now = GetTickCount64();
    if (input) m_lastInputTick = now;

    // Note: there used to be a check here comparing the input desktop's name to
    // ours. It is gone, and it should not come back. On a Win+L lock the
    // displayed desktop is briefly still the user session's "Default" while
    // LogonUI is already up on "Winlogon", so the comparison read a normal
    // transition as "I am no longer displayed" and killed the scene after about
    // half a second -- the exact regression it caused. The parent-exit watch
    // covers the same ground and does it without guessing.

    if (m_opt.restoreAfterMs > 0) {
      // Get out of the way on input, come back once things are quiet again.
      //
      // Exiting on input made the scene useless on a lock screen: the machine
      // is being looked at, so input is constant, so the scene was visible for
      // a second or two at a time. Stepping aside and returning keeps both the
      // password box reachable and the scene on screen for the long idle
      // stretches that are the entire point.
      if (!m_hidden && input) {
        ShowOverlayWindow(false);
        m_hidden = true;
        Log(kChannel,
            L"input: scene hidden (returns after %d ms of quiet) keys=%s chord=[ctrl=%d alt=%d "
            L"f11=%d]",
            m_opt.restoreAfterMs, in.keys[0] ? in.keys : L"(none)", in.ctrl ? 1 : 0, in.alt ? 1 : 0,
            in.f11 ? 1 : 0);
      } else if (m_hidden && now - m_lastInputTick >= (ULONGLONG)m_opt.restoreAfterMs) {
        ShowOverlayWindow(true);
        m_hidden = false;
        // The pacing accumulator would otherwise try to catch up the frames
        // not presented while hidden, producing a burst on return.
        m_resyncPacing = true;
        Log(kChannel, L"quiet for %d ms: scene restored", m_opt.restoreAfterMs);
        LogForeground(L"restore");
      }
    } else if (input) {
      Log(kChannel, L"input: handing back for good");
      m_quit = true;
      return false;
    }

    // Blunt timeout, independent of the input handling above: however wrong the
    // rest of this program is, the screen comes back on its own.
    const ULONGLONG handbackMs = HandbackMs();
    if (handbackMs > 0 && now - m_startTick >= handbackMs) {
      Log(kChannel, L"handback timeout reached (%llu ms); handing back", handbackMs);
      m_quit = true;
      return false;
    }
    return true;
  }

  void ShowOverlayWindow(bool show) {
    ShowWindow(m_hwnd, show ? SW_SHOWNOACTIVATE : SW_HIDE);
  }

  // Records which window is actually in front.
  //
  // This exists because of an observed failure with no explanation in the logs:
  // sound played but nothing was visible. Audio does not care whether a window
  // is on top; the picture does. Logging the foreground window's class and pid
  // at the moment the scene appears is what tells those two cases apart --
  // a foreground pid belonging to LockApp.exe would mean the scene is rendering
  // behind the lock screen rather than over it.
  void LogForeground(const wchar_t* when) {
    HWND foreground = GetForegroundWindow();
    wchar_t cls[128] = L"?";
    DWORD pid = 0;
    if (foreground) {
      GetClassNameW(foreground, cls, ARRAYSIZE(cls));
      GetWindowThreadProcessId(foreground, &pid);
    }
    Log(kChannel, L"foreground at %s: hwnd=%p class=%s pid=%lu isOurs=%d visible=%d", when,
        foreground, cls, pid, foreground == m_hwnd ? 1 : 0, IsWindowVisible(m_hwnd) ? 1 : 0);
  }

  // Default safety window: two full passes of the video.
  //
  // Long enough that the scene is not seen disappearing while the machine sits
  // locked, short enough that a machine left alone cannot stay covered
  // indefinitely. Explicit --handback-seconds overrides it; a negative value
  // means never.
  ULONGLONG HandbackMs() const {
    if (m_opt.handbackSeconds < 0) return 0;
    if (m_opt.handbackSeconds > 0) return (ULONGLONG)m_opt.handbackSeconds * 1000;

    // A playlist that ends by design is budgeted as "every entry once, plus a
    // minute of slack for decode stalls". It normally hands back on its own
    // long before this fires; the window exists so that a stalled decode can
    // still not keep the screen forever.
    if (m_opt.exitWhenDone) {
      if (m_totalDurationMs > 0) return (ULONGLONG)m_totalDurationMs + 60000ull;
      return 0;
    }

    // Looping: two full passes of the entry, as before.
    if (m_durationMs > 0) return (ULONGLONG)m_durationMs * 2;
    return 0;  // duration unknown; input detection remains the only exit
  }

  void Cleanup() {
    if (m_upload) m_upload->Release();
    if (m_visual) m_visual->Release();
    if (m_dcompTarget) m_dcompTarget->Release();
    if (m_dcomp) m_dcomp->Release();
    if (m_swapChain) m_swapChain->Release();
    if (m_ctx) m_ctx->Release();
    if (m_d3d) m_d3d->Release();
    if (m_hwnd) DestroyWindow(m_hwnd);
    if (m_reader) m_reader->Release();
    if (m_mfStarted) MFShutdown();
    delete[] m_lastFrameBgra;
  }

  Options m_opt;
  lv::AudioPlayer m_audio;
  HWND m_hwnd = nullptr;
  ID3D11Device* m_d3d = nullptr;
  ID3D11DeviceContext* m_ctx = nullptr;
  IDXGISwapChain1* m_swapChain = nullptr;
  IDCompositionDevice* m_dcomp = nullptr;
  IDCompositionTarget* m_dcompTarget = nullptr;
  IDCompositionVisual* m_visual = nullptr;
  ID3D11Texture2D* m_upload = nullptr;
  D3D11_TEXTURE2D_DESC m_uploadDesc = {};
  IMFSourceReader* m_reader = nullptr;

  UINT m_videoWidth = 0, m_videoHeight = 0;
  double m_fps = 0.0, m_frameDurationMs = 0.0;
  LONGLONG m_durationMs = 0;
  ULONGLONG m_startTick = 0;
  LONGLONG m_lastTimestampMs = 0;
  int m_loopCount = 0;
  int m_firstPitchLogged = 0;
  std::vector<std::wstring> m_playlist;  // in playback order, after any shuffle
  std::vector<LONGLONG> m_durations;
  size_t m_index = 0;
  LONGLONG m_totalDurationMs = 0;
  std::wstring m_exitReason;
  RECT m_target = {};
  unsigned m_builtWidth = 0, m_builtHeight = 0;
  bool m_quit = false;
  bool m_emergencyStop = false;
  bool m_hidden = false;
  bool m_resyncPacing = false;
  ULONGLONG m_lastInputTick = 0;
  bool m_mfStarted = false;
  bool m_warp = false;
  bool m_windowShown = false;
  int m_presentOk = 0;
  int m_presentFailures = 0;
  bool m_captureForBmp = false;
  BYTE* m_lastFrameBgra = nullptr;
  size_t m_lastFrameBgraBytes = 0;
};

// --extract-still: decode one frame and write it composed exactly the way the
// live overlay composes it on the target monitor, then exit.
//
// This exists for the seam. The OS's own picture is what is on screen before
// the scene composites and again after it leaves; if that picture and the live
// render do not come from the same geometry, the switch between them is
// visible. The still is therefore produced by the same fit function as the live
// path -- a second renderer of one camera rather than a screenshot.
bool ExtractStill(const Options& opt) {
  HRESULT hr = MFStartup(MF_VERSION, MFSTARTUP_LITE);
  if (FAILED(hr)) {
    LogHr(L"MFStartup", hr);
    return false;
  }

  IMFAttributes* attrs = nullptr;
  IMFSourceReader* reader = nullptr;
  IMFMediaType* out = nullptr;
  IMFSample* sample = nullptr;
  bool ok = false;
  UINT width = 0, height = 0;

  do {
    if (FAILED(hr = MFCreateAttributes(&attrs, 2))) {
      LogHr(L"MFCreateAttributes", hr);
      break;
    }
    attrs->SetUINT32(MF_SOURCE_READER_ENABLE_ADVANCED_VIDEO_PROCESSING, TRUE);
    attrs->SetUINT32(MF_READWRITE_ENABLE_HARDWARE_TRANSFORMS, FALSE);
    if (FAILED(hr = MFCreateSourceReaderFromURL(opt.files[0].c_str(), attrs, &reader))) {
      LogHr(L"MFCreateSourceReaderFromURL", hr);
      break;
    }
    if (SUCCEEDED(MFCreateMediaType(&out))) {
      out->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
      out->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32);
      if (FAILED(hr = reader->SetCurrentMediaType((DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, nullptr,
                                                  out))) {
        LogHr(L"SetCurrentMediaType(RGB32)", hr);
        break;
      }
    }
    IMFMediaType* actual = nullptr;
    if (SUCCEEDED(reader->GetCurrentMediaType((DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, &actual))) {
      MFGetAttributeSize(actual, MF_MT_FRAME_SIZE, &width, &height);
      actual->Release();
    }
    if (width == 0 || height == 0) {
      Log(kChannel, L"extract-still: no video geometry");
      break;
    }

    // Where to look. A video's first frame is frequently a fade-in, and a lock
    // screen showing a black rectangle is worse than no still at all, so with
    // --still-scan several positions are sampled and the best one wins.
    LONGLONG durationMs = 0;
    PROPVARIANT dur = {};
    if (SUCCEEDED(reader->GetPresentationAttribute((DWORD)MF_SOURCE_READER_MEDIASOURCE,
                                                   MF_PD_DURATION, &dur)) &&
        dur.vt == VT_UI8) {
      durationMs = (LONGLONG)(dur.uhVal.QuadPart / 10000);
      PropVariantClear(&dur);
    }

    std::vector<LONGLONG> seeks;
    if (opt.stillScan && durationMs > 7000) {
      for (int i = 1; i <= 6; ++i) seeks.push_back(durationMs * i / 7);
    } else {
      seeks.push_back(opt.seekMs > 0 ? (LONGLONG)opt.seekMs : 0);
    }

    const RECT target = TargetMonitorRect(opt.monitor);
    int dstW = (int)(target.right - target.left);
    int dstH = (int)(target.bottom - target.top);
    if (opt.stillWidth > 0 && opt.stillHeight > 0) {
      dstW = opt.stillWidth;
      dstH = opt.stillHeight;
    }
    const float scale = FitScale(width, height, (float)dstW, (float)dstH);
    const float offsetX = ((float)dstW - (float)width * scale) / 2.0f;
    const float offsetY = ((float)dstH - (float)height * scale) / 2.0f;

    std::vector<BYTE> best;
    double bestScore = -1.0;
    LONGLONG bestAt = 0;

    for (size_t s = 0; s < seeks.size(); ++s) {
      if (seeks[s] > 0) {
        PROPVARIANT pos = {};
        pos.vt = VT_I8;
        pos.hVal.QuadPart = seeks[s] * 10000;
        reader->SetCurrentPosition(GUID_NULL, pos);
      }

      // The reads after a seek are not always pictures: a type change or a gap
      // comes back as a null sample, so this keeps reading until it has a frame
      // or the stream ends.
      IMFSample* frame = nullptr;
      for (int tries = 0; tries < 240 && !frame; ++tries) {
        DWORD flags = 0;
        LONGLONG ts = 0;
        IMFSample* s2 = nullptr;
        if (FAILED(hr = reader->ReadSample((DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, 0, nullptr,
                                           &flags, &ts, &s2))) {
          LogHr(L"ReadSample(still)", hr);
          break;
        }
        if (flags & MF_SOURCE_READERF_ENDOFSTREAM) {
          if (s2) s2->Release();
          break;
        }
        if (s2) frame = s2;
      }
      if (!frame) {
        Log(kChannel, L"extract-still: no frame at %lld ms", (long long)seeks[s]);
        continue;
      }

      IMFMediaBuffer* buffer = nullptr;
      BYTE* src = nullptr;
      LONG pitch = 0;
      IMF2DBuffer* as2d = nullptr;
      if (FAILED(hr = frame->GetBufferByIndex(0, &buffer))) {
        LogHr(L"GetBufferByIndex", hr);
        frame->Release();
        continue;
      }
      if (FAILED(hr = buffer->QueryInterface(IID_PPV_ARGS(&as2d))) ||
          FAILED(hr = as2d->Lock2D(&src, &pitch))) {
        LogHr(L"Lock2D(still)", hr);
        buffer->Release();
        frame->Release();
        continue;
      }

      const BYTE* srcTop = src;
      LONG srcPitch = pitch;
      if (pitch < 0) {
        srcTop = src + (LONGLONG)pitch * ((LONG)height - 1);
        srcPitch = -pitch;
      }

      const double score = ScoreFrame(srcTop, (int)srcPitch, (int)width, (int)height);
      Log(kChannel, L"extract-still: candidate at %lld ms scored %.1f", (long long)seeks[s], score);
      if (score > bestScore) {
        bestScore = score;
        bestAt = seeks[s];
        best.assign((size_t)dstW * (size_t)dstH * 4, 0);
        ComposeStill(best.data(), dstW * 4, dstW, dstH, srcTop, (int)srcPitch, (int)width,
                     (int)height, scale, offsetX, offsetY);
      }

      as2d->Unlock2D();
      as2d->Release();
      buffer->Release();
      frame->Release();
    }

    if (best.empty()) {
      Log(kChannel, L"extract-still: no frame could be composed");
      break;
    }

    Log(kChannel,
        L"extract-still: picked the frame at %lld ms (score %.1f) of %ux%u -> %dx%d canvas "
        L"scale=%.4f offset=%.1f,%.1f -> %s",
        (long long)bestAt, bestScore, width, height, dstW, dstH, scale, offsetX, offsetY,
        opt.extractStill.c_str());
    WriteBmp(opt.extractStill, best.data(), (UINT)dstW, (UINT)dstH);
    ok = true;
  } while (false);

  if (sample) sample->Release();
  if (out) out->Release();
  if (attrs) attrs->Release();
  if (reader) reader->Release();
  MFShutdown();
  return ok;
}

}  // namespace

// Windows subsystem, not console: a console app launched with no console would
// have one allocated for it, and a stray console window on the logon desktop is
// exactly the sort of thing that makes a scene look broken. Diagnostics go to
// the log file instead of stdout.
int WINAPI wWinMain(HINSTANCE, HINSTANCE, LPWSTR, int) {
  int argc = 0;
  LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
  if (!argv) {
    Log(kChannel, L"CommandLineToArgvW failed err=%lu", GetLastError());
    return 1;
  }

  Options opt;
  if (!ParseArgs(argc, argv, &opt)) {
    Log(kChannel, L"usage: overlay.exe --file <video> [--file <video> ...] "
                  L"[--order random|listed] [--exit-when-done] [--loop] [--seconds N] "
                  L"[--frames N] [--monitor N] [--desktop <name>] [--parent-pid N] [--mute] "
                  L"[--restore-after-ms N] [--save-first-frame <bmp>] [--extract-still <bmp>] "
                  L"[--still-size WxH]");
    LocalFree(argv);
    return 1;
  }

  // --extract-still needs no window, no D3D device and no instance mutex: it
  // decodes one frame and leaves. Handled before any of those exist.
  if (!opt.extractStill.empty()) {
    const bool ok = ExtractStill(opt);
    LocalFree(argv);
    return ok ? 0 : 3;
  }

  // One scene at a time, and the ownership lives here rather than in the
  // provider. Owned by the scene, the guard lasts exactly as long as the scene
  // does; held by the provider it outlived the scene and blocked every
  // replacement, which is half of why the logged-in lock screen went blank.
  HANDLE instance = CreateMutexW(nullptr, TRUE, L"Global\\LogonVideoOverlayInstance");
  if (instance && GetLastError() == ERROR_ALREADY_EXISTS) {
    Log(kChannel, L"another scene is already running; exiting rather than competing");
    LocalFree(argv);
    return 0;
  }
  // Not closed on purpose: the OS releases it when this process ends, however
  // it ends, including the abrupt exit from the parent watcher.

  Log(kChannel, L"=== overlay start files=%zu first=%s desktop=%s", opt.files.size(),
      opt.files[0].c_str(), opt.desktop.empty() ? L"(inherited)" : opt.desktop.c_str());

  HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
  if (FAILED(hr)) {
    LogHr(L"CoInitializeEx", hr);
    LocalFree(argv);
    return 1;
  }

  // SetThreadDesktop must run before any window exists on this thread, so it
  // happens before the overlay object creates anything.
  if (!AttachToDesktop(opt.desktop)) {
    CoUninitialize();
    LocalFree(argv);
    return 1;
  }

  // Started before the scene so it is already looping by the time anything is
  // visible, and it keeps playing across the whole run.
  if (opt.testSound) PlayTestSound();

  int rc = 1;
  {
    Overlay overlay;
    if (overlay.Init(opt)) rc = overlay.Run();
  }
  CoUninitialize();
  Log(kChannel, L"=== overlay exit rc=%d", rc);
  LocalFree(argv);
  return rc;
}
