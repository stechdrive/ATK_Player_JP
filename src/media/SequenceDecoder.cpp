#include "media/SequenceDecoder.h"

#include "media/MediaDecoder.h"
#include "media/ffmpeg/FFmpegUtil.h"
#include "timeline/Timecode.h"

#include <QCoreApplication>
#include <QFileInfo>
#include <QPainter>
#include <QPainterPath>
#include <algorithm>
#include <cmath>
#include <cstring>

namespace atk::media {
namespace {

QString label(const char* text)
{
    return QCoreApplication::translate("SequenceDecoder", text);
}

QImage canvas(QSize size, Qt::GlobalColor color)
{
    QImage result(size, QImage::Format_RGB32);
    result.fill(color);
    return result;
}

QPainterPath wipePath(int code, const QSize& size, double amount)
{
    QPainterPath path;
    const double w = size.width(), h = size.height();
    const double x = amount * w, y = amount * h;
    const QPointF center(w / 2, h / 2);
    const double radius = std::hypot(w, h) / 2;
    switch (code) {
    case 1: path.addRect(0, 0, x, h); break;
    case 2: path.addRect(0, 0, w, y); break;
    case 21: path.addRect((w - x) / 2, 0, x, h); break;
    case 22: path.addRect(0, (h - y) / 2, w, y); break;
    case 41: path.addPolygon(QPolygonF{{0, 0}, {2 * x, 0}, {0, 2 * y}}); break;
    case 42: path.addPolygon(QPolygonF{{w, 0}, {w - 2 * x, 0}, {w, 2 * y}}); break;
    case 101: path.addRect((w - x) / 2, (h - y) / 2, x, y); break;
    case 102: path.addPolygon(QPolygonF{{w / 2, h / 2 - y}, {w / 2 + x, h / 2},
                                       {w / 2, h / 2 + y}, {w / 2 - x, h / 2}}); break;
    case 119: path.addEllipse(center, amount * radius, amount * radius); break;
    case 201:
        path.moveTo(center);
        path.arcTo(center.x() - radius, center.y() - radius, 2 * radius, 2 * radius, 90, -360 * amount);
        path.closeSubpath();
        break;
    }
    return path;
}

} // namespace

struct SequenceDecoder::Reader {
    QUuid id;
    MediaDecoder decoder;
    VideoFrame last;
};

SequenceDecoder::SequenceDecoder(std::shared_ptr<const SequenceSource> source)
    : m_source(std::move(source)) {}

SequenceDecoder::~SequenceDecoder() = default;

bool SequenceDecoder::supportsWipe(int pattern)
{
    switch (std::abs(pattern)) {
    case 0: case 1: case 2: case 21: case 22: case 41: case 42:
    case 101: case 102: case 119: case 201: return true;
    default: return false;
    }
}

VideoFrame SequenceDecoder::read(const QUuid& id, qint64 index, const Cancel& cancel)
{
    if (index < 0 || (cancel && cancel())) return {};
    const auto& edit = m_source->edit;
    const bool base = id.isNull();
    auto found = std::find_if(m_readers.begin(), m_readers.end(),
                              [id](const auto& item) { return item->id == id; });
    // Keep at most the two sides of a transition and a guide. Reader state
    // stays on this thread; straight runs use decoder lookahead without seeking.
    if (found == m_readers.end()) {
        if (m_readers.size() >= 3) m_readers.pop_back();
        auto& entry = *m_readers.emplace_front(std::make_unique<Reader>());
        entry.id = id;
        const auto clip = m_source->clips.value(id);
        const auto path = base ? edit.reference : clip.path;
        if (path.isEmpty()) return {};
        if (!base) {
            const auto take = edit.takes.constFind(id);
            if (take == edit.takes.cend()) return {};
            if (!take->stamp.matches(MovieStamp::read(QFileInfo(path)))) return {};
        }
        QString error;
        if (!entry.decoder.open(path, &error, {}, clip.color, clip.identity)) return {};
        const auto& info = entry.decoder.metadata();
        const bool exact = !info.variableTimingHint && info.frameRate.isValid()
            && qint64(info.frameRate.numerator) * edit.rate().denominator
                == qint64(info.frameRate.denominator) * edit.rate().numerator;
        if (base ? !timeline::ReviewSequence::acceptsReference(info, edit.rate())
                 : (!exact || (info.hasExactFrameCount() && info.frameCount != edit.takes.value(id).frames))) {
            entry.decoder.close();
            return {};
        }
    } else {
        m_readers.splice(m_readers.begin(), m_readers, found);
    }
    auto& reader = *m_readers.front();
    const auto frames = reader.decoder.metadata().frameCount;
    if (!reader.decoder.isOpen() || (frames >= 0 && index >= frames)) return {};
    if (reader.last.frameIndex == index) return reader.last;
    QString error;
    VideoFrame result;
    if (!reader.decoder.frameAtIndex(index, result, &error, cancel) || result.frameIndex != index) return {};
    if (result.image.size() != m_source->size) {
        auto image = canvas(m_source->size, Qt::black);
        const auto scaled = result.image.size().scaled(image.size(), Qt::KeepAspectRatio);
        const QRect rect((image.width() - scaled.width()) / 2, (image.height() - scaled.height()) / 2,
                         scaled.width(), scaled.height());
        QPainter p(&image);
        p.setRenderHint(QPainter::SmoothPixmapTransform);
        p.drawImage(rect, result.image);
        p.end();
        result.image = std::move(image);
        result.preciseImage = {};
    }
    result.sequenceSource = id;
    result.sequenceFrame = index;
    result.sequenceDisplay = base ? SequenceDisplay::Reference : SequenceDisplay::Take;
    reader.last = result;
    return result;
}

VideoFrame SequenceDecoder::offline(const QString& text, const QString& cut, qint64 duration)
{
    const auto key = text + cut + QString::number(duration);
    if (key != m_lastMessage) {
        m_lastMessage = key;
        m_lastCard = canvas(m_source->size, Qt::black);
        QPainter p(&m_lastCard);
        p.fillRect(m_lastCard.rect(), QColor(27, 30, 34));
        const int h = m_lastCard.height();
        auto line = [&](const QString& value, int y, int pixels, QColor color, bool bold) {
            QFont font = p.font();
            font.setBold(bold);
            font.setPixelSize(std::max(9, pixels));
            p.setPen(color);
            p.setFont(font);
            const auto clipped = p.fontMetrics().elidedText(value, Qt::ElideMiddle, m_lastCard.width() * 9 / 10);
            p.drawText(QRect(0, y - pixels, m_lastCard.width(), 2 * pixels), Qt::AlignCenter, clipped);
        };
        line(cut, h * 38 / 100, h / 11, QColor(236, 240, 244), true);
        line(text, h * 52 / 100, h / 20, QColor(255, 193, 97), true);
        line(label("%1 frames").arg(duration), h * 63 / 100, h / 29, QColor(173, 182, 190), false);
    }
    VideoFrame result;
    result.image = m_lastCard;
    result.sequenceDisplay = SequenceDisplay::Offline;
    return result;
}

VideoFrame SequenceDecoder::guide(qint64 record, const Cancel& cancel)
{
    if (m_source->edit.reference.isEmpty()) return {};
    return read({}, record - m_source->edit.referenceStart, cancel);
}

VideoFrame SequenceDecoder::picture(const Event& e, qint64 record, const Cancel& cancel)
{
    const auto& edit = m_source->edit;
    if (e.kind == Event::Black || e.kind == Event::White) {
        auto& image = e.kind == Event::White ? m_white : m_black;
        if (image.isNull()) image = canvas(m_source->size, e.kind == Event::White ? Qt::white : Qt::black);
        VideoFrame result;
        result.image = image;
        result.sequenceDisplay = SequenceDisplay::Color;
        return result;
    }
    if (e.cut < 0) {
        auto base = guide(record, cancel);
        return !base.image.isNull() ? base
            : offline(label("No footage"), e.edit.clip, e.edit.out - e.edit.in);
    }
    const auto& cut = edit.cuts.at(e.cut);
    if (!cut.source.isNull()) {
        auto decoded = read(cut.source, cut.path.sourceAt(record - cut.in), cancel);
        if (!decoded.image.isNull()) return decoded;
    }
    auto base = guide(record, cancel);
    if (!base.image.isNull()) return base;
    return offline(cut.source.isNull() ? label("No footage") : label("Media offline"),
                   cut.label(), cut.out - cut.in);
}

VideoFrame SequenceDecoder::layer(const Track& track, int at, qint64 record, const Cancel& cancel)
{
    const auto& e = track.at(at);
    const auto elapsed = record - e.edit.in;
    if (elapsed >= e.edit.dissolve) return picture(e, record, cancel);
    const auto* outgoing = at > 0 && track.at(at - 1).edit.out == e.edit.in ? &track.at(at - 1) : nullptr;
    if (!supportsWipe(e.edit.wipe)) {
        auto base = guide(record, cancel);
        return !base.image.isNull() ? base
            : offline(label("Unsupported wipe"), QStringLiteral("W%1").arg(e.edit.wipe), e.edit.dissolve);
    }
    auto b = picture(e, record, cancel);
    // A status card must stay legible from the very first frame.
    if (b.sequenceDisplay == SequenceDisplay::Reference || b.sequenceDisplay == SequenceDisplay::Offline)
        return b;
    VideoFrame a;
    if (e.fadeFrom != Event::Reference) {
        Event fill;
        fill.kind = e.fadeFrom;
        a = picture(fill, record, cancel);
    } else if (outgoing) a = picture(*outgoing, record, cancel);
    else a.image = canvas(m_source->size, Qt::black);
    // A flattened guide already contains the effect. Do not dissolve it twice.
    if (a.sequenceDisplay == SequenceDisplay::Reference) return a;
    if (a.sequenceDisplay == SequenceDisplay::Offline) return b;
    const double level = double(elapsed + 1) / e.edit.dissolve;
    if (level >= 1) return b;
    QImage image = a.image;
    QPainter painter(&image);
    if (e.edit.wipe) {
        const bool reverse = e.edit.wipe < 0;
        auto clip = wipePath(std::abs(e.edit.wipe), image.size(), reverse ? 1 - level : level);
        if (reverse) {
            QPainterPath full;
            full.addRect(image.rect());
            clip = full.subtracted(clip);
        }
        painter.setClipPath(clip);
    } else {
        painter.setOpacity(level);
    }
    painter.drawImage(0, 0, b.image);
    painter.end();
    auto result = b.sequenceDisplay == SequenceDisplay::Color ? a : b;
    result.image = std::move(image);
    result.preciseImage = {};
    return result;
}

bool SequenceDecoder::frame(qint64 frameIndex, VideoFrame& out, const Cancel& cancel)
{
    const auto& edit = m_source->edit;
    const qint64 record = edit.first + frameIndex;
    out = {};
    for (auto it = edit.tracks.cend(); it != edit.tracks.cbegin();) {
        const auto& track = *--it;
        const int at = edit.visibleEvent(track, record);
        if (at < 0) continue;
        const auto& e = track.at(at);
        // An unrenderable overlay cannot replace an adopted picture with
        // the old flattened guide. Use the same precedence as cutAt().
        if (e.kind == Event::Reference && (e.edit.title || e.edit.composite)) continue;
        out = layer(track, at, record, cancel);
        break;
    }
    if (out.image.isNull()) out = guide(record, cancel);
    if (out.image.isNull()) out = offline(label("No footage"), timeline::timecode::fromFrame(record, edit.rate()), 1);
    if (cancel && cancel()) return false;
    out.width = out.image.width();
    out.height = out.image.height();
    out.ptsTicks = out.frameIndex = frameIndex;
    out.durationTicks = 1;
    out.ptsUs = ffmpeg::frameIndexToMicroseconds(frameIndex, {edit.rate().numerator, edit.rate().denominator});
    return true;
}

bool SequenceDecoder::configureAudio(const AudioFormat& format, QString* error)
{
    const auto& s = m_source->edit;
    if (s.mix.isEmpty() || !format.isValid() || format.bytesPerSample != 2) return false;
    if ((!m_audio.isOpen() || m_audio.format().sampleRate != format.sampleRate
         || m_audio.format().channelCount != format.channelCount)
        && !m_audio.open(s.mix, format, error)) return false;
    const AVRational samples{1, format.sampleRate};
    const AVRational rate{s.rate().denominator, s.rate().numerator};
    m_audioOffset = av_rescale_q(s.first - s.mixStart, rate, samples)
        + av_rescale_q(s.offset48k, {1, 48000}, samples)
        + ffmpeg::microsecondsToPts(m_audio.pictureOffsetUs(), samples);
    m_audioEnd = av_rescale_q(s.length(), rate, samples);
    return true;
}

qint64 SequenceDecoder::audioOffsetUs() const
{
    return ffmpeg::ptsToMicroseconds(m_audioOffset, {1, m_audio.format().sampleRate});
}

bool SequenceDecoder::startAudio(qint64 frame, QString* error)
{
    if (!m_audio.isOpen()) return false;
    const auto rate = m_source->edit.rate();
    const auto hz = m_audio.format().sampleRate;
    m_cursor = av_rescale_q(frame, {rate.denominator, rate.numerator}, {1, hz});
    m_chunk = {};
    const qint64 seek = std::max<qint64>(0, m_cursor + m_audioOffset - hz / 4);
    const auto us = ffmpeg::ptsToMicroseconds(seek, {1, hz});
    m_exhausted = m_audio.durationUs() > 0 && us >= m_audio.durationUs();
    return m_exhausted || m_audio.seekToMicroseconds(us, error, true);
}

// Keep only one packet of the full mix, including for hour-long programmes.
// The sequence clock continues in silence before and after the guide.
bool SequenceDecoder::audioChunk(AudioChunk& out, QString* error)
{
    if (!m_audio.isOpen() || m_cursor >= m_audioEnd) return false;
    const auto format = m_audio.format();
    const auto stride = format.bytesPerFrame();
    const AVRational samples{1, format.sampleRate};
    out = {};
    out.ptsUs = ffmpeg::ptsToMicroseconds(m_cursor, samples);
    const auto end = std::min(m_audioEnd, m_cursor + 4096);
    out.pcm = QByteArray((end - m_cursor) * stride, char(0));
    while (!m_exhausted && end + m_audioOffset > 0) {
        if (m_chunk.pcm.isEmpty() && !m_audio.readChunk(m_chunk, error)) {
            m_exhausted = true;
            break;
        }
        const qint64 start = ffmpeg::microsecondsToPts(m_chunk.ptsUs, samples) - m_audioOffset;
        if (start >= end) break;
        const qint64 stop = start + m_chunk.pcm.size() / stride;
        const auto first = std::max(start, m_cursor);
        const auto last = std::min(stop, end);
        if (last > first)
            std::memcpy(out.pcm.data() + (first - m_cursor) * stride,
                        m_chunk.pcm.constData() + (first - start) * stride, size_t((last - first) * stride));
        if (stop > end) break;
        m_chunk = {};
    }
    m_cursor = end;
    return true;
}

} // namespace atk::media
