#include "review/SequenceImport.h"

#include "media/MediaDecoder.h"
#include "review/PlaylistImport.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>

namespace atk::review {
namespace {

using Take = timeline::SequenceTake;
using Cancel = std::function<bool()>;

QString versionKey(const QString& name)
{
    return timeline::EditReview::shotKey(name) + QLatin1Char('/')
           + timeline::ReviewSequence::takeTag(name);
}

bool identical(const QString& a, const QString& b, const Cancel& cancelled)
{
    QFile left(a), right(b);
    if (!left.open(QIODevice::ReadOnly) || !right.open(QIODevice::ReadOnly)
        || left.size() != right.size()) return false;
    qint64 remaining = left.size();
    while (remaining > 0) {
        if (cancelled()) return false;
        const auto block = left.read(std::min<qint64>(remaining, 1024 * 1024));
        if (block.isEmpty() || block != right.read(block.size())) return false;
        remaining -= block.size();
    }
    return true;
}

bool probe(SequenceCandidate& item, const QByteArray& identity, const Cancel& cancelled)
{
    media::MediaDecoder decoder;
    media::VideoFrame picture;
    QString error;
    if (!decoder.open(item.path, &error, {}, media::VideoColorMode::Auto, identity)
        || !decoder.metadata().isValid() || cancelled()
        || !decoder.frameAtIndex(0, picture, &error, cancelled) || !picture.isValid()) return false;
    auto& m = item.metadata = decoder.metadata();
    if (!m.hasExactFrameCount()) {
        m.frameCount = decoder.countFramesExactly(&error, cancelled);
        if (m.frameCount < 1) return false;
        m.frameCountSource = media::FrameCountSource::Counted;
    }
    item.take.rate = m.frameRate;
    item.take.frames = m.frameCount;
    item.take.variableRate = m.variableTimingHint;
    return m.frameRate.isValid() && m.frameCount > 0 && m.frameRate.toDouble() <= 240;
}

} // namespace

SequenceImport scanSequenceRoll(const timeline::ReviewSequence& edit,
    const QVector<SequenceFile>& playlist, const QStringList& paths, bool recursive,
    const Cancel& cancelled, const std::function<void(int, int)>& progress)
{
    SequenceImport result;
    struct Known { Take take; QString path; };
    QMultiHash<QString, Known> versions;
    QHash<QString, SequenceFile> byPath;
    for (const auto& file : playlist) {
        byPath.insert(playlistPathKey(file.path), file);
        const auto stored = edit.takes.constFind(file.id);
        if (stored != edit.takes.cend()) versions.insert(versionKey(stored->name), {*stored, file.path});
    }
    const auto scan = scanPlaylistPaths(paths, recursive, cancelled);
    QVector<FoundClip> movies;
    QSet<QString> seen;
    for (const auto& root : scan.roots) {
        for (const auto& clip : root) {
            if (clip.sequence || media::isStillImagePath(clip.path)) continue;
            const auto key = playlistPathKey(clip.path);
            if (seen.contains(key)) continue;
            seen.insert(key);
            if (edit.index.shots().contains(timeline::EditReview::shotKey(QFileInfo(clip.path).fileName())))
                movies.append(clip);
            else result.unmatched.append(clip.path);
        }
    }

    int done = 0;
    for (const auto& clip : movies) {
        const auto& path = clip.path;
        if (cancelled()) return {};
        progress(done++, int(movies.size()));
        const QFileInfo file(path);
        const auto key = playlistPathKey(path);
        SequenceCandidate candidate;
        candidate.path = path;
        candidate.playlistFolder = clip.playlistFolder;
        auto& t = candidate.take;
        t.name = file.fileName();
        t.roll = file.dir().dirName();
        t.stamp = media::MovieStamp::read(file, true);
        if (t.stamp.fingerprint.isEmpty()) { result.unreadable.append(path); continue; }
        const auto current = byPath.value(key);
        const auto stored = edit.takes.constFind(current.id);
        if (stored != edit.takes.cend()) {
            if (stored->stamp.matches(t.stamp) && stored->stamp.fingerprint == t.stamp.fingerprint) {
                result.duplicates.append(path);
                continue;
            }
            // Keep the old UUID and notes offline. The new file at that
            // same path is a separate candidate requiring an explicit choice.
            result.overwritten.insert(current.id);
        } else {
            t.id = current.id;
        }

        const auto version = versionKey(t.name);
        bool duplicate = false;
        for (auto it = versions.constFind(version); it != versions.cend() && it.key() == version; ++it) {
            const auto& previous = it.value();
            if (t.stamp.bytes != previous.take.stamp.bytes || t.stamp.fingerprint != previous.take.stamp.fingerprint
                || result.overwritten.contains(previous.take.id)) continue;
            if (identical(path, previous.path, cancelled)) { duplicate = true; break; }
        }
        if (duplicate) { result.duplicates.append(path); continue; }
        if (!probe(candidate, t.id.isNull() ? QByteArray{} : current.identity, cancelled)) {
            result.unreadable.append(path);
            continue;
        }
        versions.insert(version, {t, path});
        result.files.append(std::move(candidate));
    }
    return result;
}

} // namespace atk::review
