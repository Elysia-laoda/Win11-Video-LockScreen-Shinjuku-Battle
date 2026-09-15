# LogonVideo 1.0 · Video Wallpaper for the Windows 11 Logon Screen

[简体中文](README.md) | **English**

Replaces the background of the Windows 11 logon screen with a video.

> **About the repository name**: the "Shinjuku Battle" part of
> `Win11-Video-LockScreen-Shinjuku-Battle` refers to the demo clip used during
> verification. The program itself is agnostic about the video — any H.264 MP4
> works. **No media is bundled in this repository**; see "Media and copyright".

What each situation can get you is different. This is measured, not a design goal:

| Situation | Video | Sound |
|---|---|---|
| Boot · logon screen, not yet signed in | ✅ | ❌ blocked by the environment, see "Known limitations" |
| Lock screen via `Win+L`, after signing in | ✅ | ✅ |
| Desktop, after signing in | ✅ | ✅ |

Rendering, audio, and the "step aside and come back" behaviour on the logon screen
were all measured inside a virtual machine.

---

## ⚠️ Read this before installing

**This is an unsigned credential provider. A credential provider is loaded inside
the logon UI process, which makes it the most privileged class of component on
Windows — in principle it can reach the plaintext password you type.**

The two binaries in `bin\x64\` are **unsigned, carry no version information, and
cannot be traced to an author**. That is exactly why the full source ships with
them: **it is the only mitigation — you can read it and build it yourself.**
`build\build.cmd` rebuilds both binaries in one command.

If you do not intend to read the code, **you should not install it.**

The self-imposed constraints, each one checkable:

- The provider **enumerates zero credentials**, never touches passwords, and takes
  no keyboard input. Its only job is to *be loaded by LogonUI*, so that a child
  process inherits the logon desktop.
- **No third-party dependencies**: the CRT is linked statically, and the import
  table holds nothing but Windows system DLLs (the list is in `NOTICE.txt`).
- **No network access**: there is no URL, no telemetry and no call-back anywhere in
  either binary.
- **Emergency stop**: press `Ctrl+Alt+F11` on the logon screen. It **persists** the
  disable flag, so a restart does not bring the scene back.
- **Out-of-band off switch**: `scripts\guest-stop-overlay.cmd` runs through vmrun and
  **does not depend on the logon screen working at all** — so it still works when
  the logon screen is covered.

The risk has not been removed, only laid out in front of you. Installing on a real
machine is your call.

---

## Install

The binaries must live somewhere **not writable by ordinary users** (any file on the
logon path that can be swapped out is equivalent to SYSTEM code execution). The
install script uses `C:\Program Files\`.

1. Copy `bin\x64\` and `scripts\` to the target machine
2. Prepare the video: **H.264 in MP4** (see "Requirements"), placed at
   `C:\ProgramData\LogonVideo\video.mp4`
3. In `scripts\`, run `install.cmd` **as administrator**
4. Lock the screen (`Win+L`) or reboot — the video should appear

To uninstall, run `scripts\uninstall.cmd` as administrator. If the DLL is still held
open by LogonUI, the script schedules it for deletion at the next boot — **so expect
to reboot once after uninstalling**.

## Emergency stop

| Method | Scope | Needs the logon screen working? |
|---|---|---|
| `Ctrl+Alt+F11` on the logon screen | Disables and persists; survives reboot | Yes |
| `scripts\guest-stop-overlay.cmd` (via vmrun) | Sets the suppression flag and kills the process | **No** |
| `uninstall.cmd` as administrator | Removes everything | **No** |
| Do nothing at all | The picture is handed back after 13 min 25 s | No |

The last row is a **hard hand-back that is independent of input detection**: whatever
else goes wrong, the picture comes back on its own. The interval is derived from the
media duration (two passes), so it follows a different video automatically.

`Ctrl+Alt+F11` writes `HKLM\SOFTWARE\LogonVideo\Disabled = 1`, which works even when
the logon screen is covered and neither mouse nor keyboard responds. **Running
`install.cmd` again clears that flag** — otherwise a single accidental stop would
silently disable every future install.

## Logs

Both processes write to `C:\ProgramData\LogonVideo\logs\`:

| File | Contents |
|---|---|
| `provider.log` | Provider loaded, `SetUsageScenario`, scene launched / refused |
| `overlay.log` | Frames decoded, frames presented, audio samples played, exit reason |

When investigating, use `grep` rather than `tail`: a leftover process's
`presented N frames` lines flood the file and push the interesting lines out of
`tail`'s window. And **a rising frame count does not mean pixels reached the
screen** — that one cost a full afternoon, see "Pitfalls".

## Requirements

- Windows 11 (Home and Pro behave identically)
- The video must be **H.264 / MP4**. That is the codec Media Foundation provides
  system-wide, and therefore the only one reliably available in the logon context.
  HEVC, MKV and AV1 depend on per-user Store extensions that are **not visible there**.
- Video path: `C:\ProgramData\LogonVideo\video.mp4`
  (a different location can be set via `HKLM\SOFTWARE\LogonVideo\VideoPath`)

---

## Measured results

All figures come from a virtual machine, not from inference.

**Rendering** (1280×720 video on a 2560×1600 screen)

```
D3D11 device ok featureLevel=0xB000 warp=0        <- hardware D3D11, did not fall back to WARP
visual transform scale=2.0000 offset=0.0,80.0     <- 16:9 video centred on a 16:10 screen, 80px top and bottom
run end: decoded=683 presented=683 presentFailures=0
```

The scaling arithmetic is right: 1280 → 2560 is a factor of 2. (Aside: there was
once a case of "the log reports 547 frames presented, the screen is black". The root
cause was `CopyResource` requiring source and destination to be the same size — see
"Pitfalls". **A rising frame count does not mean pixels reached the screen.**)

**Audio** (signed-in desktop, 35-second run)

```
audio: playing 2ch 44100Hz 16bit
audioSamplesPlayed=1553644   -> 1553644 / 44100 = 35.2 seconds
```

Audio played for 35.2 seconds out of a 35-second run: real-time, no underrun.
`SamplesPlayed` counts in frames (40 packets × 1024 samples = 40960, consistent with
earlier readings).

**Credential provider** (logon screen log)

```
SetUsageScenario scenario=CPUS_LOGON desktop=Winlogon
SetUserArray users=1
GetCredentialCount -> 0 (provider is idle by design)
```

The provider really is loaded by LogonUI; returning zero credentials lets LogonUI
carry on normally; **password sign-in still works after installing** (verified by
hand). `desktop=Winlogon` is the load-bearing fact — it determines which desktop the
child process must inherit.

---

## Known limitations

- **There is no sound on the logon screen (before authentication). This is an
  environment boundary.** Measured: two entirely different paths were played
  simultaneously on the logon screen — winmm's `PlaySound` looping `Alarm01.wav`
  (loud, system sound) and XAudio2 playing the video's audio track. Both opened the
  device successfully (`PlaySound -> 1`, endpoint `volume=1.00 muted=0`,
  `audioSamplesPlayed` climbing in real time), and **both were inaudible**; both
  **made about one second of sound at the moment of signing in**. Two independent
  paths suppressed at the same time can only be environmental: audio from a process
  in the logon session is not routed to the speakers until a user session exists.
  The chime Windows itself plays at sign-in is the same switch closing. So **sound is
  only to be expected on the lock screen after signing in.**
- **Multiple monitors are not implemented.** The scene covers only the chosen screen;
  the others are left as Windows has them.
- **A reboot may show the Windows Spotlight lock screen first** (rotating scenery plus
  news). The cause is that "automatically restart sign-on" (ARSO) is on by default:
  after a reboot Windows signs in automatically and then locks the session, so you are
  looking at `LockApp`'s lock screen rather than the logon screen. To go straight to
  the logon screen, set
  `HKLM\SOFTWARE\Policies\System\DisableAutomaticRestartSignOn = 1`.
- **Audio/video sync has not been quantified.** Two risks exist in the mechanism: the
  picture is paced by a system timer while the sound is played on the sound card's own
  clock (two independent clocks); and at startup roughly 900 ms of audio is queued
  before the first frame appears (a fixed initial bias). **It looks synced in
  practice, but no offset curve was ever measured**, so it is unknown whether this is
  a fixed bias or a continuous drift. Fixing it requires measuring it first.

---

## Building from source

```
git clone https://github.com/Elysia-laoda/Win11-Video-LockScreen-Shinjuku-Battle.git
cd Win11-Video-LockScreen-Shinjuku-Battle
build\build.cmd
```

Produces `build\out\overlay.exe` and `build\out\LogonVideoProvider.dll`.
Requires the Visual Studio C++ toolset (the script locates it with `vswhere`), x64.

The build script prints the import and export tables of both binaries — the imports
**must not contain vcruntime / msvcp**, and the exports should include the undecorated
`DllGetClassObject` and `DllCanUnloadNow`. These two checks run on every build; they
are not a one-off inspection.

`src\` and `bin\x64\` are two forms of the same code: `bin\x64\` holds the prebuilt
binaries for people who would rather not install Visual Studio, and the two can be
checked against each other. Comparing a rebuild against `bin\x64\` byte for byte
confirms that the published binary really was built from this source.

## Key design decisions

**Why a credential provider and not a screensaver.**
The logon screen runs on winlogon's **secure desktop**, which ordinary processes
cannot reach. A credential provider is loaded into LogonUI's own process, and LogonUI
is on that desktop — so a process it starts inherits the logon desktop for free. A
screensaver cannot do this: its configuration applies per user, and **the logon screen
does not enable Direct3D** (measured: setting the system's own `ssText3d.scr` as the
logon screensaver immediately reports "Direct3D 9.0 is needed", while the same
screensaver behaves normally when signed in). This is also why the scene process must
be started by the **provider** and not by a scheduled task.

**Why the scene is a separate process.** The provider occupies only a small slot in
LogonUI's layout and cannot cover the screen; and a DLL should do as little as
possible — it sits on the critical path of the logon flow.

**Why DirectComposition.** The logon screen is composited by DWM, and a swap chain
handed to DComp is composited along the same path as an ordinary window, so no
driver-level trickery is needed.

**Why software decode rather than DXVA.** Hardware decode is exactly the kind of thing
that may behave differently between a signed-in desktop and the logon desktop, whereas
system-memory decode behaves the same in both. At 720p/22.5fps a frame upload is about
3.7 MB, which is not worth trading certainty away for.

**Why the CRT is linked statically.** Dynamic linking would add a `vcruntime140.dll`
dependency to a DLL that must load inside the logon screen, where the runtime is not
guaranteed to be present.

**Why input detection does not use `GetLastInputInfo`.** It reports only one "last
input" timestamp, which cannot distinguish mouse movement from a keypress — and the
whole point of a lock screen is long, static display, so vanishing whenever the mouse
is nudged is unacceptable. `GetAsyncKeyState` is scanned per key instead (`0x01`–`0xFE`,
including the mouse buttons); pure mouse movement has no virtual key at all, so it is
excluded by construction.

**Why input makes the scene step aside rather than exit.** Exiting would make the
scene useless precisely when it is being looked at (being looked at implies input, so
the video would survive a second or two). Instead the picture is hidden and comes back
after 3 seconds of quiet.

**Why not `OpenInputDesktop` to decide "am I still being displayed".** It was tried and
removed. When `Win+L` is pressed, the desktop being shown is still the user session's
`Default` for a moment, while the scene is on `Winlogon` — so a normal transition was
misread as "I should not be here", and the scene killed itself in 0.6 seconds. The fix
is **parent-process monitoring**: the provider passes its own PID to the scene, and the
scene starts a thread that does `WaitForSingleObject` on the parent handle — the moment
the parent (LogonUI) disappears, it exits. No polling, no "detection failed" branch,
entirely deterministic.

---

## Pitfalls

Ordered by "would step on this again if it were not written down".

**`CopyResource` requires source and destination to be exactly the same size.**
Initially the swap chain was created at screen size while the upload texture was at
video size. The call failed silently every time, the back buffer stayed black, and
`Present1` returned success anyway — so the log cheerfully reported "365 frames
presented" over a black screen. The fix: size the swap chain to the video and let a
DComp transform matrix do the scaling (the GPU does it as part of compositing anyway),
and start checking the `CopyResource` / `Present1` HRESULTs.
**Lesson: a frame count alone looks like success; you have to verify pixels actually
reached the screen.**

**The audio queue depth must be decremented from the completion callback.** Missing
that step in `OnBufferEnd` means the depth only ever grows; once it hits the threshold
no new data is ever read — which showed up as 0.9 seconds of sound played in 20
seconds. **Looking only at "packets submitted" looks fine**; what exposed it was
`SamplesPlayed` (the samples the device actually consumed).

**Process lifetime must line up with "should I be here at all".** The scene survived a
sign-in: its window was on a desktop no longer being shown (no picture) but it kept
decoding and pushing audio (sound with nothing on screen). At the same time the
instance mutex was held by the provider with a lifetime of the whole LogonUI session —
so once the scene was mistakenly killed, no replacement could ever start. Both were
fixed together: parent-process monitoring handles exiting, and the mutex is now held by
**the scene itself** (lifetime = scene lifetime), with the provider only doing a
non-owning `OpenMutex` check.

**"Protections I added" damaging the main flow, twice.** Once it was "if I cannot
decide, do not exit"; once it was a desktop-name comparison misfiring on `Win+L`.
Lesson: a redundant safety net added to the main flow must name the **specific**
scenario it covers that the main mechanism does not — otherwise it brings more risk
than benefit.

**`vmrun` guest operations fail silently.** Passing a `.exe` with arguments is
unreliable (repeatedly "A file was not found", or a non-zero exit with no output at
all); a `.cmd` with `-interactive` also reports the file as missing. What is reliable
is always a **zero-argument `.cmd` wrapper**. Also, **copies silently fail when a
running process holds the file** — hash-check after deploying, and do not trust the
command's echo.

**Comments in `.def` files use `;`** — `//` produces LNK4017 and is ignored.

