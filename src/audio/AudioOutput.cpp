#include "audio/AudioOutput.h"

#include <QCoreApplication>

#include "audio/AudioRingBuffer.h"
#include "core/Logging.h"
#include "platform/ClockedAudioStream.h"

#include <QAudioDevice>
#include <QAudioFormat>
#include <QAudioSink>
#include <QIODevice>
#include <QMediaDevices>
#include <QTimer>

#include <algorithm>
#include <cstring>
#include <utility>

namespace atk::audio {
namespace {

/// Bridges the ring buffer to QAudioSink's pull model.
///
/// On underrun it emits silence and returns a full read rather than zero. A
/// zero-length read puts QAudioSink into IdleState and it stops pulling, which
/// would stall playback permanently the first time decoding fell behind.
/// Silence keeps the device running until real data arrives again.
///
/// Only real bytes are counted towards the media clock, so inserted silence
/// cannot make the clock run ahead of the audio actually heard.
class RingBufferDevice : public QIODevice {
public:
    explicit RingBufferDevice(std::shared_ptr<AudioRingBuffer> buffer, QObject* parent = nullptr)
        : QIODevice(parent)
        , m_buffer(std::move(buffer))
    {
    }

    void resetCounters() { m_consumedBytes = 0; m_silenceBytes = 0; m_underruns = 0; }
    int64_t consumedBytes() const { return m_consumedBytes; }
    int64_t silenceBytes() const { return m_silenceBytes; }
    int64_t underruns() const { return m_underruns; }

    bool isSequential() const override { return true; }

    /// How much audio is ready to be read.
    ///
    /// This override is what makes sound come out at all. QAudioSink's pull
    /// loop asks the device how much it has before reading, and QIODevice's
    /// default answer for a sequential device is zero -- it only knows about its
    /// own internal buffer, not about the ring buffer behind readData(). With a
    /// permanent answer of zero the sink concludes there is nothing to play and
    /// never calls readData(), so the queue fills, drains nowhere, and playback
    /// is silent while every counter looks healthy.
    qint64 bytesAvailable() const override
    {
        const qint64 queued = m_buffer ? m_buffer->bytesAvailable() : 0;
        return queued + QIODevice::bytesAvailable();
    }

protected:
    qint64 readData(char* data, qint64 maxSize) override
    {
        if (data == nullptr || maxSize <= 0) {
            return 0;
        }

        const int64_t got = m_buffer ? m_buffer->read(data, maxSize) : 0;
        m_consumedBytes += got;

        if (got < maxSize) {
            std::memset(data + got, 0, static_cast<std::size_t>(maxSize - got));
            m_silenceBytes += (maxSize - got);
            ++m_underruns;
            return maxSize;
        }
        return got;
    }

