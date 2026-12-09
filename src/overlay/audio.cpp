#include "audio.h"

#include "../common/log.h"

#include <wtsapi32.h>
#include <xaudio2.h>
// IAudioSessionManager2 and friends, for the yielding below.
#include <audiopolicy.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mferror.h>
#include <mmdeviceapi.h>
#include <endpointvolume.h>

#include <new>
#include <stdio.h>

#pragma comment(lib, "xaudio2_8.lib")
// WTSQueryUserToken: whether anybody is signed in, which decides whose default device matters.
#pragma comment(lib, "wtsapi32.lib")
#pragma comment(lib, "advapi32.lib")

namespace lv {

namespace {
constexpr wchar_t kChannel[] = L"overlay";

// How far ahead of the picture audio is allowed to run. Big enough to absorb
// the jitter between two independent decode paths, small enough that a loop
// does not leave a second of stale tail behind.
constexpr long long kAheadMs = 900;

// One submitted packet. The duration travels with the data because the
// completion callback is the only place that can give the lookahead window
// back, and by then the sample object is long gone.
struct AudioChunk {
  BYTE* data;
  long long ms;
};

// GUIDs are written out rather than taken from the headers' symbols, because
// those symbols need uuid.lib or an INITGUID dance, and two constants are
// cheaper than widening the dependency list of a binary that runs at the logon
// screen.
const CLSID kMmDeviceEnumerator = {
    0xBCDE0395, 0xE52F, 0x467C, {0x8E, 0x3D, 0xC4, 0x57, 0x92, 0x91, 0x69, 0x2E}};
const PROPERTYKEY kFriendlyName = {
    {0xA45C254E, 0xDF1C, 0x4EFD, {0x80, 0x20, 0x67, 0xD1, 0x46, 0xA8, 0x50, 0xE0}}, 14};

struct EndpointInfo {
  wchar_t id[512] = {};
  wchar_t name[256] = L"(unknown)";
  float volume = -1.0f;
  int muted = -1;
  float peak = -1.0f;  // what the device is rendering right now
  bool resolved = false;
};

// Finds the default render endpoint and reports its identity, volume and mute
// state. When fixVolume is set, a muted or zero-volume endpoint is corrected,
// because that is the cheapest possible explanation for "the device opened fine
// and consumed every sample, and nothing was audible".
//
// eConsole is requested explicitly: the logon screen runs before any user
// session exists, and a SYSTEM process asking for the default endpoint may be
// handed something different from what the console session would use. If those
// two differ, passing the console endpoint's id to XAudio2 is the fix, and the
// id logged here is what makes that visible.
EndpointInfo QueryRenderEndpoint(bool fixVolume) {
  EndpointInfo info;

  IMMDeviceEnumerator* enumerator = nullptr;
  HRESULT hr = CoCreateInstance(kMmDeviceEnumerator, nullptr, CLSCTX_ALL,
                                __uuidof(IMMDeviceEnumerator), (void**)&enumerator);
  if (FAILED(hr) || !enumerator) {
    Log(kChannel, L"audio endpoint: MMDeviceEnumerator unavailable hr=0x%08X", (unsigned)hr);
    return info;
  }

  IMMDevice* device = nullptr;
  hr = enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &device);
  if (FAILED(hr) || !device) {
    Log(kChannel, L"audio endpoint: no default render endpoint hr=0x%08X", (unsigned)hr);
    enumerator->Release();
    return info;
  }

  LPWSTR id = nullptr;
  if (SUCCEEDED(device->GetId(&id)) && id) {
    wcsncpy_s(info.id, id, _TRUNCATE);
    CoTaskMemFree(id);
  }

  IPropertyStore* props = nullptr;
  if (SUCCEEDED(device->OpenPropertyStore(STGM_READ, &props)) && props) {
    PROPVARIANT value = {};
    if (SUCCEEDED(props->GetValue(kFriendlyName, &value)) && value.vt == VT_LPWSTR &&
        value.pwszVal) {
      wcsncpy_s(info.name, value.pwszVal, _TRUNCATE);
    }
    PropVariantClear(&value);
    props->Release();
  }

