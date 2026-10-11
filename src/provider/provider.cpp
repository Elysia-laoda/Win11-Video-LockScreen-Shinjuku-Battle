#include "provider.h"

#include "../common/log.h"

#include <time.h>

#include <new>
#include <stdio.h>
#include <string>
#include <vector>

// RegGetValueW: fixed registry reads, no handle juggling. ADVAPI32 is present
// on every Windows install, so it costs nothing in the logon context.
#pragma comment(lib, "advapi32.lib")

namespace lv {

// {D4E7A1B2-3C5F-4A8E-9B6D-71C2F0E5A934}
const GUID kProviderClsid = {
    0xD4E7A1B2, 0x3C5F, 0x4A8E, {0x9B, 0x6D, 0x71, 0xC2, 0xF0, 0xE5, 0xA9, 0x34}};
const wchar_t* const kProviderClsidString = L"{D4E7A1B2-3C5F-4A8E-9B6D-71C2F0E5A934}";
const wchar_t* const kProviderName = L"LogonVideo";

// Defined in dllmain.cpp.
extern LONG g_cRef;
extern HINSTANCE g_hInstance;

const wchar_t* ScenarioName(CREDENTIAL_PROVIDER_USAGE_SCENARIO scenario) {
  switch (scenario) {
    case CPUS_LOGON: return L"CPUS_LOGON";
    case CPUS_UNLOCK_WORKSTATION: return L"CPUS_UNLOCK_WORKSTATION";
    case CPUS_CHANGE_PASSWORD: return L"CPUS_CHANGE_PASSWORD";
    case CPUS_CREDUI: return L"CPUS_CREDUI";
    case CPUS_PLAP: return L"CPUS_PLAP";
    default: return L"CPUS_UNKNOWN";
  }
}

void DescribeDesktop(wchar_t* out, size_t cch) {
  out[0] = 0;
  HDESK desk = GetThreadDesktop(GetCurrentThreadId());
  if (!desk) {
    swprintf_s(out, cch, L"<no desktop err=%lu>", GetLastError());
    return;
  }
  wchar_t name[128] = {};
  DWORD needed = 0;
  if (GetUserObjectInformationW(desk, UOI_NAME, name, sizeof(name), &needed)) {
    swprintf_s(out, cch, L"%s", name);
  } else {
    swprintf_s(out, cch, L"<name failed err=%lu>", GetLastError());
  }
  CloseDesktop(desk);
}

// ---------------------------------------------------------------------------
// Launching the overlay.
//
// It is launched from here, rather than from a scheduled task, for one reason:
// this process is running on the "Winlogon" desktop, and a child inherits its
// parent's desktop. No ordinary process can create a window there, so the
// provider is the only thing that can put the picture on the logon screen.
// ---------------------------------------------------------------------------
namespace {

constexpr wchar_t kRegistryRoot[] = L"SOFTWARE\\LogonVideo";
constexpr wchar_t kOverlayExe[] = L"C:\\Program Files\\LogonVideo\\overlay.exe";

// Set while an overlay is alive. SetUsageScenario runs again on every lock, so
// without this a provider that failed to draw anything would keep spawning
// processes for as long as the logon screen was up.
constexpr wchar_t kInstanceMutex[] = L"Global\\LogonVideoOverlayInstance";

constexpr int kMaxPlaylist = 8;

// A child that dies this soon after being started did not take one of the three
// intentional exits (logon UI gone, playlist finished, emergency stop), so it
// is worth another try.
constexpr DWORD kEarlyExitMs = 20000;
constexpr int kMaxLaunches = 3;
constexpr DWORD kRelaunchDelayMs = 5000;

enum class Gate { Allowed, DisabledByUser, Parked };

struct GateState {
  Gate gate = Gate::Allowed;
  long long holdUntilUnix = 0;
};

// Reads the two switches that can keep the scene away.
//
//   Disabled   -- the permanent off. Only a person writes it, through
//                 scripts\disable.cmd; scripts\enable.cmd clears it.
//   HoldUntil  -- when the emergency stop's parking expires, in Unix seconds.
//                 It lapses by itself, which is the point: a panic button that
//                 silences the scene at every future boot is a trap, and that
//                 trap is exactly what stopped this scene from ever coming
//                 back after it was first installed.
GateState ReadGate() {
  DWORD disabled = 0;
  DWORD cb = sizeof(disabled);
  if (RegGetValueW(HKEY_LOCAL_MACHINE, kRegistryRoot, L"Disabled", RRF_RT_REG_DWORD, nullptr,
                   &disabled, &cb) == ERROR_SUCCESS &&
      disabled != 0) {
    return GateState{Gate::DisabledByUser, 0};
  }

  unsigned long long until = 0;
  cb = sizeof(until);
  if (RegGetValueW(HKEY_LOCAL_MACHINE, kRegistryRoot, L"HoldUntil", RRF_RT_REG_QWORD, nullptr,
                   &until, &cb) == ERROR_SUCCESS &&
      until != 0) {
    const unsigned long long now = (unsigned long long)time(nullptr);
    if (until > now) {
      GateState parked;
      parked.gate = Gate::Parked;
      parked.holdUntilUnix = (long long)until;
      return parked;
    }
    // Expired: removed rather than left behind, so that what the log and
    // scripts\status.cmd report agrees with what this function decides.
    RegDeleteKeyValueW(HKEY_LOCAL_MACHINE, kRegistryRoot, L"HoldUntil");
    Log(L"provider", L"emergency-stop hold expired; the scene is free to start again");
  }
  return GateState{};
}

bool FileExists(const wchar_t* path) {
  const DWORD attributes = GetFileAttributesW(path);
  return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY) == 0;
}

// Collects the playlist into caller-owned buffers.
//
// VideoPaths (a MULTI_SZ) wins when it has entries; VideoPath (one string) and
// then <ProgramData>\LogonVideo\video.mp4 follow, so a machine configured for
// a single video keeps working exactly as before.
int ReadPlaylist(wchar_t (*out)[MAX_PATH], int capacity) {
  int count = 0;

  HKEY key = nullptr;
  if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, kRegistryRoot, 0, KEY_READ, &key) == ERROR_SUCCESS) {
    DWORD type = 0;
    DWORD bytes = 0;
    if (RegQueryValueExW(key, L"VideoPaths", nullptr, &type, nullptr, &bytes) == ERROR_SUCCESS &&
        (type == REG_MULTI_SZ || type == REG_SZ) && bytes > 0) {
      std::vector<wchar_t> buffer((size_t)bytes / sizeof(wchar_t) + 2, 0);
      if (RegQueryValueExW(key, L"VideoPaths", nullptr, nullptr, (BYTE*)buffer.data(), &bytes) ==
          ERROR_SUCCESS) {
        for (const wchar_t* p = buffer.data(); *p && count < capacity; p += wcslen(p) + 1) {
          wcsncpy_s(out[count], MAX_PATH, p, _TRUNCATE);
          count++;
        }
      }
    }
    RegCloseKey(key);
  }
  if (count > 0) return count;

  wchar_t single[MAX_PATH] = {};
  DWORD cb = sizeof(single);
  if (RegGetValueW(HKEY_LOCAL_MACHINE, kRegistryRoot, L"VideoPath", RRF_RT_REG_SZ, nullptr, single,
                   &cb) == ERROR_SUCCESS &&
      single[0]) {
    wcsncpy_s(out[0], MAX_PATH, single, _TRUNCATE);
    return 1;
  }

  wchar_t data[MAX_PATH] = {};
  if (GetDataDir(data, MAX_PATH)) {
    swprintf_s(out[0], MAX_PATH, L"%s\\video.mp4", data);
    return 1;
  }
  return 0;
}

