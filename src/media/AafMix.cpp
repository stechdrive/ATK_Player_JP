#include "media/AafMix.h"

#include "platform/CompoundStorage.h"
#include "timeline/Timecode.h"

#include <QCoreApplication>
#include <QHash>
#include <QtEndian>
#include <algorithm>
#include <array>
#include <cstring>
#include <limits>

namespace atk::media {
namespace {

using Storage = platform::CompoundStorage;
using Folder = std::unique_ptr<Storage>;
using Stream = std::unique_ptr<platform::CompoundStream>;
using Properties = QHash<quint16, QByteArray>;

template<typename T>
T number(const QByteArray& bytes, int offset = 0, T fallback = 0)
{
    if (offset < 0 || offset + int(sizeof(T)) > bytes.size()) return fallback;
    return qFromLittleEndian<T>(bytes.constData() + offset);
}

QByteArray smallStream(const Folder& folder, const QString& name, int limit)
{
    auto stream = folder ? folder->stream(name) : nullptr;
    return stream && stream->size() <= limit ? stream->read(0, int(stream->size())) : QByteArray{};
}

// AAF structured storage encodes each object's little-endian property
// directory as (local tag, form, byte count), followed by the packed values.
Properties properties(const Folder& folder)
{
    const auto data = smallStream(folder, QStringLiteral("properties"), 1024 * 1024);
    const int count = number<quint16>(data, 2);
    int pos = 4 + 6 * count;
    if (data.size() < pos || data[0] != 'L' || count > 4096) return {};
    Properties result;
    for (int i = 0; i < count; ++i) {
        const auto tag = number<quint16>(data, 4 + i * 6);
        const auto size = number<quint16>(data, 8 + i * 6);
        if (pos + size > data.size() || result.contains(tag)) return {};
        result.insert(tag, data.mid(pos, size));
        pos += size;
    }
    return result;
}

bool sound(const Properties& p)
{
    // DataDefinition is a weak reference. Its key, not its position in
    // the dictionary, identifies sound.
    static const auto id = QByteArray::fromHex("e1ebe178ef6cd211807d006008143e6f");
    return p.value(0x0201).endsWith(id);
}

struct Clip {
    QByteArray mob;
    quint32 slot = 0;
    qint64 length = 0;
};

Clip singleClip(const Folder& segment, const Properties& p)
{
    auto clip = p;
    if (p.contains(0x1001)) {
        // This is a sequence. Editing, fillers and gain effects are not a
        // flat guide. Do not silently play just the first of several clips.
        const auto children = segment->folders();
        if (children.size() != 1 || !children.first().name.startsWith(QStringLiteral("Components-1001{")))
            return {};
        clip = properties(segment->folder(children.first().name));
        if (clip.value(0x0202) != p.value(0x0202)) return {};
    }
    if (!sound(clip) || clip.value(0x1101).size() != 32
        || number<qint64>(clip.value(0x1201), 0, -1) != 0) return {};
    return {clip.value(0x1101), number<quint32>(clip.value(0x1102)), number<qint64>(clip.value(0x0202))};
}

struct MixMap {
    FrameRate rate;
    QString timecode;
    qint64 frames = 0;
    std::array<Clip, 2> tracks;
    int count = 0;
};

FrameRate slotRate(const Properties& slot)
{
    const auto bytes = slot.value(0x4b01);
    return {number<qint32>(bytes), number<qint32>(bytes, 4)};
}

bool readComposition(const Folder& composition, MixMap& mix)
{
    if (!composition) return false;
    const auto children = composition->folders();
    if (children.size() > 1024) return false;
    FrameRate tcRate;
    qint64 start = -1;
    int fps = 0;
    for (const auto& item : children) {
        if (!item.name.startsWith(QStringLiteral("Slots-4403{"))) continue;
        auto slot = composition->folder(item.name);
        auto segment = slot ? slot->folder(QStringLiteral("Segment-4803")) : nullptr;
        const auto p = properties(segment);
        if (p.isEmpty()) return false;
        const auto info = properties(slot);
        const auto track = number<quint32>(info.value(0x4804));
        if (p.contains(0x1501) && (track == 1 || (!track && number<quint32>(info.value(0x4801)) == 1))
            && p.value(0x1503) == QByteArray(1, '\0')) {
            start = number<qint64>(p.value(0x1501), 0, -1);
            fps = number<quint16>(p.value(0x1502));
            tcRate = slotRate(info);
        }
        if (!sound(p)) continue;
        if (mix.count >= 2 || track > 2) return false;
        const auto channel = track ? track - 1 : 0;
        const auto clip = singleClip(segment, p);
        const auto rate = slotRate(info);
        if (!clip.slot || clip.length < 1 || clip.length > 100'000'000 || !rate.isValid()
            || rate.toDouble() < 1 || rate.toDouble() > 240 || mix.tracks[channel].slot
            || (mix.count && (rate != mix.rate || clip.length != mix.frames))) return false;
        mix.rate = rate;
        mix.frames = clip.length;
        mix.tracks[channel] = clip;
        ++mix.count;
    }
    if (!mix.tracks[0].slot) return false;
    if (mix.count == 2 && (mix.tracks[0].mob != mix.tracks[1].mob
                            || mix.tracks[0].slot == mix.tracks[1].slot)) return false;
    // Timecode::Start describes the first sample. TimelineMobSlot::Origin
    // can refer to a different sync point, e.g. the end of the colour bars.
    if (start >= 0 && start < 86400LL * fps && tcRate == mix.rate && fps == qRound(tcRate.toDouble()))
        mix.timecode = timeline::timecode::fromFrame(start, tcRate);
    return true;
}

// Strong-reference set index: header, then local key, reference count and
// 32-byte MobID. Locate the master without opening every picture mob.
Folder findMaster(const Folder& content, const QByteArray& id)
{
    const auto index = smallStream(content, QStringLiteral("Mobs-1901 index"), 4 * 1024 * 1024);
    const auto count = number<quint32>(index);
    if (count > 65536 || index.size() != 15 + count * 40 || number<quint16>(index, 12) != 0x4401
        || index[14] != 32) return {};
    for (quint32 i = 0; i < count; ++i) {
        const auto offset = int(15 + i * 40);
        if (QByteArrayView(index).sliced(offset + 8, 32) != id) continue;
        const auto name = QStringLiteral("Mobs-1901{%1}").arg(number<quint32>(index, offset), 0, 16);
        auto master = content->folder(name);
        if (properties(master).value(0x4401) == id) return master;
        return {};
    }
    return {};
}

bool resolveEssence(const Folder& content, MixMap& mix)
{
    const auto master = findMaster(content, mix.tracks[0].mob);
    if (!master) return false;
    const auto children = master->folders();
    if (children.size() > 1024) return false;
    for (int i = 0; i < mix.count; ++i) {
        auto& track = mix.tracks[i];
        Clip ref;
        for (const auto& item : children) {
            if (!item.name.startsWith(QStringLiteral("Slots-4403{"))) continue;
            auto slot = master->folder(item.name);
            const auto info = properties(slot);
            if (number<quint32>(info.value(0x4801)) != track.slot) continue;
            if (ref.slot || slotRate(info) != mix.rate || number<qint64>(info.value(0x4b02)) != 0)
                return false;
            auto segment = slot->folder(QStringLiteral("Segment-4803"));
            ref = singleClip(segment, properties(segment));
        }
        if (!ref.slot || ref.length != mix.frames) return false;
        track = ref;
    }
    return mix.count != 2 || mix.tracks[0].mob != mix.tracks[1].mob;
}

struct Wave {
    Stream stream;
    int channels = 0;
    int hz = 0;
    int depth = 0;
    qint64 offset = 0;
    qint64 samples = 0;

