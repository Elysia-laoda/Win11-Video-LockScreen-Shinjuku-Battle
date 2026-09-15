# LogonVideo 1.0 · Video Wallpaper for the Windows 11 Logon Screen

[简体中文](README.md) | **English**

Replaces the background of the Windows 11 logon screen with a video.

> **About the repository name**: the "Shinjuku Battle" part of
> `Win11-Video-LockScreen-Shinjuku-Battle` refers to the demo clip used during
> development. The program is independent of the video's content — any H.264 MP4
> works. **No media is bundled in this repository**; see "Media and copyright".

## Overview

| Situation | Video | Sound |
|---|---|---|
| Boot · logon screen, not yet signed in | ✅ | ❌ environment limit, see "Known limitations" |
| Lock screen via `Win+L`, after signing in | ✅ | ✅ |
| Desktop, after signing in | ✅ | ✅ |

Rendering, audio, and the "step aside and come back" behaviour on the logon screen
were all measured inside a virtual machine; see "Measured results".

---

## ⚠️ Security notice

**This component is unsigned. It is a credential provider, loaded inside the logon
UI process — the most privileged class of component on Windows, in principle able
to reach the plaintext password a user types.**

The two binaries in `bin\x64\` are **unsigned, carry no version information, and
cannot be traced to an author**. The full source therefore ships with them: **being
able to read and build it yourself is the only mitigation**, and `build\build.cmd`
rebuilds both binaries in one command.

**If you do not intend to read the code, you should not install it.**

Constraints that can be checked in the code:

- The provider **enumerates zero credentials**, never reads or writes passwords, and
  takes no keyboard input. Its only job is to be loaded by LogonUI, so that a child
  process inherits the logon desktop.
- **No third-party dependencies**: the CRT is linked statically and the import table
  holds nothing but Windows system DLLs (the list is in `NOTICE.txt`).
- **No network access**: there is no URL, telemetry or call-back in either binary.
- **Emergency stop**: `Ctrl+Alt+F11` on the logon screen. The disable flag
  **persists** and survives a reboot.
- **Off switch that does not depend on the logon screen**: `scripts\guest-stop-overlay.cmd`
  runs through vmrun, so it still works when the logon screen is covered or
  unresponsive.

## Requirements

- Windows 11 (Home and Pro behave identically)
- The video must be **H.264 / MP4**. That is the codec Media Foundation provides
  system-wide, and the only one reliably available in the logon context. HEVC, MKV
  and AV1 depend on per-user Store extensions that are not visible there.

## Install

The binaries must live in a directory **not writable by ordinary users** (any file on
the logon path that can be swapped out is equivalent to SYSTEM code execution); the
install script uses `C:\Program Files\`.

1. Copy `bin\x64\` and `scripts\` to the target machine
2. Prepare the video (see "Changing the video") at
   `C:\ProgramData\LogonVideo\video.mp4`
3. In `scripts\`, run `install.cmd` **as administrator**
4. Lock the screen (`Win+L`) or reboot

## Changing the video

The video path is read by the provider **on every lock**, so changing the video needs
**no reinstall and no reboot**: it takes effect at the next lock (or the next boot to
the logon screen). A scene already on screen keeps playing the old file until it
exits on its own.

**Option 1: replace the video at the default location** (needs administrator rights;
`C:\ProgramData\LogonVideo\` is created by the install flow and is not user-writable)

```
copy /y D:\clips\myvideo.mp4 "C:\ProgramData\LogonVideo\video.mp4"
```

**Option 2: point at another path.** The registry value takes precedence over the
default location.

```
reg add "HKLM\SOFTWARE\LogonVideo" /v VideoPath /t REG_SZ /d "D:\clips\myvideo.mp4" /f
```

Revert to the default location:

```
reg delete "HKLM\SOFTWARE\LogonVideo" /v VideoPath /f
```

**What follows the new video automatically**

| Item | Follows automatically? |
|---|---|
| Hard hand-back timeout | Yes, equals `2 × video duration` |
| Scaling and letterboxing | Yes, fitted to the video's aspect ratio |
| Target monitor | No, set by the `--monitor` launch argument; defaults to the first screen |

**Notes**

- The video sits on the logon path and is decoded by Media Foundation inside the logon
  context, so the file and its directory should stay **administrator-only writable**.
- If the media duration cannot be read, the hard hand-back does not apply and input
  detection becomes the only exit. After changing the video, `overlay.log` reports
  `media duration ... ms; handback window ... ms`.
- A high bitrate or resolution increases the per-frame upload (decoding runs in system
  memory), so transcoding to roughly 720p H.264 first is advisable.
- Transcoding example (requires ffmpeg):

  ```
  ffmpeg -i input.mkv -c:v libx264 -profile:v high -pix_fmt yuv420p -crf 20 ^
         -c:a aac -b:a 128k -movflags +faststart myvideo.mp4
  ```

## Configuration

All values live under `HKLM\SOFTWARE\LogonVideo` (administrator rights required to write).

| Value | Type | Effect |
|---|---|---|
| `VideoPath` | `REG_SZ` | Full path to the video. When absent, `%ProgramData%\LogonVideo\video.mp4` is used |
| `Disabled` | `REG_DWORD` | Non-zero makes the provider refuse to launch the scene. Written by `Ctrl+Alt+F11`; cleared by `install.cmd` |
| `TestSound` | `REG_DWORD` | Non-zero makes the scene additionally play a Windows `.wav` through winmm, to separate "the audio path is broken" from "this environment is silent by nature". Diagnostic use |

## Emergency stop and uninstall

| Method | Scope | Needs the logon screen working |
|---|---|---|
| `Ctrl+Alt+F11` on the logon screen | Disables and persists; survives reboot | Yes |
| `scripts\guest-stop-overlay.cmd` (via vmrun) | Sets the suppression flag and ends the process | **No** |
| `uninstall.cmd` as administrator | Removes everything | **No** |
| Do nothing | Hard hand-back after `2 × video duration` | No |

The last row is independent of input detection: whatever else goes wrong, the picture
is handed back on its own.

`Ctrl+Alt+F11` writes `HKLM\SOFTWARE\LogonVideo\Disabled = 1`, which works even when
the logon screen is covered and neither mouse nor keyboard responds. **Running
`install.cmd` again clears that flag**, so a single stop cannot leave later installs
silently ineffective.

If the DLL is still held open by LogonUI when uninstalling, the script schedules it
for deletion at the next boot — **so expect to reboot once after uninstalling**.

## Logs

Both processes write to `C:\ProgramData\LogonVideo\logs\`:

| File | Contents |
|---|---|
| `provider.log` | Provider loaded, `SetUsageScenario`, scene launched or refused |
| `overlay.log` | Frames decoded and presented, audio samples played, media duration, exit reason |

When investigating, use `grep` rather than `tail`: a leftover process's
`presented N frames` lines flood the file and push the interesting lines out of
`tail`'s window.

## Building from source

```
git clone https://github.com/Elysia-laoda/Win11-Video-LockScreen-Shinjuku-Battle.git
cd Win11-Video-LockScreen-Shinjuku-Battle
build\build.cmd
```

Produces `build\out\overlay.exe` and `build\out\LogonVideoProvider.dll`. Requires the
Visual Studio C++ toolset (located by the script via `vswhere`), x64.

The build script prints the import and export tables of both binaries as an automatic
check on every build: the imports **must not contain vcruntime / msvcp**, and the
exports should include the undecorated `DllGetClassObject` and `DllCanUnloadNow`.

`bin\x64\` holds prebuilt binaries of the same code for users who would rather not
install Visual Studio; a rebuild can be compared against them byte for byte to
confirm the published binaries really came from this source.

## Design notes

**A credential provider rather than a screensaver.** The logon screen runs on
winlogon's secure desktop, which ordinary processes cannot reach. A credential
provider is loaded into LogonUI's own process, and LogonUI is on that desktop, so a
process it starts inherits the logon desktop for free. A screensaver does not qualify:
its configuration applies per user, and the logon screen does not enable Direct3D
(measured: setting the system's own `ssText3d.scr` as the logon screensaver reports
"Direct3D 9.0 is needed", while the same screensaver works normally when signed in).
This is also why the scene process must be started by the provider rather than by a
scheduled task.

**The scene is a separate process.** The provider occupies only a small slot in
LogonUI's layout and cannot cover the screen; and a DLL sits on the critical path of
the logon flow, so it should do as little as possible.

**DirectComposition.** The logon screen is composited by DWM, and a swap chain handed
to DComp is composited along the same path as an ordinary window, with no need for
driver-level trickery.

**Software decode rather than DXVA.** Hardware decode may behave differently between a
signed-in desktop and the logon desktop, whereas system-memory decode is consistent in
both. At 720p / 22.5fps a frame upload is about 3.7 MB, not worth trading certainty
away for.

**The CRT is linked statically.** Dynamic linking would add a `vcruntime140.dll`
dependency to a DLL that must load inside the logon screen, where that runtime is not
guaranteed to exist.

**Input detection via `GetAsyncKeyState`, not `GetLastInputInfo`.** The latter gives a
single "last input" timestamp and cannot distinguish mouse movement from a keypress;
a lock screen is meant to sit there for a long time, so vanishing whenever the mouse is
nudged is unacceptable. Scanning per key (`0x01`–`0xFE`, including the mouse buttons)
means pure mouse movement has no virtual key at all and is excluded by construction.

**The scene steps aside on input rather than exiting.** Exiting would make it useless
precisely when it is being looked at (being looked at implies input, so the video would
survive a second or two). It now hides the picture and returns after 3 seconds of quiet.

**Presence is decided by the parent process handle.** Not by an `OpenInputDesktop`
desktop-name comparison: when `Win+L` is pressed, the desktop being shown is still the
user session's `Default` for a moment while the scene sits on `Winlogon`, so the
comparison would misread a normal transition as "the scene should not be present".
Instead the provider passes its own PID to the scene, which watches the parent handle
with a `WaitForSingleObject` thread and exits the moment the parent (LogonUI) does —
no polling, no decision branch.

## Implementation notes

- `CopyResource` requires source and destination to be exactly the same size, and
  fails silently when they differ while `Present1` still returns success. The swap
  chain is therefore created at video size and scaling is left to a DComp transform
  matrix. **A rising frame count does not mean pixels reached the screen**; that is
  verified with screenshot pixel statistics.
- The audio queue depth must be decremented in `OnBufferEnd`, otherwise it only grows
  and no new data is read once it reaches the threshold. Whether audio is actually
  playing is read from `SamplesPlayed` (the samples the device consumed), not from the
  count of packets submitted.
- The scene process lifetime must match whether it should be present at all. The
  instance mutex is held by the scene itself (lifetime = scene lifetime) and the
  provider only performs a non-owning `OpenMutex` check.
- Comments in `.def` files use `;`; `//` produces LNK4017 and is ignored.