struct LaunchWatch {
  HANDLE child = nullptr;
  DWORD pid = 0;
  std::wstring exe;
  std::wstring cmd;
};

bool StartOnce(LaunchWatch* watch) {
  STARTUPINFOW si = {};
  si.cb = sizeof(si);
  PROCESS_INFORMATION pi = {};
  if (!CreateProcessW(watch->exe.c_str(), watch->cmd.data(), nullptr, nullptr, FALSE, 0, nullptr,
                      nullptr, &si, &pi)) {
    Log(L"provider", L"CreateProcess failed err=%lu exe=%s", GetLastError(), watch->exe.c_str());
    return false;
  }
  Log(L"provider", L"launched overlay pid=%lu", pi.dwProcessId);
  CloseHandle(pi.hThread);
  if (watch->child) CloseHandle(watch->child);
  watch->child = pi.hProcess;
  watch->pid = pi.dwProcessId;
  return true;
}

// Relaunches a scene that died on its feet, and stops the moment the exit turns
// out to be one of the intentional ones.
//
// Bounded, delayed and fully logged: a silent relaunch loop is how a scene that
// cannot draw turns into a mystery instead of a line in a log.
DWORD WINAPI WatchChild(LPVOID param) {
  LaunchWatch* watch = (LaunchWatch*)param;
  for (int attempt = 1; attempt <= kMaxLaunches; ++attempt) {
    if (WaitForSingleObject(watch->child, kEarlyExitMs) == WAIT_TIMEOUT) {
      break;  // still running after the window; nothing here has anything to do
    }
    DWORD code = 0;
    GetExitCodeProcess(watch->child, &code);

    const GateState gate = ReadGate();
    if (gate.gate != Gate::Allowed) {
      Log(L"provider", L"scene exited rc=%lu early; not relaunching: %s", code,
          gate.gate == Gate::DisabledByUser ? L"Disabled is set"
                                            : L"parked by the emergency stop");
      break;
    }
    if (HANDLE other = OpenMutexW(SYNCHRONIZE, FALSE, kInstanceMutex)) {
      CloseHandle(other);
      Log(L"provider", L"scene exited rc=%lu early; another scene is alive, leaving it alone", code);
      break;
    }
    if (attempt == kMaxLaunches) {
      Log(L"provider", L"scene exited rc=%lu early; giving up after %d launches", code, attempt);
      break;
    }
    Log(L"provider", L"scene exited rc=%lu within %u ms; relaunching (%d/%d)", code,
        (unsigned)kEarlyExitMs, attempt + 1, kMaxLaunches);
    Sleep(kRelaunchDelayMs);
    if (!StartOnce(watch)) break;
  }
  if (watch->child) CloseHandle(watch->child);
  delete watch;
  return 0;
}