  IAudioEndpointVolume* volume = nullptr;
  if (SUCCEEDED(device->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL, nullptr,
                                 (void**)&volume)) &&
      volume) {
    volume->GetMasterVolumeLevelScalar(&info.volume);
    BOOL muted = FALSE;
    volume->GetMute(&muted);
    info.muted = muted ? 1 : 0;
    if (fixVolume && (info.muted == 1 || info.volume < 0.999f)) {
      volume->SetMute(FALSE, nullptr);
      volume->SetMasterVolumeLevelScalar(1.0f, nullptr);
      Log(kChannel, L"audio endpoint: was muted=%d volume=%.2f -- corrected to unmuted, 1.00",
          info.muted, info.volume);
      volume->GetMasterVolumeLevelScalar(&info.volume);
      volume->GetMute(&muted);
      info.muted = muted ? 1 : 0;
    }
    volume->Release();
  } else {
    Log(kChannel, L"audio endpoint: IAudioEndpointVolume unavailable; cannot read or set volume");
  }

  // The device's own meter: what it is actually rendering. It is the one reading that tells
  // "the engine consumed the samples" apart from "the samples reached the device".
  IAudioMeterInformation* meter = nullptr;
  if (SUCCEEDED(device->Activate(__uuidof(IAudioMeterInformation), CLSCTX_ALL, nullptr,
                                 (void**)&meter)) &&
      meter) {
    meter->GetPeakValue(&info.peak);
    meter->Release();
  }

  device->Release();
  enumerator->Release();
  info.resolved = true;
  return info;
}

// --- which device, and whether somebody else is talking ----------------------
//
// Ideas taken from AnimeLogon's overlay audio (MPL-2.0, credited in NOTICE.txt):
//
//   * Before anybody signs in there is no console user, and SYSTEM's own idea of a default
//     device means nothing there. The device the user was last heard on is remembered, and the
//     boot screen uses that one.
//   * The video's track steps aside while another program is making sound, and comes back after
//     a quiet spell.
//
// The remembering half is what a logon-screen process cannot otherwise know; the yielding half
// is what keeps a lock screen from talking over somebody's music.

bool NobodySignedIn() {
  const DWORD session = WTSGetActiveConsoleSessionId();
  if (session == 0xFFFFFFFF) return true;
  HANDLE token = nullptr;
  if (WTSQueryUserToken(session, &token)) {
    CloseHandle(token);
    return false;
  }
  return GetLastError() == ERROR_NO_TOKEN;
}

bool RememberedPath(wchar_t* out, size_t cch) {
  wchar_t dir[MAX_PATH] = {};
  if (!GetDataDir(dir, MAX_PATH)) return false;
  return swprintf_s(out, cch, L"%s\\audio-device", dir) > 0;
}

void ReadRemembered(wchar_t* out, size_t cch) {
  out[0] = 0;
  wchar_t path[MAX_PATH] = {};
  if (!RememberedPath(path, MAX_PATH)) return;
  HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                            FILE_ATTRIBUTE_NORMAL, nullptr);
  if (file == INVALID_HANDLE_VALUE) return;
  char utf8[1024] = {};
  DWORD got = 0;
  if (ReadFile(file, utf8, sizeof(utf8) - 1, &got, nullptr) && got > 0) {
    MultiByteToWideChar(CP_UTF8, 0, utf8, (int)got, out, (int)cch - 1);
  }
  CloseHandle(file);
}

void WriteRemembered(const wchar_t* id) {
  if (!id || !*id) return;
  wchar_t path[MAX_PATH] = {};
  if (!RememberedPath(path, MAX_PATH)) return;
  char utf8[1024] = {};
  const int bytes = WideCharToMultiByte(CP_UTF8, 0, id, -1, utf8, sizeof(utf8), nullptr, nullptr);
  if (bytes <= 1) return;
  HANDLE file = CreateFileW(path, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                            FILE_ATTRIBUTE_NORMAL, nullptr);
  if (file == INVALID_HANDLE_VALUE) return;
  DWORD written = 0;
  WriteFile(file, utf8, (DWORD)(bytes - 1), &written, nullptr);
  CloseHandle(file);
}

bool DeviceActive(const wchar_t* id) {
  if (!id || !*id) return false;
  IMMDeviceEnumerator* enumerator = nullptr;
  if (FAILED(CoCreateInstance(kMmDeviceEnumerator, nullptr, CLSCTX_ALL,
                              __uuidof(IMMDeviceEnumerator), (void**)&enumerator)) ||
      !enumerator) {
    return false;
  }
  IMMDevice* device = nullptr;
  DWORD state = 0;
  const bool active = SUCCEEDED(enumerator->GetDevice(id, &device)) && device &&
                      SUCCEEDED(device->GetState(&state)) && state == DEVICE_STATE_ACTIVE;
  if (device) device->Release();
  enumerator->Release();
  return active;
}

