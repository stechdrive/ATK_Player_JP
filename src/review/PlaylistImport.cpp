#include "review/PlaylistImport.h"

#include "media/MediaDecoder.h"

#include <QDir>
#include <QFileInfo>

#include <algorithm>

namespace atk::review {

QString playlistPathKey(const QString& path)
{
    return QDir::cleanPath(path).toCaseFolded();
}

PlaylistScan scanPlaylistPaths(const QStringList& paths, bool recursive,
                               const std::function<bool()>& cancelled)
{
    PlaylistScan result;
    for (const auto& path : paths) {
        if (cancelled()) return {};
        const QFileInfo info(path);
        QVector<FoundClip> clips;
        if (info.isDir()) {
            clips = scanFolder(path, recursive, cancelled);
            const auto root = QDir::cleanPath(info.absoluteFilePath());
            for (auto& clip : clips) clip.playlistFolder = root;
        } else if (info.isFile() && media::isSupportedMediaPath(path)) {
            FoundClip clip;
            clip.path = info.absoluteFilePath();
            clips.append(clip);
        }
        for (const auto& clip : clips) {
            if (!clip.sequence) continue;
            if (++result.sequenceCount == 1) result.example = clip.displayName;
        }
        result.roots.append(std::move(clips));
    }
    return result;
}

PlaylistImportResult checkPlaylistClips(const PlaylistScan& scan, bool asStills,
    const media::ImageSourceOptions& imageOptions, QSet<QString> existing,
    const std::function<bool()>& cancelled, const std::function<void(int, int)>& progress)
{
    PlaylistImportResult result;
    QVector<FoundClip> candidates;
    QSet<QString> members;
    for (const auto& root : scan.roots) {
        if (cancelled()) return {};
        const auto start = candidates.size();
        for (const auto& clip : root) {
            if (!clip.sequence || !asStills) {
                candidates.append(clip);
                for (const auto& path : clip.sequenceFiles) members.insert(playlistPathKey(path));
            } else {
                for (const auto& path : clip.sequenceFiles) {
                    FoundClip still;
                    still.path = path;
                    still.playlistFolder = clip.playlistFolder;
                    candidates.append(std::move(still));
                }
            }
        }
        if (asStills)
            std::sort(candidates.begin() + start, candidates.end(), [](const auto& a, const auto& b) {
                return naturalLess(a.path, b.path);
            });
    }

    int done = 0;
    for (const auto& clip : candidates) {
        if (cancelled()) return {};
        progress(done++, int(candidates.size()));
        const QString key = playlistPathKey(clip.path);
        if (existing.contains(key) || members.contains(key)) {
            ++result.duplicates;
            continue;
        }
        existing.insert(key);
        auto source = std::make_shared<media::MediaSource>(clip.path);
        if (media::isStillImagePath(clip.path)) {
            auto options = imageOptions;
            options.sequenceFirst = clip.sequenceFirst;
            options.sequenceLast = clip.sequenceLast;
            source->setImageOptions(options);
        }
        // A known suffix can still be audio-only, empty or unreadable. Prove
        // we can obtain a picture before exposing a new card to playback.
        media::MediaDecoder decoder;
        media::VideoFrame first;
        QString error;
        if (!decoder.open(clip.path, &error, source->imageOptions())
            || !decoder.metadata().isValid() || cancelled()
            || !decoder.frameAtIndex(0, first, &error, cancelled) || !first.isValid()) {
            ++result.unreadable;
            continue;
        }
        source->setMetadata(decoder.metadata());
        if (!clip.playlistFolder.isEmpty()) result.folders.insert(source->filePath(), clip.playlistFolder);
        result.sources.append(std::move(source));
    }
    return result;
}

} // namespace atk::review
