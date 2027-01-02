#pragma once

#include "timeline/ReviewSequence.h"

#include <functional>

namespace atk::review {

struct SequenceFile {
    QUuid id;
    QString path;
    QByteArray identity;
};

struct SequenceCandidate {
    timeline::SequenceTake take;
    QString path;
    media::MediaMetadata metadata;
    QString playlistFolder;
};

struct SequenceImport {
    QVector<SequenceCandidate> files;
    QSet<QUuid> overwritten;
    QStringList duplicates;
    QStringList unreadable;
    QStringList unmatched;
};

/// Worker only. Examine the paths in this drop, never search other folders
/// for missing media. A null take id denotes a new playlist entry.
SequenceImport scanSequenceRoll(const timeline::ReviewSequence& edit,
    const QVector<SequenceFile>& playlist, const QStringList& paths, bool recursive,
    const std::function<bool()>& cancelled, const std::function<void(int, int)>& progress);

} // namespace atk::review