## Known limitations

- **There is no sound on the logon screen (before authentication); this is an
  environment limit.** Measured: two independent paths were played simultaneously on
  the logon screen — winmm's `PlaySound` looping `Alarm01.wav` (a system sound, fairly
  loud) and XAudio2 playing the video's audio track. Both opened the device
  successfully (`PlaySound -> 1`, endpoint `volume=1.00 muted=0`,
  `audioSamplesPlayed` climbing in real time), and both were inaudible; both made
  about a second of sound at the moment of signing in. Two independent paths suppressed
  at once points to the environment: audio from a process in the logon session is not
  routed to the speakers until a user session exists. So **sound is available only on
  the lock screen after signing in.**
- **Multiple monitors are not implemented.** The scene covers only the chosen screen;
  the others are left as Windows has them.
- **A reboot may show the Windows Spotlight lock screen first** (rotating scenery and
  news). The cause is that "automatically restart sign-on" (ARSO) is on by default:
  after a reboot Windows signs in automatically and then locks the session, so you face
  `LockApp`'s lock screen rather than the logon screen. To go straight to the logon
  screen, set `HKLM\SOFTWARE\Policies\System\DisableAutomaticRestartSignOn = 1`.
- **Audio/video sync has not been quantified.** Two risks exist in the mechanism: the
  picture is paced by a system timer while the sound plays on the sound card's own clock
  (two independent clocks); and at startup roughly 900 ms of audio is queued before the
  first frame appears (a fixed initial bias). It looks synced in practice, but no offset
  curve was measured, so it is unknown whether this is a fixed bias or continuous drift.