void LaunchOverlay() {
  const GateState gate = ReadGate();
  if (gate.gate == Gate::DisabledByUser) {
    // The escape hatch. Checked first so that a half-broken build can be
    // silenced from a console without going anywhere near the logon screen.
    Log(L"provider", L"not launching: Disabled is set (explicit off; run scripts\\enable.cmd)");
    return;
  }
  if (gate.gate == Gate::Parked) {
    Log(L"provider",
        L"not launching: parked by the emergency stop until %lld (unix seconds); it resumes on "
        L"its own",
        gate.holdUntilUnix);
    return;
  }

  // A non-owning existence check. The scene owns this mutex while it runs, so
  // all this asks is "is one alive right now" -- it never holds anything.
  //
  // The provider used to create the mutex and keep the handle for the logon
  // UI's whole lifetime. That is far too coarse: after a scene had ended the
  // mutex was still held, so no replacement could ever start on a later lock.
  if (HANDLE existing = OpenMutexW(SYNCHRONIZE, FALSE, kInstanceMutex)) {
    CloseHandle(existing);
    Log(L"provider", L"a scene is already running; not launching another");
    return;
  }

  if (!FileExists(kOverlayExe)) {
    Log(L"provider", L"cannot launch: %s is missing", kOverlayExe);
    return;
  }

  wchar_t videos[kMaxPlaylist][MAX_PATH] = {};
  const int count = ReadPlaylist(videos, kMaxPlaylist);
  int usable = 0;
  for (int i = 0; i < count; ++i) {
    if (FileExists(videos[i])) {
      if (usable != i) wcsncpy_s(videos[usable], MAX_PATH, videos[i], _TRUNCATE);
      usable++;
    } else {
      // Named in the log rather than skipped quietly: a playlist that silently
      // plays one clip fewer is worse than one that says so.
      Log(L"provider", L"skipping missing playlist entry: %s", videos[i]);
    }
  }
  if (usable == 0) {
    Log(L"provider", L"cannot launch: no video found (checked VideoPaths, VideoPath, and the "
                     L"ProgramData default)");
    return;
  }

  // One command line, built here and reused by every relaunch, so a retry plays
  // exactly the list the first attempt would have played.
  wchar_t cmd[MAX_PATH * 12] = {};
  swprintf_s(cmd, L"\"%s\"", kOverlayExe);
  for (int i = 0; i < usable; ++i) {
    wcscat_s(cmd, L" --file \"");
    wcscat_s(cmd, videos[i]);
    wcscat_s(cmd, L"\"");
  }

  wchar_t order[32] = L"random";
  DWORD orderBytes = sizeof(order);
  if (RegGetValueW(HKEY_LOCAL_MACHINE, kRegistryRoot, L"PlayOrder", RRF_RT_REG_SZ, nullptr, order,
                   &orderBytes) == ERROR_SUCCESS &&
      _wcsicmp(order, L"listed") == 0) {
    wcscpy_s(order, L"listed");
  }
  wcscat_s(cmd, L" --order ");
  wcscat_s(cmd, order);

  // Two or more entries means the list is meant to end: after the last one the
  // scene hands the screen back. ExitWhenDone=0 restores looping, and a single
  // entry keeps the previous behaviour unless the registry asks for otherwise.
  DWORD exitWhenDone = usable > 1 ? 1 : 0;
  DWORD exitBytes = sizeof(exitWhenDone);
  RegGetValueW(HKEY_LOCAL_MACHINE, kRegistryRoot, L"ExitWhenDone", RRF_RT_REG_DWORD, nullptr,
               &exitWhenDone, &exitBytes);
  wcscat_s(cmd, exitWhenDone ? L" --exit-when-done" : L" --loop");

  // No --mute: sound is wanted here. Audio before authentication is unusual but
  // it is a deliberate choice for this machine, and the audio path is already
  // best-effort -- if the logon environment cannot open an output device, the
  // picture is unaffected.
  //
  // --parent-pid lets the overlay end itself when this process does. Without it
  // the overlay survives a sign-in, keeps decoding, and keeps feeding audio to
  // a device -- sound with nothing on screen, which is exactly what was
  // observed.
  wchar_t tail[64] = {};
  swprintf_s(tail, L" --parent-pid %lu", GetCurrentProcessId());
  wcscat_s(cmd, tail);

  // A diagnostic switch driven from the registry rather than from the command
  // line, because the credential provider is the only thing that can start a
  // process on the logon desktop -- there is nowhere else to pass it in.
  DWORD testSound = 0;
  DWORD testSoundSize = sizeof(testSound);
  if (RegGetValueW(HKEY_LOCAL_MACHINE, kRegistryRoot, L"TestSound", RRF_RT_REG_DWORD, nullptr,
                   &testSound, &testSoundSize) == ERROR_SUCCESS &&
      testSound != 0) {
    wcscat_s(cmd, L" --test-sound");
    Log(L"provider", L"TestSound is set; asking the scene to play a wav as well");
  }

  Log(L"provider", L"launching %d entr%s: order=%s exitWhenDone=%u", usable,
      usable == 1 ? L"y" : L"ies", order, (unsigned)exitWhenDone);

  LaunchWatch* watch = new (std::nothrow) LaunchWatch();
  if (!watch) return;
  watch->exe = kOverlayExe;
  watch->cmd = cmd;
  if (!StartOnce(watch)) {
    if (watch->child) CloseHandle(watch->child);
    delete watch;
    return;
  }
  CreateThread(nullptr, 0, WatchChild, watch, 0, nullptr);
}

}  // namespace

