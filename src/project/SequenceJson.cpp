#include "project/SequenceJson.h"

#include "timeline/CutName.h"

#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <algorithm>

namespace atk::project {
using namespace Qt::StringLiterals;
namespace {

QString uuid(const QUuid& id)
{
    return id.isNull() ? QString() : id.toString(QUuid::WithoutBraces);
}

bool validRate(media::FrameRate r)
{
    return r.isValid() && r.toDouble() >= 1 && r.toDouble() <= 240;
}

} // namespace

QJsonObject sequenceJson(const timeline::ReviewSequence& s, const QString& projectFile)
{
    const QDir base(QFileInfo(projectFile).absolutePath());
    const auto store = [&](const QString& path) {
        if (path.isEmpty()) return QString();
        auto relative = base.relativeFilePath(path);
        return relative.startsWith(u"../"_s) ? path : relative;
    };
    QJsonArray edls, events, cuts, takes;
    for (const auto& file : s.edls) edls.append(store(file));
    // Save the actual edit. Reopening never requires the original EDLs or
    // silently adopts somebody else's subsequent overwrite of those files.
    for (const auto& e : s.index.events()) {
        events.append(QJsonObject{{u"track"_s, e.track}, {u"clip"_s, e.clip},
            {u"in"_s, e.in}, {u"out"_s, e.out}, {u"sourceIn"_s, e.sourceIn}, {u"sourceOut"_s, e.sourceOut},
            {u"overlap"_s, e.dissolve}, {u"wipe"_s, e.wipe}, {u"title"_s, e.title},
            {u"retimed"_s, e.retimed}, {u"composite"_s, e.composite}});
    }
    auto ids = s.takes.keys();
    std::sort(ids.begin(), ids.end());
    for (const auto& id : ids) {
        const auto& t = *s.takes.constFind(id);
        takes.append(QJsonObject{{u"source"_s, uuid(id)}, {u"name"_s, t.name}, {u"roll"_s, t.roll},
            {u"frames"_s, t.frames}, {u"numerator"_s, t.rate.numerator}, {u"denominator"_s, t.rate.denominator},
            {u"variable"_s, t.variableRate}, {u"size"_s, t.stamp.bytes}, {u"modified"_s, t.stamp.modified},
            {u"fingerprint"_s, QString::fromLatin1(t.stamp.fingerprint.toHex())}, {u"batch"_s, t.batch}});
    }
    for (const auto& cut : s.cuts) {
        QJsonArray spans;
        for (const auto& span : cut.path.spans) spans.append(QJsonArray{span.source, span.length});
        cuts.append(QJsonObject{{u"key"_s, cut.key}, {u"in"_s, cut.in},
            {u"source"_s, uuid(cut.source)}, {u"previous"_s, uuid(cut.previous)},
            {u"locked"_s, cut.locked}, {u"check"_s, cut.check}, {u"spans"_s, spans}, {u"changed"_s, cut.lastChange}});
    }
    QJsonObject json{{u"name"_s, s.name}, {u"edls"_s, edls}, {u"mix"_s, store(s.mix)},
        {u"reference"_s, store(s.reference)}, {u"mixStart"_s, s.mixStart}, {u"referenceStart"_s, s.referenceStart},
        {u"offset48k"_s, s.offset48k}, {u"slate"_s, s.board}, {u"tail"_s, s.tail},
        {u"numerator"_s, s.rate().numerator}, {u"denominator"_s, s.rate().denominator},
        {u"batch"_s, s.batch}, {u"position"_s, s.position}, {u"active"_s, s.active},
        {u"range"_s, QJsonArray{qint64(s.range.startFrame), qint64(s.range.endFrame), s.range.enabled}},
        {u"events"_s, events}, {u"takes"_s, takes}, {u"cuts"_s, cuts}};
    QJsonArray audio;
    for (auto it = s.otherAudio.cbegin(); it != s.otherAudio.cend(); ++it)
        audio.append(QJsonArray{store(it.key()), it->start, it->offset48k});
    if (!audio.isEmpty()) json.insert(u"otherAudio"_s, audio);
    if (const auto& a = s.index.audio()) {
        json.insert(u"audioEdit"_s, QJsonObject{{u"clip"_s, a->clip}, {u"sourceIn"_s, a->sourceIn},
                                                {u"in"_s, a->in}, {u"out"_s, a->out}});
    }
    return json;
}

bool readSequence(const QJsonObject& json, const QString& projectFile, const QSet<QUuid>& sources,
                  timeline::ReviewSequence& s)
{
    const QDir base(QFileInfo(projectFile).absolutePath());
    const auto resolve = [&](const QJsonValue& v) {
        const auto path = v.toString();
        return path.isEmpty() ? QString() : QDir::cleanPath(base.absoluteFilePath(path));
    };
    const media::FrameRate rate{json[u"numerator"_s].toInt(), json[u"denominator"_s].toInt()};
    if (!validRate(rate)) return false;
    s.name = json[u"name"_s].toString().trimmed().left(256);
    for (const auto& edl : json[u"edls"_s].toArray()) s.edls.append(resolve(edl));
    s.mix = resolve(json[u"mix"_s]);
    s.reference = resolve(json[u"reference"_s]);
    s.mixStart = json[u"mixStart"_s].toInteger(-1);
    s.referenceStart = json[u"referenceStart"_s].toInteger(-1);
    s.offset48k = json[u"offset48k"_s].toInt();
    s.board = json[u"slate"_s].toInt(-1);
    s.tail = json[u"tail"_s].toInt(-1);
    s.batch = json[u"batch"_s].toInt(-1);
    constexpr qint64 limit = 2'000'000'000;
    if (s.name.isEmpty() || s.edls.size() > 32 || s.board < 0 || s.board > 9999 || s.tail < 0 || s.tail > 9999
        || s.mixStart < 0 || s.mixStart > limit || s.referenceStart < 0 || s.referenceStart > limit
        || s.batch < 0 || s.batch > 10'000'000 || qAbs(qint64(s.offset48k)) > 48'000 * 3600) return false;

    const auto otherAudio = json[u"otherAudio"_s].toArray();
    if (otherAudio.size() > 64) return false;
    for (const auto& value : otherAudio) {
        const auto item = value.toArray();
        const auto path = resolve(item.at(0));
        const auto frame = item.at(1).toInteger(-1);
        const auto offset = item.at(2).toInt(480001);
        if (item.size() != 3 || path.isEmpty() || path == s.mix || s.otherAudio.contains(path)
            || frame < 0 || frame > limit || qAbs(qint64(offset)) > 480000) return false;
        s.otherAudio.insert(path, {frame, offset});
    }
    const auto array = json[u"events"_s].toArray();
    if (array.isEmpty() || array.size() > 50000) return false;
    QVector<timeline::EdlEvent> events;
    for (const auto& value : array) {
        const auto obj = value.toObject();
        timeline::EdlEvent e;
        e.track = obj[u"track"_s].toInt();
        e.clip = obj[u"clip"_s].toString();
        e.in = obj[u"in"_s].toInteger(-1);
        e.out = obj[u"out"_s].toInteger(-1);
        e.sourceIn = obj[u"sourceIn"_s].toInteger(-1);
        e.sourceOut = obj[u"sourceOut"_s].toInteger(-1);
        e.dissolve = obj[u"overlap"_s].toInt();
        e.wipe = obj[u"wipe"_s].toInt();
        e.title = obj[u"title"_s].toBool();
        e.retimed = obj[u"retimed"_s].toBool();
        e.composite = obj[u"composite"_s].toBool();
        if (e.track < 1 || e.track > 999 || e.clip.size() > 8192 || e.in < 0 || e.out <= e.in || e.out > limit
            || e.sourceIn < 0 || e.sourceIn > limit || e.sourceOut < 0 || e.sourceOut > limit
            || e.dissolve < 0 || e.dissolve > e.out - e.in || qAbs(qint64(e.wipe)) > 999
            || (!events.isEmpty() && (e.track < events.last().track
                || (e.track == events.last().track && e.in < events.last().out)))) return false;
        const auto name = timeline::identifyCut(e.clip, timeline::CutNameSource::Edl);
        e.label = name.markerLabel();
        e.filler = name.filler;
        e.sourceLength = name.sourceLength;
        events.append(e);
    }
    std::optional<timeline::EdlAudio> audio;
    if (json.contains(u"audioEdit"_s)) {
        const auto obj = json[u"audioEdit"_s].toObject();
        const timeline::EdlAudio a{obj[u"clip"_s].toString(), obj[u"sourceIn"_s].toInteger(-1),
                                   obj[u"in"_s].toInteger(-1), obj[u"out"_s].toInteger(-1)};
        if (a.clip.size() > 8192 || a.in < 0 || a.out <= a.in || a.out > limit
            || a.sourceIn < 0 || a.sourceIn > limit) return false;
        audio = a;
    }
    if (!s.build(timeline::EditReview::fromEvents(events, rate, audio)) || s.tracks.size() > 32) return false;
    s.active = json[u"active"_s].toBool();
    s.position = json[u"position"_s].toInteger(-1);
    const auto range = json[u"range"_s].toArray();
    if (range.size() != 3 || s.position < 0 || s.position >= s.length()) return false;
    s.range = {range.at(0).toInteger(-1), range.at(1).toInteger(-1), range.at(2).toBool()};
    if (!s.range.isValid() || s.range.endFrame >= s.length()) return false;

    for (const auto& value : json[u"takes"_s].toArray()) {
        const auto obj = value.toObject();
        timeline::SequenceTake t;
        t.id = QUuid(obj[u"source"_s].toString());
        t.name = obj[u"name"_s].toString();
        t.roll = obj[u"roll"_s].toString();
        t.frames = obj[u"frames"_s].toInteger();
        t.rate = {obj[u"numerator"_s].toInt(), obj[u"denominator"_s].toInt()};
        t.variableRate = obj[u"variable"_s].toBool();
        t.stamp.bytes = obj[u"size"_s].toInteger(-1);
        t.stamp.modified = obj[u"modified"_s].toInteger(-1);
        t.stamp.fingerprint = QByteArray::fromHex(obj[u"fingerprint"_s].toString().toLatin1());
        t.batch = obj[u"batch"_s].toInt(-1);
        if (!sources.contains(t.id) || s.takes.contains(t.id) || t.name.isEmpty() || t.name.size() > 8192
            || t.frames <= 0 || t.frames > limit || !validRate(t.rate)
            || t.batch < 0 || t.batch > s.batch) return false;
        s.takes.insert(t.id, t);
    }
    const auto saved = json[u"cuts"_s].toArray();
    if (saved.size() != s.cuts.size()) return false;
    for (int i = 0; i < saved.size(); ++i) {
        auto& c = s.cuts[i];
        const auto obj = saved.at(i).toObject();
        if (obj[u"key"_s].toString() != c.key || obj[u"in"_s].toInteger(-1) != c.in) return false;
        const auto source = obj[u"source"_s].toString();
        const auto previous = obj[u"previous"_s].toString();
        timeline::EditPath path;
        for (const auto& part : obj[u"spans"_s].toArray()) {
            const auto span = part.toArray();
            if (span.size() != 2) return false;
            const qint64 n = span.at(1).toInteger(-1);
            if (n <= 0 || n > s.length() - path.length()) return false;
            path.spans.append({span.at(0).toInteger(-1), n, path.length()});
        }
        if (!source.isEmpty()) {
            if (!s.assign(i, QUuid(source), path, obj[u"locked"_s].toBool())) return false;
        } else if (path.length()) return false;
        c.previous = QUuid(previous);
        if (!previous.isEmpty() && (!s.takes.contains(c.previous)
            || timeline::EditReview::shotKey(s.takes.value(c.previous).name) != c.key)) return false;
        c.check = obj[u"check"_s].toBool();
        c.lastChange = obj[u"changed"_s].toInt();
        if (c.lastChange < 0 || c.lastChange > s.batch) return false;
    }
    return true;
}

} // namespace atk::project