IMMDevice* OpenRenderDevice(const wchar_t* id) {
  IMMDeviceEnumerator* enumerator = nullptr;
  if (FAILED(CoCreateInstance(kMmDeviceEnumerator, nullptr, CLSCTX_ALL,
                              __uuidof(IMMDeviceEnumerator), (void**)&enumerator)) ||
      !enumerator) {
    return nullptr;
  }
  IMMDevice* device = nullptr;
  if (id && *id) {
    enumerator->GetDevice(id, &device);
  } else {
    enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &device);
  }
  enumerator->Release();
  return device;
}

// Is a program other than this one audible on the device right now? Windows' own system sounds
// do not count, and neither does a session that is open but silent.
bool OthersAudible(IMMDevice* device, DWORD selfPid, wchar_t* who, size_t cch) {
  if (cch) who[0] = 0;
  if (!device) return false;
  IAudioSessionManager2* manager = nullptr;
  IAudioSessionEnumerator* sessions = nullptr;
  int count = 0;
  if (FAILED(device->Activate(__uuidof(IAudioSessionManager2), CLSCTX_ALL, nullptr,
                              (void**)&manager)) ||
      !manager || FAILED(manager->GetSessionEnumerator(&sessions)) || !sessions ||
      FAILED(sessions->GetCount(&count))) {
    if (sessions) sessions->Release();
    if (manager) manager->Release();
    return false;
  }
  bool audible = false;
  for (int i = 0; i < count && !audible; ++i) {
    IAudioSessionControl* control = nullptr;
    if (FAILED(sessions->GetSession(i, &control)) || !control) continue;
    IAudioSessionControl2* control2 = nullptr;
    if (SUCCEEDED(control->QueryInterface(IID_PPV_ARGS(&control2))) && control2) {
      if (control2->IsSystemSoundsSession() != S_OK) {
        DWORD pid = 0;
        if (control2->GetProcessId(&pid) != S_OK) pid = 0;
        if (pid != selfPid) {
          AudioSessionState state = AudioSessionStateInactive;
          IAudioMeterInformation* meter = nullptr;
          float peak = 0.0f;
          if (SUCCEEDED(control->GetState(&state)) && state == AudioSessionStateActive &&
              SUCCEEDED(control->QueryInterface(IID_PPV_ARGS(&meter))) && meter &&
              SUCCEEDED(meter->GetPeakValue(&peak)) && peak > 0.001f) {
            audible = true;
            if (cch) swprintf_s(who, cch, L"pid %lu peak %.3f", pid, peak);
          }
          if (meter) meter->Release();
        }
      }
      control2->Release();
    }
    control->Release();
  }
  if (sessions) sessions->Release();
  if (manager) manager->Release();
  return audible;
}

bool YieldEnabled() {
  DWORD value = 1;
  DWORD cb = sizeof(value);
  if (RegGetValueW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\LogonVideo", L"YieldAudio",
                   RRF_RT_REG_DWORD, nullptr, &value, &cb) == ERROR_SUCCESS) {
    return value != 0;
  }
  return true;
}

}  // namespace

// Declared directly in lv, not in an anonymous namespace: the header forward
// declares lv::VoiceCallback as a friend, and a second class of the same name
// inside an anonymous namespace would be a different entity, making every use
// of the name ambiguous.
class VoiceCallback final : public IXAudio2VoiceCallback {
 public:
  explicit VoiceCallback(AudioPlayer* owner) : m_owner(owner) {}

  void STDMETHODCALLTYPE OnVoiceProcessingPassStart(UINT32) override {}
  void STDMETHODCALLTYPE OnVoiceProcessingPassEnd() override {}
  void STDMETHODCALLTYPE OnStreamEnd() override {}
  void STDMETHODCALLTYPE OnBufferStart(void*) override {}
  void STDMETHODCALLTYPE OnLoopEnd(void*) override {}
  void STDMETHODCALLTYPE OnVoiceError(void*, HRESULT) override {}

  void STDMETHODCALLTYPE OnBufferEnd(void* context) override {
    if (m_owner) m_owner->OnBufferDone(context);
  }

 private:
  AudioPlayer* m_owner;
};

void AudioPlayer::Stop() {
  if (m_voice) {
    static_cast<IXAudio2SourceVoice*>(m_voice)->DestroyVoice();
    m_voice = nullptr;
  }
  if (m_master) {
    static_cast<IXAudio2MasteringVoice*>(m_master)->DestroyVoice();
    m_master = nullptr;
  }
  if (m_engine) {
    static_cast<IXAudio2*>(m_engine)->Release();
    m_engine = nullptr;
  }
  delete static_cast<VoiceCallback*>(m_callback);
  m_callback = nullptr;

  // Buffers removed together with the voice are never reported through
  // OnBufferEnd, so this is what actually frees them.
  ReleaseAll();

  m_active = false;
  m_reader = nullptr;
  m_muted = false;
  m_queuedMs = 0;
  m_submitted = 0;
  m_headPositionMs = 0;
  m_lastEndpointCheck = 0;
  wcscpy_s(m_status, L"not started");
}