    bool parse()
    {
        if (!stream) return false;
        const auto riff = stream->read(0, 12);
        if (!riff.startsWith("RIFF") || !riff.endsWith("WAVE")) return false;
        const auto end = qint64(number<quint32>(riff, 4)) + 8;
        if (end > stream->size()) return false;
        qint64 pos = 12;
        for (int chunk = 0; chunk < 256 && pos + 8 <= end; ++chunk) {
            const auto tag = stream->read(pos, 8);
            if (tag.size() != 8) return false;
            const auto size = qint64(number<quint32>(tag, 4));
            pos += 8;
            if (pos + size > end) return false;
            if (tag.startsWith("fmt ") && size >= 16) {
                const auto fmt = stream->read(pos, 16);
                if (number<quint16>(fmt) != 1) return false;
                channels = number<quint16>(fmt, 2);
                hz = number<qint32>(fmt, 4);
                depth = number<quint16>(fmt, 14);
                if ((channels != 1 && channels != 2) || hz < 8000 || hz > 192000
                    || (depth != 16 && depth != 24 && depth != 32)
                    || number<quint16>(fmt, 12) != channels * depth / 8) return false;
            } else if (tag.startsWith("data") && channels) {
                const auto stride = channels * depth / 8;
                offset = pos;
                samples = size / stride;
                return size && size % stride == 0;
            }
            pos += size + size % 2;
        }
        return false;
    }
};

} // namespace

struct AafMix::Data {
    Folder root;
    Folder header;
    Folder content;
    std::array<Folder, 2> containers;
    std::array<Wave, 2> waves;
    MixMap mix;
    QByteArray waveHeader;
    qint64 size = 0;
    qint64 position = 0;
    AVIOContext* avio = nullptr;

