# LogonVideo 1.2 · Video Wallpaper for the Windows 11 Logon Screen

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

## What changed in 1.1

**Playlist.** `--file` may be given more than once; every file listed in
`HKLM\SOFTWARE\LogonVideo\VideoPaths` (`REG_MULTI_SZ`) plays once and the last one
**hands the screen back** instead of looping for ever. `PlayOrder` is `random` (the
default) or `listed`; the shuffle happens once at startup and is written to the log, so
which clip played can be checked afterwards. A single file keeps the old looping
behaviour.

**The emergency stop is no longer one-way.** `Ctrl+Alt+F11` now **parks the scene for
15 minutes** (`HoldMinutes`, 1-1440) and it comes back on its own. 1.0 wrote the
permanent flag `Disabled = 1`, so one accidental press -- or one stop during a test --
kept the scene away at every later boot and every later lock, with a single log line as
the only trace. `scripts\config.cmd disable` is now the only path that writes that flag.

**One command-line entry point.** `scripts\config.cmd`:

| Command | Effect |
|---|---|
| `config.cmd status` | Registration, both switches, each playlist entry and whether it exists, running processes, log tails |
| `config.cmd enable` / `disable` | The permanent switch (administrator) |
| `config.cmd hold [minutes]` | Park the scene for a while (administrator) |
| `config.cmd videos <folder or file>` | Register every `.mp4`/`.m4v`/`.mov` in the folder as the playlist (administrator) |
| `config.cmd order random|listed` | Playback order (administrator) |
| `config.cmd exit-when-done 0|1` | Hand the screen back after the last entry (administrator) |
| `config.cmd still [ms]` | Bake one frame of the video and set it as the lock screen image (administrator) |
| `config.cmd still-clear` | Undo that (administrator) |
| `config.cmd logs [file]` | Collect state, screens, media and logs into one file |

**The lock screen picture follows.** Before the scene composites, and again after it
leaves, the screen shows the operating system's own lock screen image; when the two are
not the same picture the change between them is visible. `config.cmd still` bakes one
frame through the **same fit function the live path uses**, writes a screen-sized JPEG
and points `PersonalizationCSP` at it. It samples six positions and keeps the brightest,
most coloured frame, because a video's first frame is often a fade-in from black.
`config.cmd still-clear` restores what was there before.

**A sturdier launch path.** Before starting the scene the provider checks that the
overlay exists and that the video files really do (a missing entry is named in the log
instead of quietly reducing the playlist); a scene that dies within 20 seconds is
relaunched at most three times, five seconds apart, each attempt logged. The three
intentional exits -- LogonUI gone, playlist finished, emergency park -- never trigger a
relaunch.

**Logs are UTF-8 with a BOM.** In 1.0 they were UTF-16LE without one, which every text
tool read as single-byte characters.

**New options.** `--order random|listed`, `--exit-when-done`, `--loop`,
`--extract-still <bmp>` (bake a still and exit; no window, no D3D device),
`--still-scan`, `--still-size WxH`.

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
- **Emergency stop**: `Ctrl+Alt+F11` on the logon screen. The scene is parked for
  15 minutes and returns on its own; `config.cmd disable` is the permanent switch.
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

