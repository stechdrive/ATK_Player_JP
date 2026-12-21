#pragma once

#include "media/ImageSource.h"

#include <QUuid>
#include <QVector>

#include <functional>

namespace atk::project {

struct SourceEntry;

/// A value snapshot. Workers never dereference the live project or its sources.
struct RelinkTarget {
    QUuid id;
    QString originalPath;
    media::ImageSourceOptions originalOptions;
    bool wasMissing = false;
    QString path;
    media::ImageSourceOptions options;
    media::MediaMetadata metadata; // filled only after confirmation

    bool stillAppliesTo(const SourceEntry& entry) const;
};

/// The explicitly chosen row comes first. All other rows must be missing
/// and share its original parent. Pure path manipulation, no filesystem I/O.
QVector<RelinkTarget> planRelink(const QVector<SourceEntry>& entries, int index,
                                 const QString& replacement, const media::ImageSourceOptions& defaults);

/// The only I/O allowed during discovery is a file test on the exact new
/// addresses of the remaining rows. The user-selected first row is retained.
QVector<RelinkTarget> findRelinkMatches(const QVector<RelinkTarget>& plan,
                                       const std::function<bool(const QString&)>& isFile,
                                       const std::function<bool()>& canceled = {});

} // namespace atk::project
