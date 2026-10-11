// Credential provider shell.
//
// Purpose (stage 1): be loaded by LogonUI.exe and do nothing else. It is the
// load event itself that we need, plus proof that a provider which enumerates
// zero credentials does not disturb the built-in password provider.
//
// The picture is deliberately not rendered here. Drawing happens in a separate
// process, because a provider's own UI area is a small slot in LogonUI's
// layout, not the screen.
#pragma once

#include <windows.h>
#include <credentialprovider.h>

namespace lv {

// {D4E7A1B2-3C5F-4A8E-9B6D-71C2F0E5A934}
//
// Both forms are authoritative and must stay in step: the registry references
// the string, CoCreateInstance references the struct. A mismatch means the DLL
// loads under one identity and answers for another, which shows up as a
// provider that silently never runs -- so the mismatch is made visible at
// startup rather than debugged later.
extern const GUID kProviderClsid;
extern const wchar_t* const kProviderClsidString;
extern const wchar_t* const kProviderName;

// Human-readable name for a usage scenario, for the log.
const wchar_t* ScenarioName(CREDENTIAL_PROVIDER_USAGE_SCENARIO scenario);

// One line describing the desktop this thread is attached to. This is the
// single most useful fact when reasoning about what can be drawn where: the
// logon screen is drawn on a different desktop than the user's shell.
void DescribeDesktop(wchar_t* out, size_t cch);

}  // namespace lv