    qint64 writeData(const char*, qint64) override { return 0; }

private:
    std::shared_ptr<AudioRingBuffer> m_buffer;
    int64_t m_consumedBytes = 0;
    int64_t m_silenceBytes = 0;
    int64_t m_underruns = 0;
};

} // namespace

AudioOutput::AudioOutput(std::shared_ptr<AudioRingBuffer> buffer, QObject* parent)
    : QObject(parent)
    , m_buffer(std::move(buffer))
    , m_refill(new QTimer(this))
{
    m_refill->setInterval(20);
    m_refill->setTimerType(Qt::PreciseTimer);
    connect(m_refill, &QTimer::timeout, this, [this] {
        if (!m_stream || m_stream->refill()) return;
        m_refill->stop();
        m_stream.reset();
        m_running = false;
        m_startPtsUs = -1;
        emit deviceError(QCoreApplication::translate("AudioOutput", "Audio device error (%1)")
                             .arg(static_cast<int>(QAudio::IOError)));
    });
}

AudioOutput::~AudioOutput()
{
    stop();
}

bool AudioOutput::open(int preferredSampleRate, int preferredChannelCount)
{
    stop();
    m_sink.reset();

    const QAudioDevice device = QMediaDevices::defaultAudioOutput();
    if (device.isNull()) {
        // Headless CI and machines with no sound card land here. Video-only
        // playback still has to work, so this is a normal outcome.
        qCInfo(log::playback) << "No audio output device available; continuing without audio";
        return false;
    }

    QAudioFormat format;
    format.setSampleRate(preferredSampleRate > 0 ? preferredSampleRate : 48000);
    format.setChannelCount(preferredChannelCount > 0 ? preferredChannelCount : 2);
    format.setSampleFormat(QAudioFormat::Int16);

    if (!device.isFormatSupported(format)) {
        // Fall back to whatever the device prefers rather than refusing to play.
        const QAudioFormat preferred = device.preferredFormat();
        qCInfo(log::playback).noquote()
            << "Requested audio format unsupported; using device preferred"
            << preferred.sampleRate() << "Hz" << preferred.channelCount() << "ch";

        format.setSampleRate(preferred.sampleRate());
        format.setChannelCount(preferred.channelCount());
        format.setSampleFormat(QAudioFormat::Int16);

        if (!device.isFormatSupported(format)) {
            qCWarning(log::playback) << "Audio device supports no usable 16-bit format";
            return false;
        }
    }

    m_sink = std::make_unique<QAudioSink>(device, format);
    m_deviceId = device.id();

    m_format.sampleRate = format.sampleRate();
    m_format.channelCount = format.channelCount();
    m_format.bytesPerSample = 2;

    if (m_buffer) {
        m_buffer->setBytesPerSecond(m_format.bytesPerSecond());
    }

    connect(m_sink.get(), &QAudioSink::stateChanged, this, [this](QAudio::State state) {
        if (state == QAudio::StoppedState && m_sink && m_sink->error() != QAudio::NoError) {
            const QString message =
                QCoreApplication::translate("AudioOutput", "Audio device error (%1)").arg(static_cast<int>(m_sink->error()));
            qCWarning(log::playback).noquote() << message;
            emit deviceError(message);
        }
    });

    qCInfo(log::playback).noquote()
        << "Audio output opened:" << device.description()
        << m_format.sampleRate << "Hz" << m_format.channelCount << "ch s16";

    applyVolume();
    return true;
}

void AudioOutput::start(int64_t startPtsUs, bool requestRenderClock)
{
    if (!m_sink) {
        return;
    }

    // A fresh start() rather than resume(): it discards whatever the device
    // still had queued, which is exactly what must happen after a seek so no
    // audio from the old position is heard.
    m_refill->stop();
    m_stream.reset();
    m_sink->stop();

    auto* device = new RingBufferDevice(m_buffer, this);
    device->open(QIODevice::ReadOnly);

    delete m_device;
    m_device = device;

    m_startPtsUs = startPtsUs;
    if (requestRenderClock) {
        m_stream = platform::ClockedAudioStream::start(
            m_deviceId, m_format, *device, m_muted ? 0.f : float(m_volume));
    }
    if (m_stream) {
        qCDebug(log::playback) << "Using audio render clock";
        m_refill->start();
    } else {
        m_sink->start(m_device);
    }
    m_running = true;
    applyVolume();
}

void AudioOutput::stop()
{
    m_refill->stop();
    m_stream.reset();
    if (m_sink) {
        m_sink->stop();
    }
    if (m_device != nullptr) {
        m_device->close();
        delete m_device;
        m_device = nullptr;
    }
    if (m_buffer) {
        m_buffer->clear();
    }
    m_running = false;
    m_startPtsUs = -1;
}

void AudioOutput::pause()
{
    if (m_sink && m_running) {
        if (m_stream) {
            m_refill->stop();
            m_stream->suspend(true);
        } else m_sink->suspend();
        m_running = false;
    }
}

void AudioOutput::resume()
{
    if (m_sink && !m_running && m_device != nullptr) {
        if (m_stream) {
            m_stream->suspend(false);
            m_refill->start();
        } else m_sink->resume();
        m_running = true;
    }
}

int64_t AudioOutput::positionUs() const
{
    if (!m_sink || m_startPtsUs < 0 || !m_format.isValid()) {
        return -1;
    }

    if (m_device == nullptr) {
        return -1;
    }

    // static_cast, not qobject_cast: RingBufferDevice is a private type in this
    // translation unit with no Q_OBJECT macro, and m_device is only ever
    // assigned in start() from a RingBufferDevice this class allocated. The
    // dynamic type is therefore known, and adding moc machinery to a file-local
    // helper just to re-derive it would be ceremony.
    const auto* device = static_cast<const RingBufferDevice*>(m_device);

    // Until the device has actually taken real audio, there is no audio clock
    // to report. Saying "position 0" here instead would be worse than useless:
    // the caller treats any non-negative answer as authoritative, so a device
    // that never starts delivering would pin the playhead at zero and freeze
    // playback outright. Returning -1 lets the caller fall back to the
    // monotonic clock, so video plays even if audio never arrives.
    if (device->consumedBytes() <= 0) {
        return -1;
    }
    if (m_stream) {
        const auto elapsed = m_stream->elapsedUs();
        return elapsed >= 0 ? m_startPtsUs + elapsed : -1;
    }

    // Qt reports how much audio the device has actually processed since
    // start(). Deriving the position from bytes pulled out of the ring buffer
    // instead does not work: QAudioSink pulls well ahead of what it is playing,
    // so the clock runs fast -- measurably about double on a small buffer, which
    // ends a two-second clip in one second.
    //
    // Even processedUSecs() advances in blocks and can include the initial
    // device fill. The playback clock accounts for that at presentation time.
    return m_startPtsUs + static_cast<int64_t>(m_sink->processedUSecs());
}

int64_t AudioOutput::bufferedMs() const
{
    if (!m_buffer || !m_format.isValid()) {
        return 0;
    }
    return m_format.bytesToMicroseconds(m_buffer->bytesAvailable()) / 1000;
}

int64_t AudioOutput::underrunCount() const
{
    const auto* device = static_cast<const RingBufferDevice*>(m_device);
    return device != nullptr ? device->underruns() : 0;
}

int64_t AudioOutput::realBytesConsumed() const
{
    const auto* device = static_cast<const RingBufferDevice*>(m_device);
    return device != nullptr ? device->consumedBytes() : 0;
}

int64_t AudioOutput::silenceBytesInserted() const
{
    const auto* device = static_cast<const RingBufferDevice*>(m_device);
    return device != nullptr ? device->silenceBytes() : 0;
}

void AudioOutput::setVolume(qreal volume)
{
    m_volume = std::clamp<qreal>(volume, 0.0, 1.0);
    applyVolume();
}

void AudioOutput::setMuted(bool muted)
{
    m_muted = muted;
    applyVolume();
}

void AudioOutput::applyVolume()
{
    if (m_stream) m_stream->setGain(m_muted ? 0.f : float(m_volume));
    if (m_sink) {
        m_sink->setVolume(m_muted ? 0.0 : m_volume);
    }
}

} // namespace atk::audio