1. Unpack the whole package onto the target machine (`install.cmd` looks for the
   binaries beside itself and in `..\bin\x64\`)
2. Prepare the video (see "Changing the video"): a single file at
   `C:\ProgramData\LogonVideo\video.mp4`, or several in
   `C:\ProgramData\LogonVideo\videos\` registered with
   `scripts\config.cmd videos C:\ProgramData\LogonVideo\videos`
3. Run `scripts\install.cmd` **as administrator**; it stages both binaries, clears
   both stop switches, checks the media and prints the armed state
4. Lock the screen (`Win+L`) or reboot

`scripts\config.cmd status` reports the state at any time: registration, both switches,
each playlist entry and whether it exists, running processes, log tails.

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

**Option 2: a playlist.** Register several files; they play in the order given by
`PlayOrder`, once each, and the screen is handed back after the last one.

```
scripts\config.cmd videos D:\clips            :: every .mp4/.m4v/.mov in the folder
scripts\config.cmd order random               :: default
scripts\config.cmd exit-when-done 1           :: the default when the list has more than one entry
```

**Option 3: point at another path.** The registry value takes precedence over the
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
| `VideoPaths` | `REG_MULTI_SZ` | The playlist, one file per entry |
| `VideoPath` | `REG_SZ` | A single video, used when `VideoPaths` is absent |
| `PlayOrder` | `REG_SZ` | `random` (default) or `listed` |
| `ExitWhenDone` | `REG_DWORD` | 1 = hand the screen back after the list; 0 = loop. Default: 1 with more than one entry, 0 with one |
| `Monitor` | `REG_DWORD` | Which screen to cover (0 = primary, N = the Nth; falls back to primary) |
| `Disabled` | `REG_DWORD` | Permanent off. Only `config.cmd disable` writes it |
| `HoldUntil` | `REG_QWORD` | When the emergency park expires, in Unix seconds; it lapses by itself |
| `HoldMinutes` | `REG_DWORD` | Length of that park, default 15 |
| `TestSound` | `REG_DWORD` | Non-zero makes the scene additionally play a Windows `.wav` through winmm, to separate "the audio path is broken" from "this environment is silent by nature". Diagnostic use |

## Emergency stop and uninstall

| Method | Scope | Needs the logon screen working |
|---|---|---|
| `Ctrl+Alt+F11` on the logon screen | Steps aside at once and **parks for 15 minutes** (`HoldMinutes`); returns by itself | Yes |
| `config.cmd hold N` (administrator) | Parks for N minutes; returns by itself | **No** |
| `config.cmd disable` (administrator) | Off until `config.cmd enable` | **No** |
| `scripts\guest-stop-overlay.cmd` (via vmrun) | Sets the permanent flag and ends the process | **No** |
| `uninstall.cmd` as administrator | Removes everything | **No** |
| Do nothing | The playlist ends and the screen is handed back | No |

`Ctrl+Alt+F11` and the permanent switch are **two different things**: "not right now"
and "not ever". 1.0 collapsed them into one permanent flag, so one accidental press on
the logon screen -- or one stop during a test -- kept the scene away at every later boot
and lock. The park's expiry is `HKLM\SOFTWARE\LogonVideo\HoldUntil` (Unix seconds),
and `config.cmd status` renders it as minutes remaining and an expiry time.

The hand-back is still independent of input detection: with a playlist it is "the sum of
all entries plus 60 seconds", while looping it is "entry duration times two".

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

Both files are UTF-8 with a BOM, so `Get-Content`, `Select-String`, `grep` and any editor
read them without an encoding flag. `config.cmd logs` writes a single report file
containing the state, the screens, the media list and both logs.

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

**Audio, version 2 (2026-11-19, ported from AnimeLogon)**

A correction first: "sound before sign-in is impossible" was incomplete. The reference
project (github.com/helloyork/AnimeLogon, MPL-2.0) states in its overlay audio source that
**Windows lets only `AudioCategory_SoundEffects` through before anybody signs in**. Until
1.2 this project used the default category (GameEffects), so samples were consumed by the
engine and never reached the device.

Five ideas were ported: the SoundEffects category with its fades; the output device
remembered from the last sign-in for the boot screen; yielding the track while another
program is audible (three quiet seconds before it returns); an output that goes away being
opened afresh (a watchdog notices samples no longer being consumed and reopens every two
seconds, audio behind the picture discarded until the two line up -- measured on 2026-12-09
by stopping the guest's audio service and starting it again); and looping a track at the
picture's length rather than the file's (recorded, not implemented: this project seeks both
streams back to zero each pass, so the drift resets). None of it was copied verbatim; see
`NOTICE.txt` for the attribution.

Measured with a standalone probe (`D:\dshproject\logonvideo\audiotest`, no product code):

| State | Category | Device meter (`IAudioMeterInformation`) |
|---|---|---|
| Signed-in lock screen | `game` | **0.3662** |
| Signed-in lock screen | `sound` | **0.5925** |
| Cold logon screen (nobody signed in) | `sound` | **0.3662** (the device is rendering) |

**2026-12-09: the answer, after being wrong twice.** The first implementation of this audio
design set the output voice to zero when it opened and never faded it in -- `Pump()` was
missing the volume ramp. From 1.2 onward the scene was therefore playing in silence: the
engine consumed samples, the device meter moved, the log said `audio: playing`, and the
speakers heard nothing. The same day had a second disturbance: VMware was sending the VM's
audio to a **ToDesk virtual audio endpoint**, so the host's speakers measured nothing either.

With both corrected (host card specified in the VM's settings, volume ramp in place), measured
on the host's internal speakers:

| State | Host loopback |
|---|---|
| Signed-in lock screen | peak **0.43668** / RMS −24.4 dBFS |
| **Cold logon screen, nobody signed in** | peak **0.98509** / RMS **−7.66 dBFS**, re-measured over 25 s at RMS −7.19 dBFS |
| Host 440 Hz tone (chain check) | peak 0.36624 / RMS −13.5 dBFS |

So the logon screen does have sound, and the three requirements are: the SoundEffects
category, a volume that actually rises, and a VM whose audio reaches the speakers. The first
two are this project's code, the third is the environment. The three earlier negatives also
make a useful rule: **"the device is rendering" and "it can be heard" are different claims**, and
only an external loopback settles the second one.


**Device loss and recovery (measured 2026-12-09):** stopping the guest's audio service while
the scene plays gives

```
audio: the output stopped consuming samples (played=3142126); reopening it
audio endpoint: no default render endpoint hr=0x80070490        (retries every 2 s)
audio: output reopened on '...'; the track resumes at the picture
audio: caught up with the picture at 84404 ms
```

The probe also exposed a measurement trap: this VM's output is VMware's virtual sound
card, so whether the host-side WASAPI loopback can hear it depends on which physical device
the host is playing through. On the night of 2026-11-19 the host's default output was a
Bluetooth headset endpoint that was not actually producing sound -- even the host's own wav
was digital silence on the loopback. So whether the cold logon screen is *audible* still
needs one more measurement with a real output device; until then the honest statement is:
the device renders, and the log says `category SoundEffects`.

## Known limitations

- **There is no sound on the logon screen (before authentication); this is an
  environment limit.** Measured: two independent paths were played simultaneously on
  the logon screen — winmm's `PlaySound` looping `Alarm01.wav` (a system sound, fairly
  loud) and XAudio2 playing the video's audio track. Both opened the device
  successfully (`PlaySound -> 1`, endpoint `volume=1.00 muted=0`,
  `audioSamplesPlayed` climbing in real time), and both were inaudible; both made
  about a second of sound at the moment of signing in. Two independent paths suppressed
  at once points to the environment: audio from a process in the logon session is not
  routed to the speakers until a user session exists.
- **The rule is "is there an authenticated session", not "what does the screen look
  like".** Re-measured 2026-10-11 through a host-side WASAPI loopback: the
  unauthenticated logon screen is digital silence at the host mixer (four loopback
  devices, peak 0.0 / -180 dBFS, while the guest's sample counter kept rising), and the
  same code on a signed-in lock screen reads peak 0.985 / RMS -7.4 dBFS.
  The "the logon screen made sound" observed on 2026-11-19 was **not a breakthrough**:
  that machine has **ARSO (automatic restart sign-on)** armed -- a Windows Update restart
  stamped `AutoLogonSID`, and every boot since signs `lab` in within 10-20 seconds and
  locks immediately (a type-2 logon right after boot, then a Winlogon lock
  notification). The screen looks like a logon screen while an authenticated session
  already exists behind it, so audio is routed. Set
  `DisableAutomaticRestartSignOn = 1` to get the plain, silent logon screen back; keep
  it, and the boot screen is a lock screen with sound.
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

**Playlist and persistence** (2026-10-11, in the VM)

```
provider: SetUsageScenario scenario=CPUS_LOGON desktop=Winlogon
provider: launching 2 entries: order=random exitWhenDone=1
provider: launched overlay pid=3616
overlay : playlist: 2 entries, order=random, exitWhenDone=1, total 477717 ms:
          ...\b-shinjuku.mp4 -> ...\a-kuxia.mp4     <- shuffled order, checkable afterwards
overlay : playlist finished: 2 entries played; handing the screen back
overlay : run end: decoded=1322 presented=1321 presentFailures=0 exit=playlist-complete
```

Those lines come from one round: the scene appeared by itself after a boot, played both
clips once each, exited and handed the screen back. The same happens on `Win+L` in a
signed-in session (`CPUS_UNLOCK_WORKSTATION`); the frame baked by `config.cmd still` is
what the lock screen shows until the scene composites -- the same picture by construction.

**Emergency park** (same round)

```
overlay : input: scene hidden ... keys=0x11,0xA2 chord=[ctrl=1 alt=0 f11=0]
overlay : EMERGENCY STOP: Ctrl+Alt+F11 seen; parking the scene and handing back
overlay : emergency stop: scene parked for 15 minutes (HoldUntil=1791712077)
provider: not launching: parked by the emergency stop until 1791712077 ...
```

Parked through a reboot and still parked after it, with `Disabled` never written; cleared
by the expiry or by `config.cmd enable` -- both paths measured.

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
scripts\               install, uninstall, emergency stop, configuration entry point,
                       verification probes
  config.cmd / config.ps1  status, permanent switch, park, playlist, still, log report
tools\                 byte-level / section-level binary comparison scripts
```

## Verification scripts

The `guest-*.cmd` scripts in `scripts\` are the probes used for VM verification and are
kept in the repository — every number in "Measured results" was produced by them:

| Script | Purpose |
|---|---|
| `install.cmd` / `uninstall.cmd` | Install / uninstall (stages both binaries, arms the scene, checks the media, rollback and residue checks) |
| `config.cmd` | State and every setting: permanent switch, park, playlist, order, still frame, log report |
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

Version 1.1 also studied that project's 2026 release, `shittim-logon 1.6.0`: its shipped
`README.txt` and licence, and the documentation of its public source repository
(`github.com/helloyork/shittim-logon`, MIT). Two of its conclusions shaped this version:
**the lock screen picture has to come from the same camera as the live render** (or the
change between the two is visible), and **on that desktop, drawing and input cannot be
separated** (so this project keeps stepping aside on input instead of punching a
click-through hole in a window region). The still-frame feature implements the first of
those as a concept, not as code; the second is recorded here to explain why there is no
click-through work in this project.
