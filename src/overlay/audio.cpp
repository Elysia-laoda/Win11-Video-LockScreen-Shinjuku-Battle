#include "audio.h"

#include "../common/log.h"

#include <xaudio2.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mferror.h>
#include <mmdeviceapi.h>
#include <endpointvolume.h>

#include <new>
#include <stdio.h>

#pragma comment(lib, "xaudio2_8.lib")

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

  device->Release();
  enumerator->Release();
  info.resolved = true;
  return info;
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

  const EndpointInfo endpoint = QueryRenderEndpoint(/*fixVolume=*/true);
  Log(kChannel, L"audio endpoint in use: '%s' id=%s volume=%.2f muted=%d", endpoint.name,
      endpoint.id[0] ? endpoint.id : L"(none)", endpoint.volume, endpoint.muted);
  wcsncpy_s(m_endpointId, endpoint.id, _TRUNCATE);
  m_endpointVolume = endpoint.volume;
  m_endpointMuted = endpoint.muted;

  IXAudio2MasteringVoice* master = nullptr;
  // The endpoint id is passed explicitly rather than left to XAudio2's default.
  // At the logon screen the process default and the console session's endpoint
  // are not necessarily the same device, and only one of them reaches speakers
  // -- which is the shape of the "consumed every sample, nothing audible"
  // symptom. If the explicit id is refused, fall back rather than fail.
  const wchar_t* deviceId = endpoint.id[0] ? endpoint.id : nullptr;
  hr = engine->CreateMasteringVoice(&master, 0, 0, 0, deviceId);
  if (FAILED(hr)) {
    Log(kChannel, L"audio: CreateMasteringVoice(explicit id) failed hr=0x%08X; using process default",
        (unsigned)hr);
    m_endpointId[0] = 0;
    hr = engine->CreateMasteringVoice(&master);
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

  if (muted) {
    // Volume zero rather than a skipped pipeline: the decode path stays under
    // test, so "muted" and "broken" cannot be confused in the log.
    voice->SetVolume(0.0f);
  }

  m_active = true;
  swprintf_s(m_status, L"playing %uch %uHz %ubit%s", channels, rate, bits,
             muted ? L" (muted)" : L"");
  Log(kChannel, L"audio: %s", m_status);
  return true;
}

void AudioPlayer::Pump(LONGLONG videoTimestampMs) {
  // The video's presentation time is not what bounds the queue: the queue's own
  // depth does, and it is measured in milliseconds of submitted audio, which is
  // the same unit. The parameter is kept because the caller is the frame loop
  // and a future drift correction will need it -- see the sync line in the log.
  (void)videoTimestampMs;
  if (!m_active || !m_reader) return;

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
          if (SUCCEEDED(voice->SubmitSourceBuffer(&xb))) {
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
