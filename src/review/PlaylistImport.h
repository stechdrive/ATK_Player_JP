#pragma once

#include "media/MediaSource.h"
#include "review/FolderScanner.h"

#include <QSet>

#include <memory>

namespace atk::review {

/// One list per drop URL. Grouping by root keeps the order of multiple
/// folders, including when the user expands sequences to individual stills.
struct PlaylistScan {
    QVector<QVector<FoundClip>> roots;
    int sequenceCount = 0;
    QString example;
};

struct PlaylistImportResult {
    QVector<std::shared_ptr<media::MediaSource>> sources;
    int duplicates = 0;
    int unreadable = 0;
};

QString playlistPathKey(const QString& path);

/// Worker-thread operations. No project or widgets cross this boundary.
PlaylistScan scanPlaylistPaths(const QStringList& paths, bool recursive,
                               const std::function<bool()>& cancelled);
PlaylistImportResult checkPlaylistClips(const PlaylistScan& scan, bool asStills,
    const media::ImageSourceOptions& imageOptions, QSet<QString> existing,
    const std::function<bool()>& cancelled, const std::function<void(int, int)>& progress);

} // namespace atk::review