    ~Data()
    {
        if (avio) {
            av_freep(&avio->buffer);
            avio_context_free(&avio);
        }
    }

    bool load(Folder document)
    {
        root = std::move(document);
        header = root ? root->folder(QStringLiteral("Header-2")) : nullptr;
        content = header ? header->folder(QStringLiteral("Content-3b03")) : nullptr;
        if (!content) return false;
        const auto children = content->folders();
        const QUuid compositionId(QStringLiteral("0d010101-0101-3500-060e-2b3402060101"));
        const auto topLevel = QByteArray::fromHex("0201010d01010007060e2b3404010101");
        QStringList compositions, top, essence;
        for (const auto& item : children) {
            if (item.classId == compositionId) {
                if (compositions.size() >= 128) return false;
                compositions << item.name;
                if (properties(content->folder(item.name)).value(0x4408) == topLevel)
                    top << item.name;
            }
            if (item.name.startsWith(QStringLiteral("EssenceData-1902{"))) essence << item.name;
        }
        if (top.isEmpty()) top = compositions;
        if (top.size() != 1 || essence.isEmpty() || essence.size() > 1024
            || !readComposition(content->folder(top.first()), mix)
            || !resolveEssence(content, mix)) return false;
        for (const auto& name : essence) {
            auto storage = content->folder(name);
            const auto id = properties(storage).value(0x2701);
            for (int i = 0; i < mix.count; ++i) {
                if (mix.tracks[i].mob != id) continue;
                if (containers[i]) return false;
                containers[i] = std::move(storage);
                auto& w = waves[i];
                w.stream = containers[i]->stream(QStringLiteral("Data-2702"));
                if (!w.parse() || (mix.count == 2 && w.channels != 1)) return false;
                const auto expected = av_rescale_q(mix.frames,
                    {mix.rate.denominator, mix.rate.numerator}, {1, w.hz});
                if (std::abs(w.samples - expected) > 1) return false;
            }
        }
        const auto& first = waves[0];
        if (!first.stream) return false;
        if (mix.count == 2 && (waves[1].samples != first.samples || waves[1].hz != first.hz
                               || waves[1].depth != first.depth)) return false;
        const int channels = first.channels * mix.count;
        const int stride = channels * first.depth / 8;
        size = 44 + first.samples * stride;
        if (size > std::numeric_limits<quint32>::max()) return false;
        waveHeader.resize(44);
        auto* h = waveHeader.data();
        std::memcpy(h, "RIFF", 4);
        qToLittleEndian<quint32>(quint32(size - 8), h + 4);
        std::memcpy(h + 8, "WAVEfmt ", 8);
        qToLittleEndian<quint32>(16, h + 16);
        qToLittleEndian<quint16>(1, h + 20);
        qToLittleEndian<quint16>(quint16(channels), h + 22);
        qToLittleEndian<quint32>(first.hz, h + 24);
        qToLittleEndian<quint32>(first.hz * stride, h + 28);
        qToLittleEndian<quint16>(quint16(stride), h + 32);
        qToLittleEndian<quint16>(quint16(first.depth), h + 34);
        std::memcpy(h + 36, "data", 4);
        qToLittleEndian<quint32>(quint32(size - 44), h + 40);
        return true;
    }