// ---------------------------------------------------------------------------
// The provider object.
//
// It deliberately enumerates zero credentials. LogonUI aggregates providers, so
// the built-in password provider carries on untouched; this one exists only so
// that its code runs inside the logon screen's process.
// ---------------------------------------------------------------------------
class Provider final : public ICredentialProvider,
                       public ICredentialProviderSetUserArray {
 public:
  Provider() { InterlockedIncrement(&g_cRef); }
  ~Provider() { InterlockedDecrement(&g_cRef); }

  // --- IUnknown -----------------------------------------------------------
  STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
    if (!ppv) return E_INVALIDARG;
    *ppv = nullptr;
    if (riid == __uuidof(IUnknown) || riid == __uuidof(ICredentialProvider)) {
      *ppv = static_cast<ICredentialProvider*>(this);
    } else if (riid == __uuidof(ICredentialProviderSetUserArray)) {
      *ppv = static_cast<ICredentialProviderSetUserArray*>(this);
    } else {
      return E_NOINTERFACE;
    }
    AddRef();
    return S_OK;
  }

  STDMETHODIMP_(ULONG) AddRef() override {
    return (ULONG)InterlockedIncrement(&m_ref);
  }

  STDMETHODIMP_(ULONG) Release() override {
    LONG n = InterlockedDecrement(&m_ref);
    if (n == 0) delete this;
    return (ULONG)n;
  }

  // --- ICredentialProvider ------------------------------------------------

  // Returning S_OK for every scenario is intentional. E_NOTIMPL here reads as
  // "this provider does not serve this scenario" and LogonUI may then skip it
  // entirely -- including the load we are trying to observe.
  STDMETHODIMP SetUsageScenario(CREDENTIAL_PROVIDER_USAGE_SCENARIO scenario,
                                DWORD dwFlags) override {
    wchar_t desktop[160] = {};
    DescribeDesktop(desktop, ARRAYSIZE(desktop));
    Log(L"provider", L"SetUsageScenario scenario=%s(0x%08X) flags=0x%08X desktop=%s",
        ScenarioName(scenario), (unsigned)scenario, (unsigned)dwFlags, desktop);

    if (scenario == CPUS_LOGON || scenario == CPUS_UNLOCK_WORKSTATION) {
      LaunchOverlay();
    }
    return S_OK;
  }

  STDMETHODIMP SetSerialization(const CREDENTIAL_PROVIDER_CREDENTIAL_SERIALIZATION*) override {
    Log(L"provider", L"SetSerialization called (ignored)");
    return E_NOTIMPL;
  }

  // Advise/UnAdvise are part of the contract but this provider never raises
  // events, so the cookie is only remembered for a faithful UnAdvise.
  STDMETHODIMP Advise(ICredentialProviderEvents*, UINT_PTR upAdviseContext) override {
    m_adviseContext = upAdviseContext;
    return S_OK;
  }

  STDMETHODIMP UnAdvise() override {
    m_adviseContext = 0;
    return S_OK;
  }

  STDMETHODIMP GetFieldDescriptorCount(DWORD* pdwCount) override {
    if (!pdwCount) return E_INVALIDARG;
    *pdwCount = 0;
    return S_OK;
  }

  // Unreachable while the field count is zero; present so the vtable is honest.
  STDMETHODIMP GetFieldDescriptorAt(DWORD, CREDENTIAL_PROVIDER_FIELD_DESCRIPTOR**) override {
    return E_INVALIDARG;
  }

  STDMETHODIMP GetCredentialCount(DWORD* pdwCount, DWORD* pdwDefault,
                                  BOOL* pbAutoLogonWithDefault) override {
    if (!pdwCount || !pdwDefault || !pbAutoLogonWithDefault) return E_INVALIDARG;
    *pdwCount = 0;
    *pdwDefault = CREDENTIAL_PROVIDER_NO_DEFAULT;
    *pbAutoLogonWithDefault = FALSE;
    Log(L"provider", L"GetCredentialCount -> 0 (provider is idle by design)");
    return S_OK;
  }

  STDMETHODIMP GetCredentialAt(DWORD, ICredentialProviderCredential**) override {
    return E_INVALIDARG;
  }

  // --- ICredentialProviderSetUserArray ------------------------------------

  // Win10+ LogonUI queries for this. Answering it keeps the provider in the
  // normal lifecycle instead of relying on older-version behaviour.
  STDMETHODIMP SetUserArray(ICredentialProviderUserArray* users) override {
    DWORD count = 0;
    if (users) users->GetCount(&count);
    Log(L"provider", L"SetUserArray users=%u", (unsigned)count);
    return S_OK;
  }

 private:
  LONG m_ref = 1;
  UINT_PTR m_adviseContext = 0;
};