AudioPlayer::~AudioPlayer() {
  Stop();
  delete[] m_outstanding;
  if (m_lockReady) DeleteCriticalSection(&m_lock);
}

bool AudioPlayer::Start(IMFSourceReader* reader, bool muted) {
  m_reader = reader;
  m_muted = muted;

  // Is there an audio stream at all? A file without one is normal, not an error.
  IMFMediaType* native = nullptr;
  HRESULT hr = reader->GetNativeMediaType((DWORD)MF_SOURCE_READER_FIRST_AUDIO_STREAM, 0, &native);
  if (FAILED(hr)) {
    swprintf_s(m_status, L"no audio stream (hr=0x%08X)", (unsigned)hr);
    Log(kChannel, L"audio: %s", m_status);
    return false;
  }
  native->Release();

  reader->SetStreamSelection((DWORD)MF_SOURCE_READER_FIRST_AUDIO_STREAM, TRUE);
  m_streamIndex = (DWORD)MF_SOURCE_READER_FIRST_AUDIO_STREAM;

  // Ask for plain 16-bit PCM. Whatever the decoder natively produces, the
  // reader inserts the conversion, so the voice format is known up front.
  IMFMediaType* want = nullptr;
  if (SUCCEEDED(MFCreateMediaType(&want))) {
    want->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
    want->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_PCM);
    want->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
    hr = reader->SetCurrentMediaType(m_streamIndex, nullptr, want);
    want->Release();
    if (FAILED(hr)) {
      swprintf_s(m_status, L"cannot negotiate PCM output (hr=0x%08X)", (unsigned)hr);
      Log(kChannel, L"audio: %s", m_status);
      return false;
    }
  }

  IMFMediaType* actual = nullptr;
  if (FAILED(reader->GetCurrentMediaType(m_streamIndex, &actual))) {
    wcscpy_s(m_status, L"no current audio type");
    Log(kChannel, L"audio: %s", m_status);
    return false;
  }

  UINT32 channels = 0, rate = 0, bits = 0;
  actual->GetUINT32(MF_MT_AUDIO_NUM_CHANNELS, &channels);
  actual->GetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, &rate);
  actual->GetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, &bits);
  actual->Release();

  if (channels == 0 || rate == 0 || bits == 0) {
    wcscpy_s(m_status, L"audio format incomplete");
    Log(kChannel, L"audio: %s", m_status);
    return false;
  }

  WAVEFORMATEX wfx = {};
  wfx.wFormatTag = WAVE_FORMAT_PCM;
  wfx.nChannels = (WORD)channels;
  wfx.nSamplesPerSec = rate;
  wfx.wBitsPerSample = (WORD)bits;
  wfx.nBlockAlign = (WORD)(channels * bits / 8);
  wfx.nAvgBytesPerSec = rate * wfx.nBlockAlign;
  m_avgBytesPerSec = wfx.nAvgBytesPerSec;
  m_wfx = wfx;
  m_haveStream = true;
  m_deviceGone = false;
  m_aligning = false;

  // First Start() only: a playlist calls this once per file, and a second
  // InitializeCriticalSection on the same object is undefined.
  if (!m_lockReady) {
    InitializeCriticalSection(&m_lock);
    m_lockReady = true;
  }

  IXAudio2* engine = nullptr;
  hr = XAudio2Create(&engine, 0, XAUDIO2_DEFAULT_PROCESSOR);
  if (FAILED(hr)) {
    swprintf_s(m_status, L"XAudio2Create failed hr=0x%08X", (unsigned)hr);
    Log(kChannel, L"audio: %s", m_status);
    return false;
  }
  m_engine = engine;

  EndpointInfo endpoint = QueryRenderEndpoint(/*fixVolume=*/true);

  // Whose default device is the meaningful one depends on whether anybody is signed in.
  // Before sign-in there is no console user, so the device last heard from is used; once
  // somebody is signed in (the lock screen), theirs is also remembered for the next boot.
  if (NobodySignedIn()) {
    wchar_t remembered[512] = {};
    ReadRemembered(remembered, ARRAYSIZE(remembered));
    if (remembered[0] && DeviceActive(remembered)) {
      wcsncpy_s(endpoint.id, remembered, _TRUNCATE);
      Log(kChannel,
          L"audio: nobody is signed in; using the device remembered from the last sign-in");
    }
  } else if (endpoint.id[0]) {
    WriteRemembered(endpoint.id);
  }

  Log(kChannel, L"audio endpoint in use: '%s' id=%s volume=%.2f muted=%d peak=%.4f",
      endpoint.name, endpoint.id[0] ? endpoint.id : L"(none)", endpoint.volume, endpoint.muted,
      endpoint.peak);
  wcsncpy_s(m_endpointId, endpoint.id, _TRUNCATE);
  m_endpointVolume = endpoint.volume;
  m_endpointMuted = endpoint.muted;

  IXAudio2MasteringVoice* master = nullptr;
  // The endpoint id is passed explicitly rather than left to XAudio2's default.
  // At the logon screen the process default and the console session's endpoint
  // are not necessarily the same device, and only one of them reaches speakers
  // -- which is the shape of the "consumed every sample, nothing audible"
  // symptom. If the explicit id is refused, fall back rather than fail.
  // AudioCategory_SoundEffects, not the default (GameEffects): before anybody signs in,
  // Windows lets only the SoundEffects category through to the speakers. AnimeLogon's audio.h
  // states the same fact, and it is what makes a the logon screen audible at all -- with the
  // default category the samples are consumed by the engine and never reach the speakers.
  const wchar_t* deviceId = endpoint.id[0] ? endpoint.id : nullptr;
  hr = engine->CreateMasteringVoice(&master, 0, 0, 0, deviceId, nullptr,
                                    AudioCategory_SoundEffects);
  if (FAILED(hr)) {
    Log(kChannel, L"audio: CreateMasteringVoice(explicit id) failed hr=0x%08X; using process default",
        (unsigned)hr);
    m_endpointId[0] = 0;
    hr = engine->CreateMasteringVoice(&master, 0, 0, 0, nullptr, nullptr,
                                      AudioCategory_SoundEffects);
  }
  if (FAILED(hr)) {
    swprintf_s(m_status, L"CreateMasteringVoice failed hr=0x%08X (no output device?)",
               (unsigned)hr);
    Log(kChannel, L"audio: %s", m_status);
    return false;
  }
  m_master = master;

  VoiceCallback* cb = new (std::nothrow) VoiceCallback(this);
  if (!cb) {
    wcscpy_s(m_status, L"callback allocation failed");
    return false;
  }
  m_callback = cb;

  IXAudio2SourceVoice* voice = nullptr;
  hr = engine->CreateSourceVoice(&voice, &wfx, 0, XAUDIO2_DEFAULT_FREQ_RATIO, cb);
  if (FAILED(hr)) {
    swprintf_s(m_status, L"CreateSourceVoice failed hr=0x%08X", (unsigned)hr);
    Log(kChannel, L"audio: %s", m_status);
    return false;
  }
  m_voice = voice;
  voice->Start(0);

  // Start silent and let Pump's ramp bring the track up. A track that begins at full volume
  // clicks, and the same ramp is what honours --mute and the yielding below.
  m_volume = 0.0f;
  voice->SetVolume(0.0f);

  // The device again, this time for looking at its sessions (who else is audible).
  m_device = OpenRenderDevice(m_endpointId[0] ? m_endpointId : nullptr);
  m_yieldEnabled = YieldEnabled();
  m_ducked = false;
  m_quietSince = 0;
  m_lastOthersPoll = 0;
  m_lastSamplesPlayed = 0;
  m_lastSamplesTick = GetTickCount64();
  Log(kChannel, L"audio: category SoundEffects; yielding to other programs %s",
      m_yieldEnabled ? L"on" : L"off");

  m_active = true;
  swprintf_s(m_status, L"playing %uch %uHz %ubit%s", channels, rate, bits,
             muted ? L" (muted)" : L"");
  Log(kChannel, L"audio: %s", m_status);
  return true;
}