    int read(uint8_t* dst, int requested)
    {
        if (position >= size) return AVERROR_EOF;
        if (requested <= 0) return AVERROR(EINVAL);
        const auto length = int(std::min<qint64>({requested, size - position, 256 * 1024}));
        if (position < waveHeader.size()) {
            const auto n = std::min(length, int(waveHeader.size() - position));
            std::memcpy(dst, waveHeader.constData() + position, n);
            position += n;
            return n;
        }
        const auto offset = position - waveHeader.size();
        if (mix.count == 1) {
            const auto block = waves[0].stream->read(waves[0].offset + offset, length);
            if (block.size() != length) return AVERROR(EIO);
            std::memcpy(dst, block.constData(), length);
        } else {
            // FFmpeg can seek to any byte, including the middle of a sample.
            const auto bytes = waves[0].depth / 8;
            const auto stride = 2 * bytes;
            const auto skip = int(offset % stride);
            const auto first = offset / stride;
            const int count = (length + skip + stride - 1) / stride;
            QByteArray pair(count * stride, Qt::Uninitialized);
            auto* out = pair.data();
            for (int i = 0; i < 2; ++i) {
                auto& w = waves[i];
                const auto block = w.stream->read(w.offset + first * bytes, count * bytes);
                if (block.size() != count * bytes) return AVERROR(EIO);
                for (int j = 0; j < count; ++j)
                    std::memcpy(out + j * stride + i * bytes, block.constData() + j * bytes, size_t(bytes));
            }
            std::memcpy(dst, pair.constData() + skip, length);
        }
        position += length;
        return length;
    }

    static int64_t seek(void* opaque, int64_t offset, int mode)
    {
        auto& d = *static_cast<Data*>(opaque);
        mode &= ~AVSEEK_FORCE;
        if (mode == AVSEEK_SIZE) return d.size;
        if (mode != SEEK_SET && mode != SEEK_CUR && mode != SEEK_END) return AVERROR(EINVAL);
        const auto base = mode == SEEK_END ? d.size : mode == SEEK_CUR ? d.position : 0;
        if (offset < -base || offset > d.size - base) return AVERROR(EINVAL);
        return d.position = base + offset;
    }
};

AafMix::AafMix() = default;
AafMix::~AafMix() = default;
AVIOContext* AafMix::io() const { return m_data->avio; }
QString AafMix::timecode() const { return m_data->mix.timecode; }
FrameRate AafMix::rate() const { return m_data->mix.rate; }

bool AafMix::open(const QString& path, QString* error)
{
    return open(Storage::open(path), error);
}

bool AafMix::open(Folder document, QString* error)
{
    auto d = std::make_unique<Data>();
    if (!d->load(std::move(document))) {
        if (error) *error = QCoreApplication::translate("EditAudio",
            "Cannot identify one continuous embedded PCM mix in this AAF. Select a mix WAV or a guide movie.");
        return false;
    }
    constexpr int bytes = 64 * 1024;
    auto* buffer = static_cast<uint8_t*>(av_malloc(bytes));
    if (!buffer) return false;
    d->avio = avio_alloc_context(buffer, bytes, 0, d.get(),
        [](void* opaque, uint8_t* dst, int n) { return static_cast<Data*>(opaque)->read(dst, n); },
        nullptr, &Data::seek);
    if (!d->avio) {
        av_free(buffer);
        return false;
    }
    m_data = std::move(d);
    return true;
}

} // namespace atk::media