// ---------------------------------------------------------------------------
// Class factory
// ---------------------------------------------------------------------------
class ClassFactory final : public IClassFactory {
 public:
  ClassFactory() { InterlockedIncrement(&g_cRef); }
  ~ClassFactory() { InterlockedDecrement(&g_cRef); }

  STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
    if (!ppv) return E_INVALIDARG;
    *ppv = nullptr;
    if (riid == __uuidof(IUnknown) || riid == __uuidof(IClassFactory)) {
      *ppv = static_cast<IClassFactory*>(this);
      AddRef();
      return S_OK;
    }
    return E_NOINTERFACE;
  }

  STDMETHODIMP_(ULONG) AddRef() override {
    return (ULONG)InterlockedIncrement(&m_ref);
  }

  STDMETHODIMP_(ULONG) Release() override {
    LONG n = InterlockedDecrement(&m_ref);
    if (n == 0) delete this;
    return (ULONG)n;
  }

  STDMETHODIMP CreateInstance(IUnknown* outer, REFIID riid, void** ppv) override {
    if (ppv) *ppv = nullptr;
    if (outer) return CLASS_E_NOAGGREGATION;
    if (!ppv) return E_INVALIDARG;

    Provider* p = new (std::nothrow) Provider();
    if (!p) return E_OUTOFMEMORY;
    HRESULT hr = p->QueryInterface(riid, ppv);
    p->Release();
    return hr;
  }

  STDMETHODIMP LockServer(BOOL lock) override {
    if (lock) {
      InterlockedIncrement(&g_cRef);
    } else {
      InterlockedDecrement(&g_cRef);
    }
    return S_OK;
  }

 private:
  LONG m_ref = 1;
};

HRESULT CreateClassFactory(REFCLSID rclsid, REFIID riid, void** ppv) {
  if (!ppv) return E_INVALIDARG;
  *ppv = nullptr;
  if (!IsEqualCLSID(rclsid, kProviderClsid)) return CLASS_E_CLASSNOTAVAILABLE;

  ClassFactory* f = new (std::nothrow) ClassFactory();
  if (!f) return E_OUTOFMEMORY;
  HRESULT hr = f->QueryInterface(riid, ppv);
  f->Release();
  return hr;
}

}  // namespace lv
