#pragma once

#include "platform/CompoundStorage.h"

#include <QMap>
#include <QtEndian>

// A minimal AAF object graph in memory. Its right channel is deliberately
// enumerated first. The track references, never directory order, specify L/R.
namespace aaf_fixture {

struct Stream final : atk::platform::CompoundStream {
    QByteArray bytes;
    qint64 size() const override { return bytes.size(); }
    QByteArray read(qint64 pos, int n) override
    {
        return pos >= 0 && n > 0 && pos <= size() - n ? bytes.mid(pos, n) : QByteArray{};
    }
};

struct Storage final : atk::platform::CompoundStorage {
    QMap<QString, Storage> children;
    QMap<QString, QByteArray> streams;
    QUuid id;

    QVector<Folder> folders() const override
    {
        QVector<Folder> result;
        for (auto it = children.cbegin(); it != children.cend(); ++it)
            result.append({it.key(), it.value().id});
        return result;
    }
    std::unique_ptr<CompoundStorage> folder(const QString& name) const override
    {
        return children.contains(name) ? std::make_unique<Storage>(children.value(name)) : nullptr;
    }
    std::unique_ptr<atk::platform::CompoundStream> stream(const QString& name) const override
    {
        if (!streams.contains(name)) return {};
        auto s = std::make_unique<Stream>();
        s->bytes = streams.value(name);
        return s;
    }
};

template<class T>
QByteArray le(T n)
{
    QByteArray bytes(sizeof(T), Qt::Uninitialized);
    qToLittleEndian<T>(n, bytes.data());
    return bytes;
}

void properties(Storage& folder, const QMap<quint16, QByteArray>& values)
{
    QByteArray data = QByteArray("L ") + le<quint16>(quint16(values.size()));
    for (auto it = values.cbegin(); it != values.cend(); ++it)
        data += le(it.key()) + le<quint16>(0x82) + le<quint16>(quint16(it.value().size()));
    for (const auto& bytes : values) data += bytes;
    folder.streams[QStringLiteral("properties")] = data;
}

constexpr int samples = 24000;
inline const QByteArray sound = QByteArray::fromHex("0300011b10e1ebe178ef6cd211807d006008143e6f");

QByteArray wave(char value)
{
    const QByteArray data(2 * samples, value);
    return "RIFF" + le<int>(int(data.size()) + 36) + "WAVEfmt " + le(16) + le<quint16>(1)
        + le<quint16>(1) + le(48000) + le(96000) + le<quint16>(2) + le<quint16>(16)
        + "data" + le<int>(int(data.size())) + data;
}

enum class Fault { None, BrokenReference, Trim, MultiClip, BadLength, Truncated };

std::unique_ptr<Storage> document(Fault fault = Fault::None)
{
    auto root = std::make_unique<Storage>();
    auto& content = root->children[QStringLiteral("Header-2")].children[QStringLiteral("Content-3b03")];
    auto& sequence = content.children[QStringLiteral("Mobs-1901{0}")];
    sequence.id = QUuid(QStringLiteral("0d010101-0101-3500-060e-2b3402060101"));
    auto& tc = sequence.children[QStringLiteral("Slots-4403{0}")];
    const auto editRate = le(24) + le(1);
    properties(tc, {{0x4801, le(1)}, {0x4b01, editRate}, {0x4b02, le<qint64>(24)}});
    properties(tc.children[QStringLiteral("Segment-4803")],
               {{0x1501, le<qint64>(86400)}, {0x1502, le<quint16>(24)}, {0x1503, le<quint8>(0)}});
    const QByteArray masterId(32, 'M');
    auto& master = content.children[QStringLiteral("Mobs-1901{1}")];
    properties(master, {{0x4401, masterId}});
    content.streams[QStringLiteral("Mobs-1901 index")] = le(1) + le(2) + le(-1) + le<quint16>(0x4401)
        + le<quint8>(32) + le(1) + le(1) + masterId;
    const auto duration = le<qint64>(12);
    for (int i = 0; i < 2; ++i) {
        const int channel = 2 - i;
        const auto essenceId = QByteArray(32, char('0' + i));
        const auto name = QStringLiteral("Slots-4403{%1}").arg(i + 1);
        auto& track = sequence.children[name];
        properties(track, {{0x4804, le(channel)}, {0x4b01, editRate}});
        auto& segment = track.children[QStringLiteral("Segment-4803")];
        properties(segment, {{0x0201, sound}, {0x0202, duration}, {0x1001, "refs"}});
        properties(segment.children[QStringLiteral("Components-1001{0}")],
                   {{0x0201, sound}, {0x0202, duration}, {0x1101, masterId}, {0x1102, le(channel)},
                    {0x1201, le<qint64>(fault == Fault::Trim ? 1 : 0)}});
        if (fault == Fault::MultiClip) segment.children[QStringLiteral("Components-1001{1}")] = {};
        auto& slot = master.children[name];
        properties(slot, {{0x4801, le(channel)}, {0x4b01, editRate}});
        properties(slot.children[QStringLiteral("Segment-4803")],
                   {{0x0201, sound}, {0x0202, duration}, {0x1101, essenceId},
                    {0x1102, le(1)}, {0x1201, le<qint64>(0)}});
        auto& data = content.children[QStringLiteral("EssenceData-1902{%1}").arg(i)];
        properties(data, {{0x2701, fault == Fault::BrokenReference ? masterId : essenceId}});
        auto bytes = wave(i == 0 ? 'R' : 'L');
        if (fault == Fault::BadLength) bytes.replace(40, 4, le(200));
        if (fault == Fault::Truncated) bytes.chop(5);
        data.streams[QStringLiteral("Data-2702")] = bytes;
    }
    return root;
}

} // namespace aaf_fixture