// Destroys everything that belongs to an output device, keeping what is needed to play the
// stream again: the reader, the stream index and the format.
void AudioPlayer::DropOutput() {
  if (m_voice) {
    static_cast<IXAudio2SourceVoice*>(m_voice)->DestroyVoice();
    m_voice = nullptr;
  }
  if (m_master) {
    static_cast<IXAudio2MasteringVoice*>(m_master)->DestroyVoice();
    m_master = nullptr;
  }
  if (m_engine) {
    static_cast<IXAudio2*>(m_engine)->Release();
    m_engine = nullptr;
  }
  delete static_cast<VoiceCallback*>(m_callback);
  m_callback = nullptr;
  if (m_device) {
    m_device->Release();
    m_device = nullptr;
  }
  ReleaseAll();
  m_active = false;
  m_queuedMs = 0;
  m_volume = 0.0f;
  wcscpy_s(m_status, L"output lost; reopening");
}

// Opens whatever the output is now and starts the same stream on it, from where the picture is.
// Called from Pump every couple of seconds while the output is gone.
bool AudioPlayer::ReopenOutput(LONGLONG pictureMs) {
  EndpointInfo endpoint = QueryRenderEndpoint(/*fixVolume=*/true);
  if (!endpoint.resolved) return false;
  if (NobodySignedIn()) {
    wchar_t remembered[512] = {};
    ReadRemembered(remembered, ARRAYSIZE(remembered));
    if (remembered[0] && DeviceActive(remembered)) wcsncpy_s(endpoint.id, remembered, _TRUNCATE);
  } else if (endpoint.id[0]) {
    WriteRemembered(endpoint.id);
  }
  wcsncpy_s(m_endpointId, endpoint.id, _TRUNCATE);
  m_endpointVolume = endpoint.volume;
  m_endpointMuted = endpoint.muted;

  IXAudio2* engine = nullptr;
  if (FAILED(XAudio2Create(&engine, 0, XAUDIO2_DEFAULT_PROCESSOR)) || !engine) return false;
  const wchar_t* deviceId = endpoint.id[0] ? endpoint.id : nullptr;
  IXAudio2MasteringVoice* master = nullptr;
  HRESULT hr = engine->CreateMasteringVoice(&master, 0, 0, 0, deviceId, nullptr,
                                            AudioCategory_SoundEffects);
  if (FAILED(hr)) {
    hr = engine->CreateMasteringVoice(&master, 0, 0, 0, nullptr, nullptr,
                                      AudioCategory_SoundEffects);
  }
  if (FAILED(hr) || !master) {
    engine->Release();
    return false;
  }
  VoiceCallback* cb = new (std::nothrow) VoiceCallback(this);
  IXAudio2SourceVoice* voice = nullptr;
  if (!cb || FAILED(engine->CreateSourceVoice(&voice, &m_wfx, 0, XAUDIO2_DEFAULT_FREQ_RATIO, cb))) {
    if (voice) voice->DestroyVoice();
    delete cb;
    master->DestroyVoice();
    engine->Release();
    return false;
  }
  voice->Start(0);
  voice->SetVolume(0.0f);
  m_engine = engine;
  m_master = master;
  m_callback = cb;
  m_voice = voice;
  m_device = OpenRenderDevice(m_endpointId[0] ? m_endpointId : nullptr);
  m_active = true;
  m_deviceGone = false;
  m_volume = 0.0f;
  m_queuedMs = 0;
  m_lastSamplesPlayed = 0;
  m_lastSamplesTick = GetTickCount64();
  m_aligning = true;
  m_alignTargetMs = pictureMs;
  swprintf_s(m_status, L"reopened on '%s'", endpoint.name);
  Log(kChannel, L"audio: output reopened on '%s' (id=%s); the track resumes at the picture",
      endpoint.name, endpoint.id[0] ? endpoint.id : L"(none)");
  return true;
}
void AudioPlayer::Pump(LONGLONG videoTimestampMs) {
  if (!m_reader) return;

  // The output went away: try again every couple of seconds, and when it comes back the track
  // picks up from where the picture is then (the alignment below). A headset that drops, a
  // display's speakers falling asleep and a device pulled out all look like this, and without
  // the retry the scene would stay silent for the rest of the run -- which is exactly what
  // happened here when a Bluetooth headset went away.
  if (!m_active) {
    if (m_deviceGone && m_haveStream) {
      const ULONGLONG nowTick = GetTickCount64();
      if (nowTick >= m_nextReopen) {
        m_nextReopen = nowTick + 2000;
        ReopenOutput(videoTimestampMs);
      }
    }
    return;
  }

  IXAudio2SourceVoice* voice = static_cast<IXAudio2SourceVoice*>(m_voice);
  if (!voice) return;

  // Re-examine the endpoint periodically. Signing in can change the volume or
  // mute state out from under an already-running stream, and logging that as a
  // transition is what turns "silent at the logon screen, audible after" from a
  // mystery into a reading. Five seconds because this walks the MMDevice API on
  // the same thread that presents frames.
  const ULONGLONG now = GetTickCount64();
  if (now - m_lastEndpointCheck >= 5000) {
    m_lastEndpointCheck = now;
    const EndpointInfo again = QueryRenderEndpoint(/*fixVolume=*/true);
    if (again.resolved) {
      const bool volumeMoved = again.volume > m_endpointVolume + 0.01f ||
                               again.volume < m_endpointVolume - 0.01f;
      if (again.muted != m_endpointMuted || volumeMoved) {
        Log(kChannel, L"audio endpoint changed: muted %d -> %d, volume %.2f -> %.2f ('%s')",
            m_endpointMuted, again.muted, m_endpointVolume, again.volume, again.name);
        m_endpointMuted = again.muted;
        m_endpointVolume = again.volume;
      }
    }
  }

  // A device that has stopped consuming samples is gone even when XAudio2 reported no
  // error: the queue fills, SamplesPlayed stops moving, and the picture carries on alone.
  const unsigned long long played = samplesPlayed();
  if (m_queuedMs > 0 && played == m_lastSamplesPlayed && now - m_lastSamplesTick > 3000) {
    Log(kChannel, L"audio: the output stopped consuming samples (played=%llu); reopening it",
        played);
    DropOutput();
    m_deviceGone = true;
    m_nextReopen = now + 2000;
    return;
  }
  if (played != m_lastSamplesPlayed) {
    m_lastSamplesPlayed = played;
    m_lastSamplesTick = now;
  }

  // Read only as far as the video's clock justifies. Audio packets are shorter
  // than video frames, so in the steady state this reads a couple of packets
  // per frame; it is the video that sets the pace.
  int guard = 0;
  while (m_queuedMs < kAheadMs && guard++ < 64) {
    DWORD flags = 0;
    LONGLONG timestamp = 0;
    IMFSample* sample = nullptr;
    HRESULT hr = m_reader->ReadSample(m_streamIndex, 0, nullptr, &flags, &timestamp, &sample);
    if (FAILED(hr)) {
      Log(kChannel, L"audio: ReadSample failed hr=0x%08X; disabling audio", (unsigned)hr);
      m_active = false;
      if (sample) sample->Release();
      return;
    }
    if (flags & MF_SOURCE_READERF_ENDOFSTREAM) {
      if (sample) sample->Release();
      break;  // wait for Flush() at the loop point
    }
    if (!sample) break;

    // After a reopen the stream is wherever it left off while the picture kept going.
    // Discard what would play behind the picture until the two line up again.
    if (m_aligning) {
      const long long sampleMs = timestamp / 10000;
      if (sampleMs + kAheadMs < m_alignTargetMs) {
        sample->Release();
        continue;
      }
      m_aligning = false;
      Log(kChannel, L"audio: caught up with the picture at %lld ms", sampleMs);
    }

    IMFMediaBuffer* buffer = nullptr;
    if (SUCCEEDED(sample->GetBufferByIndex(0, &buffer))) {
      BYTE* src = nullptr;
      DWORD cb = 0;
      if (SUCCEEDED(buffer->Lock(&src, nullptr, &cb)) && cb > 0) {
        // The buffer must outlive this call: XAudio2 reads from the memory
        // until it has played it, so it is copied and handed over together
        // with its duration.
        AudioChunk* chunk = new (std::nothrow) AudioChunk{nullptr, 0};
        if (chunk) {
          chunk->data = new (std::nothrow) BYTE[cb];
        }
        if (chunk && chunk->data) {
          memcpy(chunk->data, src, cb);

          LONGLONG duration = 0;
          if (FAILED(sample->GetSampleDuration(&duration)) || duration <= 0) {
            // Samples normally carry a duration; this is only a fallback so a
            // missing one cannot make the queue-depth accounting meaningless.
            const long long bps = m_avgBytesPerSec > 0 ? m_avgBytesPerSec : 1;
            duration = (LONGLONG)cb * 10000 / bps;
          }
          chunk->ms = (long long)(duration / 10000);  // 100ns -> ms
          if (chunk->ms <= 0) chunk->ms = 1;

          XAUDIO2_BUFFER xb = {};
          xb.AudioBytes = cb;
          xb.pAudioData = chunk->data;
          xb.pContext = chunk;
          const HRESULT submit = voice->SubmitSourceBuffer(&xb);
          if (SUCCEEDED(submit)) {
            m_queuedMs += chunk->ms;
            m_submitted++;
            m_headPositionMs = timestamp / 10000;
            if (m_lockReady) {
              EnterCriticalSection(&m_lock);
              if (m_outstandingCount == m_outstandingCap) {
                size_t cap = m_outstandingCap ? m_outstandingCap * 2 : 32;
                void** grown = new (std::nothrow) void*[cap];
                if (grown) {
                  for (size_t i = 0; i < m_outstandingCount; ++i) grown[i] = m_outstanding[i];
                  delete[] m_outstanding;
                  m_outstanding = grown;
                  m_outstandingCap = cap;
                }
              }
              if (m_outstandingCount < m_outstandingCap) m_outstanding[m_outstandingCount++] = chunk;
              LeaveCriticalSection(&m_lock);
            }
          } else {
            delete[] chunk->data;
            delete chunk;
            // Any submit failure means this voice no longer reaches an output; reopen
            // rather than keep feeding a dead voice.
            Log(kChannel, L"audio: SubmitSourceBuffer failed hr=0x%08X; reopening the output",
                (unsigned)submit);
            buffer->Unlock();
            buffer->Release();
            sample->Release();
            DropOutput();
            m_deviceGone = true;
            m_nextReopen = GetTickCount64() + 2000;
            return;
          }
        } else {
          if (chunk) delete chunk;
        }
      }
      buffer->Unlock();
      buffer->Release();
    }
    sample->Release();
  }

  // The output's own level: the fade-in at the start of a track, the fade-out at the loop point,
  // and the yield to another program's sound. Ramped rather than stepped so it does not click.
  // Without this block the voice stays at the zero it was created with and the scene plays in
  // silence -- which is what every version since 1.2 did until the host's loopback was measured
  // against a probe that plays at full volume.
  if (m_yieldEnabled && now - m_lastOthersPoll >= 200) {
    m_lastOthersPoll = now;
    wchar_t who[128] = {};
    const bool others = OthersAudible(static_cast<IMMDevice*>(m_device), GetCurrentProcessId(),
                                      who, ARRAYSIZE(who));
    if (others && !m_ducked) {
      m_ducked = true;
      m_quietSince = 0;
      Log(kChannel, L"audio: steps aside while %s is playing",
          who[0] ? who : L"another program");
    } else if (!others && m_ducked) {
      if (!m_quietSince) m_quietSince = now;
      if (now - m_quietSince >= 3000) {
        m_ducked = false;
        m_quietSince = 0;
        Log(kChannel, L"audio: comes back after three quiet seconds");
      }
    }
  }

  const float target = (m_muted || m_ducked) ? 0.0f : 1.0f;
  if (m_volume < target) {
    m_volume = (target - m_volume <= 0.05f) ? target : m_volume + 0.05f;
    voice->SetVolume(m_volume);
  } else if (m_volume > target) {
    m_volume = (m_volume - target <= 0.05f) ? target : m_volume - 0.05f;
    voice->SetVolume(m_volume);
  }
}

