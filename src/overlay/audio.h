// Audio playback for the overlay.
//
// Two rules shape this file:
//
//   1. Best effort. Missing stream, missing device, unavailable audio stack --
//      all of it is logged and then ignored. The picture must never depend on
//      whether sound could be produced. This matters because the logon desktop
//      is a different environment from a signed-in one, and "does audio work
//      before authentication" is not something to bet the picture on.
//
//   2. The video is the clock. Audio is not allowed to define pacing: samples
//      are queued ahead of the video's presentation time and no further, so a
//      file whose audio and video have different packet rates cannot drift.
#pragma once

#include <windows.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <stdio.h>

// Forward-declared at global scope on purpose: the pointer travels through this header, and a
// declaration inside the namespace would name a different type from mmdeviceapi.h's.
struct IMMDevice;

namespace lv {

class AudioPlayer {
 public:
  ~AudioPlayer();

  // Opens the reader's audio stream and starts an output voice. Returns false
  // when there is nothing to play or no device to play it into; the caller
  // continues without sound.
  //
  // Start() may be called again after Stop(): a playlist switches source files,
  // and each file brings its own reader and its own audio format.
  bool Start(IMFSourceReader* reader, bool muted);

  // Tears the engine and the output voice down and returns this object to the
  // state it had before Start(). Safe when never started, and safe twice. The
  // reader is not touched: it belongs to the caller.
  void Stop();

  // Keeps roughly a second of audio queued ahead of the given presentation
  // time. Called once per video frame.
  void Pump(LONGLONG videoTimestampMs);

  // Drops everything queued. Called when the source loops, so the old tail
  // cannot overlap the new head.
  void Flush();

  bool active() const { return m_active; }
  const wchar_t* status() const { return m_status; }
  long long queuedMs() const { return m_queuedMs; }
  long long submitted() const { return m_submitted; }

  // Called from the XAudio2 voice thread when a submitted buffer has been
  // consumed. Public because the voice callback forwards to it; the locking
  // inside makes the cross-thread call safe.
  void OnBufferDone(void* context);

  // Samples the output device has actually consumed. A non-zero, advancing
  // value is the difference between "audio was queued" and "audio is playing",
  // which queue depth alone cannot tell you.
  unsigned long long samplesPlayed();

 private:
  void ReleaseAll();

  IMFSourceReader* m_reader = nullptr;
  DWORD m_streamIndex = 0;
  bool m_active = false;
  bool m_muted = false;
  wchar_t m_status[192] = L"not started";

  long long m_queuedMs = 0;
  long long m_submitted = 0;
  long long m_avgBytesPerSec = 0;
  LONGLONG m_headPositionMs = 0;

  // The render endpoint the voice was pointed at, and when its volume was last
  // re-examined. Kept so that a change caused by signing in shows up in the log
  // as a transition rather than as two unrelated readings.
  wchar_t m_endpointId[512] = {};
  float m_endpointVolume = -1.0f;
  int m_endpointMuted = -1;
  ULONGLONG m_lastEndpointCheck = 0;

  // Yielding to other programs' sound (AnimeLogon's soundyield, simplified: this program has no
  // loopback listener of its own, so there is no echo case to tell apart). Another session on the
  // output device peaking above -60 dBFS mutes the track; it comes back after three quiet seconds.
  // HKLM\SOFTWARE\LogonVideo\YieldAudio = 0 turns it off.
  // An output that goes away while it plays -- a headset that drops, a display's speakers
  // as it sleeps, a device pulled out -- is opened afresh, and the track carries on from
  // where the picture is then. AnimeLogon's audio.h does the same for its logon screen;
  // with the device simply gone, this scene would stay silent for the rest of the run.
  bool m_haveStream = false;        // the file has an audio stream (as opposed to none)
  bool m_deviceGone = false;        // the output was lost and is being retried
  bool m_aligning = false;          // discarding audio until it catches up with the picture
  LONGLONG m_alignTargetMs = 0;
  ULONGLONG m_nextReopen = 0;
  unsigned long long m_lastSamplesPlayed = 0;
  ULONGLONG m_lastSamplesTick = 0;
  WAVEFORMATEX m_wfx = {};          // to recreate the source voice on a new device

  void DropOutput();
  bool ReopenOutput(LONGLONG pictureMs);

  bool m_yieldEnabled = true;
  bool m_ducked = false;
  float m_volume = 0.0f;          // ramped toward 0 (muted/ducked) or 1
  ULONGLONG m_lastOthersPoll = 0;
  ULONGLONG m_quietSince = 0;
  IMMDevice* m_device = nullptr;  // the output device, for looking at its sessions

  void* m_engine = nullptr;   // IXAudio2*
  void* m_master = nullptr;   // IXAudio2MasteringVoice*
  void* m_voice = nullptr;    // IXAudio2SourceVoice*
  void* m_callback = nullptr; // VoiceCallback*
  CRITICAL_SECTION m_lock;
  bool m_lockReady = false;
  void** m_outstanding = nullptr;
  size_t m_outstandingCount = 0;
  size_t m_outstandingCap = 0;

  friend class VoiceCallback;
};

}  // namespace lv