## Measured results

All figures come from a virtual machine, not from inference.

**Rendering** (1280×720 video on a 2560×1600 screen)

```
D3D11 device ok featureLevel=0xB000 warp=0        <- hardware D3D11, did not fall back to WARP
visual transform scale=2.0000 offset=0.0,80.0     <- 16:9 video centred on a 16:10 screen, 80px top and bottom
run end: decoded=683 presented=683 presentFailures=0
```

The scaling arithmetic is right: 1280 → 2560 is a factor of 2.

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

The provider really is loaded by LogonUI; returning zero credentials lets LogonUI carry
on normally; password sign-in still works after installing. `desktop=Winlogon` is the
load-bearing fact — it determines which desktop the child process must inherit.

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
scripts\               install, uninstall, emergency stop, verification probes
tools\                 byte-level / section-level binary comparison scripts
```

## Verification scripts

The `guest-*.cmd` scripts in `scripts\` are the probes used for VM verification and are
kept in the repository — every number in "Measured results" was produced by them:

| Script | Purpose |
|---|---|
| `install.cmd` / `uninstall.cmd` | Install / uninstall (with rollback and residue checks) |
| `guest-probe.cmd` | Environment baseline: identity, processes, registration state, lock screen config, ARSO |
| `guest-stop-overlay.cmd` | **Emergency stop**: sets the suppression flag and ends the process (independent of the logon screen) |
| `guest-lock.cmd` | Locks the console to trigger the logon screen |
| `guest-capture.cmd` / `.ps1` | Screenshot plus pixel statistics (proving pixels reach the screen) |
| `guest-audio-probe.cmd` | Audio endpoint and device state |
| `guest-set-testsound.cmd` | Toggles the winmm diagnostic tone (append `off` to turn it off) |
| `guest-inject.cmd` / `.ps1` | **Disabled by default**: injects synthetic input. Enabling it ends the scene under test mid-experiment, so it stays on disk with the reason written in it |

Every guest script is a zero-argument `.cmd` wrapper: passing an `.exe` with arguments
or an `-interactive` switch through vmrun is unreliable (it reports the file as missing,
or exits non-zero with no output). Separately, the Windows account lockout policy is
reported by VGAuth as `Invalid user name or password for the guest OS`, indistinguishable
from a wrong password; the discriminator is the `Account active   Locked` line in
`net user <name>`.

The four scripts in `tools\` compare the output of two builds (`compare-binary`,
`compare-pe`, `diff-detail`, `compare-logs`) to decide whether a rebuild is equivalent.

## Media and copyright

**This repository contains no video, audio or image assets.** The video is supplied by
the user and must be H.264 / MP4 (see "Requirements").

The clip used for development is third-party film/animation footage and is **not part of
this open-source release**. The "Shinjuku Battle" in the repository name is only a trace
of that verification asset; it does not mean the asset is distributed with this project
in any form.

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

GPL-3.0 rather than a permissive licence was chosen because this component can get
close to the user's plaintext password: anyone should be able to obtain, check and build
the source, and derivatives must stay open as well.

## Provenance

The architecture comes from studying the third-party project `shittim-logon 1.2.1`.
**No code or assets from it are included**; what was taken is architectural. See
`NOTICE.txt`. Two specific facts this project relies on — that a signed-in lock screen is
a different situation from the logon screen, and that audio from the logon session does
not reach the speakers before a user session exists — came from that project's
documentation and binaries, consulted after measurement had failed to settle them. That
fact is recorded in `NOTICE.txt` as well.
