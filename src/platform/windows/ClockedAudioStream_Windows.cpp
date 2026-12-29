#include "platform/ClockedAudioStream.h"

#include <QIODevice>
#include <QString>
#include <qt_windows.h>
#include <audioclient.h>
#include <mmdeviceapi.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <vector>

namespace atk::platform {
namespace {

using Microsoft::WRL::ComPtr;

// One owner (the audio output's thread) for the COM objects, PCM device and
// clock. No loopback, session volume changes, or secondary playback stream.
class RenderStream final : public ClockedAudioStream {
public:
    explicit RenderStream(QIODevice& pcm) : m_pcm(pcm) {}
    ~RenderStream() override
    {
        if (m_started) m_client->Stop();
    }

    bool open(const QByteArray& deviceId, media::AudioFormat format, float gain)
    {
        // Keep the endpoint chosen by Qt. Let Qt handle channel mapping,
        // resampling, non-float devices and older backends with different IDs.
        if (deviceId.isEmpty() || !format.isValid() || format.bytesPerSample != 2
            || format.channelCount > 2) return false;
        const auto id = QString::fromUtf8(deviceId).toStdWString();
        ComPtr<IMMDeviceEnumerator> enumerator;
        ComPtr<IMMDevice> endpoint;
        if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_INPROC_SERVER,
                                    IID_PPV_ARGS(&enumerator)))
            || FAILED(enumerator->GetDevice(id.c_str(), &endpoint))
            || FAILED(endpoint->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, &m_client)))
            return false;

        WAVEFORMATEX* mix = nullptr;
        if (FAILED(m_client->GetMixFormat(&mix))) return false;
        const std::unique_ptr<WAVEFORMATEX, decltype(&CoTaskMemFree)> owned(mix, CoTaskMemFree);
        const auto floatingPoint = mix->wFormatTag == WAVE_FORMAT_IEEE_FLOAT
            || (mix->wFormatTag == WAVE_FORMAT_EXTENSIBLE
                && mix->cbSize >= sizeof(WAVEFORMATEXTENSIBLE) - sizeof(WAVEFORMATEX)
                && reinterpret_cast<WAVEFORMATEXTENSIBLE*>(mix)->SubFormat == KSDATAFORMAT_SUBTYPE_IEEE_FLOAT);
        if (!floatingPoint || mix->wBitsPerSample != 32 || mix->nChannels != format.channelCount
            || mix->nBlockAlign != format.channelCount * sizeof(float)
            || mix->nSamplesPerSec != DWORD(format.sampleRate)) return false;

        // Use a shared buffer with headroom for expensive paints. Its size
        // never enters the A/V offset: the render clock excludes queued PCM.
        // Smaller than both the decoder and edit-guide prerolls. A long
        // paint or a brief window drag must not starve the endpoint.
        constexpr REFERENCE_TIME duration = 2'400'000; // 240 ms in 100 ns units
        if (FAILED(m_client->Initialize(AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_NOPERSIST,
                                        duration, 0, mix, nullptr))
            || FAILED(m_client->GetBufferSize(&m_frames)) || !m_frames
            || FAILED(m_client->GetService(IID_PPV_ARGS(&m_render)))
            || FAILED(m_client->GetService(IID_PPV_ARGS(&m_volume)))
            || FAILED(m_client->GetService(IID_PPV_ARGS(&m_clock)))
            || FAILED(m_clock->GetFrequency(&m_frequency)) || !m_frequency
            || !QueryPerformanceFrequency(&m_counterFrequency)) return false;
        m_channels = format.channelCount;
        if (!applyGain(gain)) return false;
        m_samples.resize(size_t(m_frames) * m_channels);
        m_pcm.startTransaction();
        if (!refill() || FAILED(m_client->Start())) {
            m_pcm.rollbackTransaction();
            return false;
        }
        m_pcm.commitTransaction();
        m_started = true;
        return true;
    }

    void setGain(float gain) override
    {
        if (!applyGain(gain)) {
            // Never keep sending audible PCM after a failed mute request.
            m_client->Stop();
            m_failed = true;
        }
    }
    void suspend(bool paused) override
    {
        if (m_failed) return;
        m_failed = FAILED(paused ? m_client->Stop() : m_client->Start());
        m_paused = paused;
    }

    int64_t elapsedUs() const override
    {
        UINT64 position = 0, readAt = 0;
        if (m_failed || FAILED(m_clock->GetPosition(&position, &readAt))) return -1;
        // Before the first sample actually plays, GetPosition can stay at
        // zero for several milliseconds. Do not count this startup delay.
        if (!position) return 0;
        const auto us = std::llround(double(position) * 1.e6 / double(m_frequency));
        if (m_paused || !readAt) return us;
        LARGE_INTEGER now;
        QueryPerformanceCounter(&now);
        const auto age = std::llround(double(now.QuadPart) * 1.e6 / double(m_counterFrequency.QuadPart)
                                      - double(readAt) / 10.);
        return us + std::clamp<int64_t>(age, 0, 20'000);
    }

    bool refill() override
    {
        UINT32 padding = 0;
        if (m_failed || FAILED(m_client->GetCurrentPadding(&padding)) || padding > m_frames) return false;
        const auto frames = m_frames - padding;
        if (!frames) return true;
        BYTE* output = nullptr;
        if (FAILED(m_render->GetBuffer(frames, &output))) return false;
        const auto count = size_t(frames) * m_channels;
        const auto bytes = qint64(count * sizeof(int16_t));
        const auto read = m_pcm.read(reinterpret_cast<char*>(m_samples.data()), bytes);
        if (read != bytes) {
            m_render->ReleaseBuffer(0, 0);
            return false;
        }
        // The engine mixes float32. At unity every signed 16-bit input
        // sample is exactly representable, including the negative rail.
        auto* samples = reinterpret_cast<float*>(output);
        for (size_t i = 0; i < count; ++i) samples[i] = m_samples[i] / 32768.f;
        return SUCCEEDED(m_render->ReleaseBuffer(frames, 0));
    }

private:
    // A change to the gain of this stream reaches already queued samples,
    // including mute. Never touch the session or endpoint volume.
    bool applyGain(float gain)
    {
        const float levels[]{gain, gain};
        return SUCCEEDED(m_volume->SetAllVolumes(UINT32(m_channels), levels));
    }

    QIODevice& m_pcm;
    ComPtr<IAudioClient> m_client;
    ComPtr<IAudioRenderClient> m_render;
    ComPtr<IAudioStreamVolume> m_volume;
    ComPtr<IAudioClock> m_clock;
    LARGE_INTEGER m_counterFrequency{};
    UINT64 m_frequency = 0;
    UINT32 m_frames = 0;
    int m_channels = 0;
    bool m_started = false;
    bool m_paused = false;
    bool m_failed = false;
    std::vector<int16_t> m_samples;
};

} // namespace

std::unique_ptr<ClockedAudioStream> ClockedAudioStream::start(
    const QByteArray& deviceId, media::AudioFormat format, QIODevice& pcm, float gain)
{
    auto stream = std::make_unique<RenderStream>(pcm);
    if (!stream->open(deviceId, format, gain)) return {};
    return stream;
}

} // namespace atk::platform
