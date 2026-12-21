#include "project/MediaRelink.h"

#include "platform/PlatformInfo.h"
#include "project/Project.h"

#include <QDir>
#include <QFileInfo>

namespace atk::project {

namespace {

QString parentKey(const QString& path)
{
    // Lexical only. Resolving symlinks or asking for a canonical path would
    // contact the old share, which may no longer be mounted.
    return QDir::cleanPath(QFileInfo(path).absolutePath());
}

RelinkTarget targetFor(const SourceEntry& entry, const QString& path)
{
    RelinkTarget target;
    target.id = entry.id;
    target.originalPath = entry.source->filePath();
    target.options = target.originalOptions = entry.source->imageOptions();
    target.wasMissing = entry.isMissing();
    target.path = path;
    if (target.options.isSequence() && target.options.sequenceReference < 0)
        target.options.sequenceReference = target.options.sequenceFirst;
    return target;
}

} // namespace

bool RelinkTarget::stillAppliesTo(const SourceEntry& entry) const
{
    return entry.id == id && entry.source && entry.source->filePath() == originalPath
        && entry.source->imageOptions() == originalOptions && entry.isMissing() == wasMissing;
}

QVector<RelinkTarget> planRelink(const QVector<SourceEntry>& entries, int index,
                                 const QString& replacement, const media::ImageSourceOptions& defaults)
{
    if (index < 0 || index >= entries.size() || replacement.isEmpty()) return {};
    const SourceEntry& selected = entries.at(index);
    if (!selected.source) return {};
    const QFileInfo file(replacement);
    auto first = targetFor(selected, file.absoluteFilePath());
    if (selected.source->isImageSequence() && media::isStillImagePath(replacement)) {
        first.path = media::relinkSequencePattern(first.originalPath, first.path, first.options);
        if (first.path.isEmpty()) return {};
    } else if (!selected.source->isStillImage()) {
        first.options = defaults;
    }
    QVector<RelinkTarget> plan{first};
    if (!first.wasMissing) return plan;

    const QString originalParent = parentKey(first.originalPath);
    const QDir destination = file.absoluteDir();
    for (const SourceEntry& entry : entries) {
        if (entry.id == first.id || !entry.isMissing() || !entry.source) continue;
        const QString& path = entry.source->filePath();
        if (parentKey(path).compare(originalParent, platform::PlatformInfo::pathCaseSensitivity()) != 0) continue;
        const QString name = QFileInfo(path).fileName();
        if (name.isEmpty() || name == QStringLiteral(".") || name == QStringLiteral("..")) continue;
        plan.append(targetFor(entry, destination.filePath(name)));
    }
    return plan;
}

QVector<RelinkTarget> findRelinkMatches(const QVector<RelinkTarget>& plan,
                                       const std::function<bool(const QString&)>& isFile,
                                       const std::function<bool()>& canceled)
{
    if (plan.isEmpty()) return {};
    QVector<RelinkTarget> matches{plan.first()};
    QHash<QString, bool> checked;
    const auto exists = [&](const QString& path) {
        if (path.isEmpty()) return false;
        const auto found = checked.constFind(path);
        if (found != checked.cend()) return found.value();
        return checked.insert(path, isFile(path)).value();
    };
    for (qsizetype i = 1; i < plan.size(); ++i) {
        if (canceled && canceled()) return {};
        const auto& target = plan.at(i);
        if (!target.options.isSequence()) {
            if (exists(target.path)) matches.append(target);
            continue;
        }
        for (const int64_t frame : media::sequenceReferenceFrames(target.options)) {
            if (canceled && canceled()) return {};
            if (!exists(media::sequenceFramePath(target.path, frame))) continue;
            auto match = target;
            match.options.sequenceReference = frame;
            matches.append(std::move(match));
            break;
        }
    }
    return matches;
}

} // namespace atk::project