void AudioPlayer::Flush() {
  if (!m_active || !m_voice) return;
  IXAudio2SourceVoice* voice = static_cast<IXAudio2SourceVoice*>(m_voice);
  voice->Stop(0);
  voice->FlushSourceBuffers();

  // Buffers removed by a flush are not reported through OnBufferEnd, so the
  // bookkeeping here is what actually frees them.
  ReleaseAll();

  m_queuedMs = 0;
  voice->Start(0);
}

unsigned long long AudioPlayer::samplesPlayed() {
  if (!m_voice) return 0;
  IXAudio2SourceVoice* voice = static_cast<IXAudio2SourceVoice*>(m_voice);
  XAUDIO2_VOICE_STATE state = {};
  // Flags = 0, i.e. do compute SamplesPlayed: that value is the whole point of
  // this call.
  voice->GetState(&state, 0);
  return state.SamplesPlayed;
}

void AudioPlayer::OnBufferDone(void* context) {
  if (!context) return;
  AudioChunk* chunk = static_cast<AudioChunk*>(context);

  if (m_lockReady) EnterCriticalSection(&m_lock);
  bool found = false;
  for (size_t i = 0; i < m_outstandingCount; ++i) {
    if (m_outstanding[i] == context) {
      m_outstanding[i] = m_outstanding[--m_outstandingCount];
      found = true;
      break;
    }
  }
  // The window only opens again when the device has actually consumed audio.
  // Without this the queue depth only ever grows, reaches the lookahead limit
  // once, and no further packets are ever read.
  if (found) m_queuedMs -= chunk->ms;
  if (m_queuedMs < 0) m_queuedMs = 0;
  if (m_lockReady) LeaveCriticalSection(&m_lock);

  if (found) {
    delete[] chunk->data;
    delete chunk;
  }
}

void AudioPlayer::ReleaseAll() {
  if (m_lockReady) EnterCriticalSection(&m_lock);
  for (size_t i = 0; i < m_outstandingCount; ++i) {
    AudioChunk* chunk = static_cast<AudioChunk*>(m_outstanding[i]);
    if (chunk) {
      delete[] chunk->data;
      delete chunk;
    }
  }
  m_outstandingCount = 0;
  if (m_lockReady) LeaveCriticalSection(&m_lock);
}

}  // namespace lv