**Use `grep`, not `tail`, to read the log.** A leftover process's `presented N frames`
lines flood it and push the key lines out of `tail`'s window, which caused a
misdiagnosis of "the log is not being written".

**A Windows account lockout disguises itself as a wrong password.** Repeated failed
authentications (including vmrun's) trip the lockout policy, and VGAuth reports
"account is locked out" as `Invalid user name or password for the guest OS` — word for
word identical to a genuinely wrong password. The discriminator is the
`Account active   Locked` line in `net user <name>`. On a lab machine it is worth
setting `net accounts /lockoutthreshold:0` to turn the policy off.

---

## Layout

```
README.md              Chinese (primary)
README.en.md           this file
NOTICE.txt             third-party and provenance notes, incl. the attribution of prior art
LICENSE                GPL-3.0
bin\x64\               prebuilt binaries (unsigned)
  overlay.exe            the scene renderer
  LogonVideoProvider.dll the credential provider
build\build.cmd        build script (with automatic import/export checks)
src\common\            shared logging
src\provider\          the credential provider
src\overlay\           the scene process: D3D11 + DirectComposition + Media Foundation
scripts\               install, uninstall, emergency stop, and the verification probes
tools\                 PowerShell scripts for byte-level / section-level binary comparison
```

## Verification scripts

The `guest-*.cmd` scripts in `scripts\` are the probes used for VM verification. They
ship with the package because every number in "Measured results" was produced by them:

| Script | Purpose |
|---|---|
| `install.cmd` / `uninstall.cmd` | Install / uninstall (with rollback and residue checks) |
| `guest-probe.cmd` | Environment baseline: identity, processes, registration state, lock screen config, ARSO |
| `guest-stop-overlay.cmd` | **Emergency stop**: sets the suppression flag and kills the process (independent of the logon screen) |
| `guest-lock.cmd` | Locks the console to trigger the logon screen |
| `guest-capture.cmd` / `.ps1` | Screenshot plus pixel statistics (proving pixels actually reach the screen) |
| `guest-audio-probe.cmd` | Audio endpoint and device state |
| `guest-set-testsound.cmd` | Toggles the winmm diagnostic tone (append `off` to turn it off) |
| `guest-inject.cmd` / `.ps1` | **Disabled by default**: injects synthetic input. Leaving it enabled kills the scene under test mid-experiment, so it stays on disk with the reason written in it rather than being deleted |

The four scripts in `tools\` compare the output of two builds (`compare-binary`,
`compare-pe`, `diff-detail`, `compare-logs`); they are how "is this rebuild
equivalent?" gets answered.

## Media and copyright

**This repository contains no video, audio or image assets.** The video is supplied by
the user and must be H.264 / MP4 (see "Requirements").

The clip used for the demo is third-party film/animation footage. **It is not part of
this open-source release and should not be passed around.** The "Shinjuku Battle" in
the repository name is only a trace of what was used during verification; it does not
mean that asset is distributed with this project in any form. The program itself is
independent of the video's content.

## License

[GPL-3.0](LICENSE), full text in `LICENSE`.

```
Copyright (C) 2026 Elysia-laoda

This program is free software: you can redistribute it and/or modify it under
the terms of the GNU General Public License as published by the Free Software
Foundation, either version 3 of the License, or (at your option) any later
version.

This program is distributed in the hope that it will be useful, but WITHOUT ANY
WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A
PARTICULAR PURPOSE. See the GNU General Public License for more details.
```

GPL-3.0 rather than a permissive licence was chosen because this project provides **a
component that can get close to the user's plaintext password**: anyone should be able
to obtain the source, check it and build it themselves, and derivatives must stay open
as well.

## Provenance

The architecture comes from studying the third-party project `shittim-logon 1.2.1`.
**No code or assets from it are included**; what was taken is architectural. See
`NOTICE.txt`. Two specific facts this project relies on — that a signed-in lock screen
is a different situation from the logon screen, and that audio from the logon session
does not reach the speakers before a user session exists — came from its documentation
and binaries, and that was read *after* measurement had failed to settle them. That
fact is recorded in `NOTICE.txt` too.
