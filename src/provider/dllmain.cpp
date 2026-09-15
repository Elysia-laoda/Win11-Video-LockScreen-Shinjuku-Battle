// DLL entry point and COM exports.
//
// This code runs inside LogonUI.exe. Two rules shape everything here:
//
//   1. Never fail in a way that could keep the machine from being logged into.
//   2. Load nothing. The provider has no dependencies beyond kernel32/ole32, so
//      there is no DLL that could be planted next to it and picked up instead.
//
// Rule 2 is why SetDefaultDllDirectories is *not* called. That API changes the
// search order for the whole process, and this process hosts every other
// credential provider too; tightening it here to protect ourselves would risk
// breaking providers that legitimately load their own DLLs. Having no
// dependencies is the stronger guarantee, and unlike the flag it is local to us.
#include "provider.h"

#include "../common/log.h"

namespace lv {
HRESULT CreateClassFactory(REFCLSID rclsid, REFIID riid, void** ppv);

HINSTANCE g_hInstance = nullptr;
LONG g_cRef = 0;
}  // namespace lv

BOOL APIENTRY DllMain(HINSTANCE instance, DWORD reason, LPVOID) {
  switch (reason) {
    case DLL_PROCESS_ATTACH:
      lv::g_hInstance = instance;
      DisableThreadLibraryCalls(instance);
      break;
    default:
      break;
  }
  return TRUE;
}

STDAPI DllGetClassObject(REFCLSID rclsid, REFIID riid, void** ppv) {
  return lv::CreateClassFactory(rclsid, riid, ppv);
}

STDAPI DllCanUnloadNow() {
  return lv::g_cRef == 0 ? S_OK : S_FALSE;
}
