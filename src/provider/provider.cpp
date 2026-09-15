#include "provider.h"

#include "../common/log.h"

#include <new>
#include <stdio.h>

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

bool StopFlagSet() {
  DWORD value = 0;
  DWORD cb = sizeof(value);
  if (RegGetValueW(HKEY_LOCAL_MACHINE, kRegistryRoot, L"Disabled", RRF_RT_REG_DWORD, nullptr,
                   &value, &cb) != ERROR_SUCCESS) {
    return false;
  }
  return value != 0;
}

void LaunchOverlay() {
  if (StopFlagSet()) {
    // The escape hatch. Checked before anything else so that a half-broken
    // build can be silenced from a console without touching the logon screen.
    Log(L"provider", L"overlay launch suppressed: Disabled flag is set");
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

  wchar_t video[MAX_PATH] = {};
  DWORD cb = sizeof(video);
  if (RegGetValueW(HKEY_LOCAL_MACHINE, kRegistryRoot, L"VideoPath", RRF_RT_REG_SZ, nullptr, video,
                   &cb) != ERROR_SUCCESS) {
    wchar_t data[MAX_PATH] = {};
    if (!GetDataDir(data, MAX_PATH)) return;
    swprintf_s(video, L"%s\\video.mp4", data);
  }

  // --parent-pid lets the overlay end itself when this process does. Without it
  // the overlay survives a sign-in, keeps decoding, and keeps feeding audio to
  // a device -- sound with nothing on screen, which is exactly what was
  // observed.
  wchar_t cmd[MAX_PATH * 3] = {};
  swprintf_s(cmd, L"\"%s\" --file \"%s\" --parent-pid %lu", kOverlayExe, video,
             GetCurrentProcessId());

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

  STARTUPINFOW si = {};
  si.cb = sizeof(si);
  PROCESS_INFORMATION pi = {};
  if (CreateProcessW(kOverlayExe, cmd, nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) {
    Log(L"provider", L"launched overlay pid=%lu video=%s", pi.dwProcessId, video);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
  } else {
    Log(L"provider", L"CreateProcess failed err=%lu exe=%s", GetLastError(), kOverlayExe);
  }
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
