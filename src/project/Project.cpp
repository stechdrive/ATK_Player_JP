#include "project/Project.h"

#include "core/Logging.h"
#include "project/MediaRelink.h"
#include "review/SequenceImport.h"

#include <QDir>

#include <utility>
#include <algorithm>

namespace atk::project {

Project::Project(QObject* parent)
    : QObject(parent)
    , m_name(QStringLiteral("Untitled"))
{
}

Project::~Project() = default;

void Project::setName(const QString& name)
{
    if (m_name == name) {
        return;
    }
    m_name = name;
    emit nameChanged(m_name);
    setModified(true);
}

void Project::setFilePath(const QString& path)
{
    m_filePath = path;
}

void Project::setExportFolder(const QString& folder)
{
    const QString cleaned = folder.isEmpty() ? QString() : QDir::cleanPath(folder);
    if (m_exportFolder == cleaned) return;
    m_exportFolder = cleaned;
    setModified(true);
}

void Project::setExportBurnIns(const std::optional<exporter::ExportBurnIns>& burnIns)
{
    if (m_exportBurnIns == burnIns) return;
    m_exportBurnIns = burnIns;
    setModified(true);
}

namespace {
/// Trimmed, without blanks or repeats (compared ignoring case), in order.
QStringList cleanedCategories(const QStringList& categories)
{
    QStringList cleaned;
    for (const QString& name : categories) {
        const QString trimmed = name.trimmed();
        if (!trimmed.isEmpty() && !cleaned.contains(trimmed, Qt::CaseInsensitive)) cleaned.append(trimmed);
    }
    return cleaned;
}
} // namespace

void Project::setCategories(const QStringList& categories)
{
    const QStringList cleaned = cleanedCategories(categories);
    bool clipsChanged = false;
    for (SourceEntry& entry : m_entries) {
        if (!entry.category.isEmpty() && !cleaned.contains(entry.category)) {
            entry.category.clear();
            clipsChanged = true;
        }
    }
    if (cleaned == m_categories && !clipsChanged) return;
    m_categories = cleaned;
    emit entriesChanged();
    setModified(true);
}

bool Project::setClipCategory(const QUuid& id, const QString& category)
{
    const int index = indexForId(id);
    QString name = category.trimmed();
    // The spelling already in the list wins over a different case.
    for (const QString& existing : std::as_const(m_categories))
        if (existing.compare(name, Qt::CaseInsensitive) == 0) name = existing;
    if (index < 0 || m_entries[index].category == name) return false;
    if (!name.isEmpty() && !m_categories.contains(name)) m_categories.append(name);
    m_entries[index].category = name;
    emit entriesChanged();
    setModified(true);
    return true;
}

bool Project::reorder(const QVector<QUuid>& order)
{
    if (order.size() != m_entries.size()) return false;
    QVector<SourceEntry> reordered;
    reordered.reserve(m_entries.size());
    for (const QUuid& id : order) {
        const int index = indexForId(id);
        if (index < 0 || std::any_of(reordered.cbegin(), reordered.cend(),
                                     [&id](const SourceEntry& entry) { return entry.id == id; }))
            return false;
        reordered.append(m_entries.at(index));
    }
    bool same = true;
    for (int i = 0; i < m_entries.size() && same; ++i) same = m_entries.at(i).id == reordered.at(i).id;
    if (same) return true;
    const QUuid activeId = currentSourceId();
    const QUuid compareAId = isValidIndex(m_compareA) ? m_entries.at(m_compareA).id : QUuid{};
    const QUuid compareBId = isValidIndex(m_compareB) ? m_entries.at(m_compareB).id : QUuid{};
    m_entries = std::move(reordered);
    m_activeIndex = indexForId(activeId);
    m_compareA = indexForId(compareAId);
    m_compareB = indexForId(compareBId);
    emit entriesChanged();
    emit activeIndexChanged(m_activeIndex);
    emit compareAssignmentChanged();
    setModified(true);
    return true;
}

void Project::setSequence(std::optional<timeline::ReviewSequence> sequence)
{
    m_sequence = std::move(sequence);
    if (playingSequence()) setActiveIndex(-1);
    markSequenceModified();
}

void Project::markSequenceModified()
{
    m_sequenceModified = true;
    setModified(true);
}

timeline::ReviewSequence::Result Project::applySequenceRoll(const review::SequenceImport& roll)
{
    if (!m_sequence) return {};
    QVector<timeline::SequenceTake> takes;
    const int first = int(m_entries.size());
    bool changed = false;
    for (auto& entry : m_entries) {
        if (!roll.overwritten.contains(entry.id)) continue;
        entry.probeToken = 0;
        entry.reviewOffline = entry.missing = true;
        entry.availability = SourceAvailability::Missing;
        changed = true;
    }
    for (const auto& file : roll.files) {
        auto take = file.take;
        if (!take.id.isNull()) {
            const int i = indexForId(take.id);
            if (i < 0 || !m_entries.at(i).canOpen()
                || m_entries.at(i).source->filePath() != file.path) continue;
            if (m_entries.at(i).playlistFolder.isEmpty() && !file.playlistFolder.isEmpty()) {
                m_entries[i].playlistFolder = file.playlistFolder;
                changed = true;
            }
        } else {
            SourceEntry entry;
            entry.displayName = take.name;
            entry.source = std::make_shared<media::MediaSource>(file.path);
            entry.source->setMetadata(file.metadata);
            entry.availability = SourceAvailability::Ready;
            entry.playlistFolder = file.playlistFolder;
            take.id = entry.id;
            m_entries.append(std::move(entry));
            changed = true;
        }
        takes.append(take);
    }
    const auto result = m_sequence->addRoll(takes);
    if (changed) publishNewSources(first);
    if (changed || !takes.isEmpty()) markSequenceModified();
    return result;
}

void Project::setModified(bool modified)
{
    // Not modified means "matches its file": remember that content.
    if (!modified) {
        m_sequenceModified = false;
        m_savedContent = reviewContent();
        m_savedExportFolder = m_exportFolder;
        m_savedExportBurnIns = m_exportBurnIns;
        m_savedCategories = m_categories;
        m_savedLockedAuthors = m_lockedAuthors;
    }
    if (m_modified == modified) {
        return;
    }
    m_modified = modified;
    emit modifiedChanged(m_modified);
}

QVector<Project::ReviewContent> Project::reviewContent() const
{
    QVector<ReviewContent> content;
    content.reserve(m_entries.size());
    for (const SourceEntry& entry : m_entries)
        content.append({entry.source ? entry.source->filePath() : entry.storedPath, entry.bookmarks,
                        entry.footageMarkers, entry.annotations, entry.frameOffset, entry.category, entry.playlistFolder,
                        entry.source ? entry.source->imageOptions().sequenceReference : -1, entry.leaderFrames,
                        entry.reviewOffline});
    return content;
}

bool Project::needsSavePrompt() const
{
    // Only ask when there is something of the user's to lose. Watching,
    // scrubbing or zooming the timeline never counts.
    if (!m_modified) return false;
    if (m_sequenceModified) return true;
    const QVector<ReviewContent> now = reviewContent();
    if (!m_filePath.isEmpty()) // differs from the file
        return now != m_savedContent || m_exportFolder != m_savedExportFolder
            || m_exportBurnIns != m_savedExportBurnIns || m_categories != m_savedCategories
            || m_lockedAuthors != m_savedLockedAuthors;
    if (now.size() > 1) return true; // a playlist
    return std::any_of(now.cbegin(), now.cend(), [](const ReviewContent& entry) {
        return !entry.bookmarks.isEmpty() || !entry.footageMarkers.isEmpty()
            || !entry.annotations.isEmpty() || entry.frameOffset != 0 || entry.leaderFrames.has_value()
            || entry.reviewOffline;
    });
}

bool Project::isValidIndex(int index) const
{
    return index >= 0 && index < m_entries.size();
}

int Project::addSource(std::shared_ptr<media::MediaSource> source)
{
    return addSources({std::move(source)});
}

int Project::addSources(const QVector<std::shared_ptr<media::MediaSource>>& sources,
                        const QHash<QString, QString>& folders)
{
    const int index = int(m_entries.size());
    for (const auto& source : sources) {
        if (!source) continue;
        SourceEntry entry;
        entry.displayName = source->displayName();
        entry.playlistFolder = folders.value(source->filePath());
        entry.source = source;
        if (source->isProbed()) entry.availability = SourceAvailability::Ready;
        m_entries.push_back(std::move(entry));
    }
    if (m_entries.size() == index) return -1;
    const int count = int(m_entries.size()) - index;
    const int first = publishNewSources(index);
    qCInfo(log::project) << "Added" << count << "sources starting at playlist index" << first;
    setModified(true);

    if (m_activeIndex < 0 && !playingSequence()) setActiveIndex(first);
    return first;
}

int Project::publishNewSources(int first)
{
    // Importing a folder again adds its new clips to that folder's last
    // run. Preserve any manual ordering of the existing clips.
    const int tail = first + 1; // After additions to the last existing folder.
    QHash<QString, int> positions;
    for (int row = first; row < m_entries.size(); ++row) {
        const auto& folder = m_entries.at(row).playlistFolder;
        if (!folder.isEmpty()) positions.insert(folder, tail);
    }
    for (int row = 0; !positions.isEmpty() && row < first; ++row) {
        auto it = positions.find(m_entries.at(row).playlistFolder);
        if (it != positions.end()) it.value() = row + 1;
    }
    int inserted = tail;
    QHash<int, QVector<int>> batches;
    for (int row = first; !positions.isEmpty() && row < m_entries.size(); ++row) {
        const int at = positions.value(m_entries.at(row).playlistFolder, tail);
        inserted = std::min(inserted, at);
        batches[at].append(row);
    }
    if (inserted == tail) {
        emit entriesChanged();
        return first;
    }

    const auto active = currentSourceId();
    const auto a = isValidIndex(m_compareA) ? m_entries.at(m_compareA).id : QUuid{};
    const auto b = isValidIndex(m_compareB) ? m_entries.at(m_compareB).id : QUuid{};
    QVector<SourceEntry> ordered;
    ordered.reserve(m_entries.size());
    for (int row = 0; row <= tail; ++row) {
        for (int added : batches.value(row)) ordered.append(std::move(m_entries[added]));
        if (row < first) ordered.append(std::move(m_entries[row]));
    }
    m_entries = std::move(ordered);
    m_activeIndex = indexForId(active);
    m_compareA = indexForId(a);
    m_compareB = indexForId(b);
    emit entriesChanged();
    emit activeIndexChanged(m_activeIndex);
    emit compareAssignmentChanged();
    return inserted;
}

void Project::removeSourceAt(int index)
{
    if (isValidIndex(index)) removeSources({m_entries.at(index).id});
}

Project::RemovedSources Project::removeSources(const QSet<QUuid>& ids)
{
    RemovedSources removed;
    if (ids.isEmpty()) return removed;
    for (int i = 0; i < m_entries.size(); ++i)
        if (ids.contains(m_entries.at(i).id)) removed.rows.emplaceBack(i, m_entries.at(i));
    if (removed.rows.isEmpty()) return removed;
    const QUuid active = currentSourceId();
    const QUuid a = isValidIndex(m_compareA) ? m_entries.at(m_compareA).id : QUuid{};
    const QUuid b = isValidIndex(m_compareB) ? m_entries.at(m_compareB).id : QUuid{};
    m_entries.removeIf([&ids](const SourceEntry& entry) { return ids.contains(entry.id); });
    if (m_sequence) {
        removed.edit = m_sequence->editId;
        for (const auto& id : ids)
            if (m_sequence->takes.contains(id)) removed.takes.insert(id, m_sequence->takes.value(id));
        auto before = m_sequence->cuts;
        m_sequence->forget(ids);
        removed.changes = m_sequence->takeChanges(before);
        if (!removed.takes.isEmpty()) m_sequenceModified = true;
    }
    m_activeIndex = indexForId(active);
    m_compareA = indexForId(a);
    m_compareB = indexForId(b);

    emit entriesChanged();
    emit activeIndexChanged(m_activeIndex);
    emit compareAssignmentChanged();
    setModified(true);
    return removed;
}

bool Project::restoreSources(const RemovedSources& removed)
{
    if (removed.rows.isEmpty()) return false;
    const auto active = currentSourceId();
    const auto a = isValidIndex(m_compareA) ? m_entries.at(m_compareA).id : QUuid{};
    const auto b = isValidIndex(m_compareB) ? m_entries.at(m_compareB).id : QUuid{};
    QSet<QUuid> known;
    for (const auto& entry : std::as_const(m_entries)) known.insert(entry.id);
    for (const auto& row : removed.rows) {
        if (known.contains(row.second.id)) return false;
        known.insert(row.second.id);
    }
    QVector<SourceEntry> restored;
    restored.reserve(m_entries.size() + removed.rows.size());
    int next = 0;
    for (const auto& [at, entry] : removed.rows) {
        while (next < m_entries.size() && restored.size() < at)
            restored.append(std::move(m_entries[next++]));
        restored.append(entry);
        // Its old request may already have finished while the row was away.
        if (restored.last().availability == SourceAvailability::Probing) {
            restored.last().availability = SourceAvailability::Unknown;
            restored.last().probeToken = 0;
        }
    }
    while (next < m_entries.size()) restored.append(std::move(m_entries[next++]));
    m_entries = std::move(restored);
    m_activeIndex = indexForId(active);
    m_compareA = indexForId(a);
    m_compareB = indexForId(b);
    if (m_sequence && m_sequence->editId == removed.edit && !removed.takes.isEmpty()) {
        m_sequence->takes.insert(removed.takes);
        m_sequence->replayTakes(removed.changes, false);
        m_sequenceModified = true;
    }
    emit entriesChanged();
    emit activeIndexChanged(m_activeIndex);
    emit compareAssignmentChanged();
    setModified(true);
    return true;
}

void Project::moveSource(int fromIndex, int toIndex)
{
    if (!isValidIndex(fromIndex) || !isValidIndex(toIndex) || fromIndex == toIndex) {
        return;
    }
    const QUuid activeId = currentSourceId();
    m_entries.move(fromIndex, toIndex);
    m_activeIndex = indexForId(activeId);
    emit entriesChanged();
    emit activeIndexChanged(m_activeIndex);
    setModified(true);
}

QUuid Project::currentSourceId() const
{
    return isValidIndex(m_activeIndex) ? m_entries.at(m_activeIndex).id : QUuid{};
}

int Project::indexForId(const QUuid& id) const
{
    if (id.isNull()) return -1;
    for (int i = 0; i < m_entries.size(); ++i)
        if (m_entries.at(i).id == id) return i;
    return -1;
}

void Project::replace(QString name, QString filePath, QVector<SourceEntry> entries,
                      const QUuid& currentSourceId, QString exportFolder,
                      std::optional<exporter::ExportBurnIns> exportBurnIns, QStringList categories,
                      QSet<QString> lockedAuthors)
{
    m_name = std::move(name);
    m_filePath = std::move(filePath);
    m_exportFolder = exportFolder.isEmpty() ? QString() : QDir::cleanPath(exportFolder);
    m_exportBurnIns = std::move(exportBurnIns);
    m_categories = cleanedCategories(categories);
    m_lockedAuthors = std::move(lockedAuthors);
    m_sequence.reset();
    m_entries = std::move(entries);
    // A clip's category is always one of the list's.
    for (SourceEntry& entry : m_entries) {
        if (entry.category.isEmpty()) continue;
        bool known = false;
        for (const QString& existing : std::as_const(m_categories)) {
            if (existing.compare(entry.category, Qt::CaseInsensitive) == 0) {
                entry.category = existing;
                known = true;
                break;
            }
        }
        if (!known) m_categories.append(entry.category);
    }
    m_activeIndex = indexForId(currentSourceId);
    if (m_activeIndex < 0 && !m_entries.isEmpty()) m_activeIndex = 0;
    m_compareA = -1;
    m_compareB = -1;
    emit nameChanged(m_name);
    emit authorLocksChanged();
    emit entriesChanged();
    emit activeIndexChanged(m_activeIndex);
    emit compareAssignmentChanged();
    setModified(false);
}

QString clipStatusKey(ClipStatus status)
{
    switch (status) {
    case ClipStatus::NotReviewed: return QStringLiteral("notReviewed");
    case ClipStatus::InReview: return QStringLiteral("inReview");
    case ClipStatus::NeedsChanges: return QStringLiteral("needsChanges");
    case ClipStatus::Approved: return QStringLiteral("approved");
    }
    return QStringLiteral("notReviewed");
}

ClipStatus clipStatusFromKey(const QString& key)
{
    for (ClipStatus status : {ClipStatus::InReview, ClipStatus::NeedsChanges, ClipStatus::Approved})
        if (key == clipStatusKey(status)) return status;
    return ClipStatus::NotReviewed;
}

bool Project::setDisplayName(const QUuid& id, const QString& name)
{
    const int index = indexForId(id);
    if (index < 0 || name.trimmed().isEmpty() || m_entries[index].displayName == name) return false;
    m_entries[index].displayName = name;
    emit entriesChanged();
    setModified(true);
    return true;
}

void Project::updateMediaLocation(const QString& path, const QByteArray& identity, const QString& destination)
{
    if (identity.isEmpty() || path == destination) return;
    bool changed = false;
    for (auto& entry : m_entries) {
        if (!entry.source || entry.reviewOffline || entry.source->filePath() != path
            || entry.source->metadata().fileIdentity != identity) continue;
        entry.probeToken = 0;
        entry.availabilityError.clear();
        entry.missing = entry.reviewOffline = destination.isEmpty();
        entry.availability = entry.missing ? SourceAvailability::Missing : SourceAvailability::Ready;
        if (!entry.missing) {
            const bool autoName = entry.displayName.isEmpty() || entry.displayName == entry.source->displayName();
            entry.source = std::make_shared<media::MediaSource>(*entry.source);
            entry.source->relocate(destination);
            if (autoName) entry.displayName = entry.source->displayName();
            entry.storedPath.clear();
        }
        changed = true;
    }
    if (!changed) return;
    setModified(true);
    emit entriesChanged();
}

bool Project::setClipStatus(const QUuid& id, ClipStatus status)
{
    const int index = indexForId(id);
    if (index < 0 || m_entries[index].status == status) return false;
    m_entries[index].status = status;
    emit clipStatusChanged(id);
    setModified(true);
    return true;
}

bool Project::changeFootageMarker(const QUuid& id, const std::optional<timeline::FootageMarker>& before,
                                  const std::optional<timeline::FootageMarker>& after)
{
    const int index = indexForId(id);
    if (index < 0 || !m_entries[index].footageMarkers.change(before, after)) return false;
    setModified(true);
    emit footageMarkersChanged(id);
    return true;
}

bool Project::replaceFootageMarkers(const QUuid& id, const timeline::FootageMarkers& before,
                                    const timeline::FootageMarkers& after)
{
    const int index = indexForId(id);
    if (index < 0 || before == after || m_entries[index].footageMarkers != before) return false;
    m_entries[index].footageMarkers = after;
    setModified(true);
    emit footageMarkersChanged(id);
    return true;
}

bool Project::replaceClipLeaders(const ClipLeaders& before, const ClipLeaders& after)
{
    if (before.size() != after.size() || before == after) return false;
    // Validate the entire edit before mutating any clip, including on undo.
    qsizetype found = 0;
    for (const auto& entry : std::as_const(m_entries)) {
        const auto change = after.constFind(entry.id);
        if (change == after.cend()) continue;
        if (!before.contains(entry.id) || before.value(entry.id) != entry.leaderFrames
            || change.value().value_or(0) < 0) return false;
        ++found;
    }
    if (found != after.size()) return false;
    for (auto& entry : m_entries) {
        const auto change = after.constFind(entry.id);
        if (change != after.cend()) entry.leaderFrames = change.value();
    }
    setModified(true);
    emit entriesChanged();
    return true;
}

bool Project::collectAnnotationImages(annotation::AnnotationImages& images) const
{
    for (const auto& entry : m_entries)
        for (const auto& frame : entry.annotations.frames())
            for (const auto& item : frame.items)
                if (item.tool == annotation::AnnotationTool::Image
                    && (!annotation::isValidItem(item) || !images.add(item.image))) return false;
    return true;
}

void Project::setLockedAuthors(const QSet<QString>& names)
{
    if (m_lockedAuthors == names) return;
    m_lockedAuthors = names;
    setModified(true);
    emit authorLocksChanged();
}

qsizetype NoteAuthorTargets::drawingCount() const
{
    qsizetype count = 0;
    for (const auto& drawings : drawingsByClip) count += drawings.size();
    return count;
}

qsizetype NoteAuthorTargets::count() const
{
    qsizetype count = 0;
    for (const auto& notes : notesByClip) count += notes.size();
    return count;
}

QMap<QString, NoteAuthorTargets> Project::noteAuthors(bool includeDrawings) const
{
    QMap<QString, NoteAuthorTargets> authors;
    for (const auto& entry : m_entries) {
        for (const auto& frame : entry.annotations.frames()) {
            for (const auto& note : frame.notes)
                authors[note.author].notesByClip[entry.id].insert(note.id, note.createdMsUtc);
            if (includeDrawings)
                for (const auto& item : frame.items)
                    authors[item.author].drawingsByClip[entry.id].insert(item.id, item.reviewId);
        }
    }
    return authors;
}

bool Project::changeNoteAuthors(const NoteAuthorTargets& targets, const QString& from, const QString& to)
{
    if (from == to || to.size() > annotation::AnnotationLimits::kMaxAuthorLength) return false;
    QVector<QUuid> changed;
    for (auto& entry : m_entries) {
        const auto clip = targets.notesByClip.constFind(entry.id);
        const auto drawings = targets.drawingsByClip.constFind(entry.id);
        if (clip == targets.notesByClip.cend() && drawings == targets.drawingsByClip.cend()) continue;
        auto updated = entry.annotations;
        bool touched = false;
        for (const auto& frame : entry.annotations.frames()) {
            auto next = frame;
            bool changedFrame = false;
            for (qsizetype i = 0; drawings != targets.drawingsByClip.cend() && i < frame.items.size(); ++i) {
                const auto& item = frame.items.at(i);
                const auto match = drawings->constFind(item.id);
                if (match == drawings->cend() || *match != item.reviewId || item.author != from) continue;
                next.items[i].author = to;
                changedFrame = true;
            }
            for (qsizetype i = 0; clip != targets.notesByClip.cend() && i < frame.notes.size(); ++i) {
                const auto& note = frame.notes.at(i);
                const auto match = clip->constFind(note.id);
                if (match == clip->cend() || *match != note.createdMsUtc || note.author != from) continue;
                next.notes[i].author = to;
                changedFrame = true;
            }
            if (!changedFrame) continue;
            updated.setFrame(std::move(next));
            touched = true;
        }
        if (!touched) continue;
        entry.annotations = std::move(updated);
        changed.append(entry.id);
    }
    if (changed.isEmpty()) return false;
    setModified(true);
    for (const auto& id : std::as_const(changed)) emit annotationsChanged(id);
    return true;
}

bool Project::setAnnotations(const QUuid& id, annotation::SourceAnnotations annotations)
{
    const int index = indexForId(id);
    if (index < 0) return false;
    m_entries[index].annotations = std::move(annotations);
    emit annotationsChanged(id);
    setModified(true);
    return true;
}

bool Project::relinkSequenceTake(const QUuid& id, const media::MediaMetadata& file)
{
    if (!m_sequence || !m_sequence->takes.contains(id)) return true;
    auto& take = m_sequence->takes[id];
    // A relink restores the same take. A different delivery must enter
    // through the roll importer with its own id, history and drawings.
    if (!file.hasVideo || file.isStillImage || file.isImageSequence
        || file.variableTimingHint != take.variableRate || !file.frameRate.isValid()
        || qint64(file.frameRate.numerator) * take.rate.denominator
            != qint64(file.frameRate.denominator) * take.rate.numerator
        || (file.hasExactFrameCount() && file.frameCount != take.frames)
        || (take.stamp.bytes >= 0 && take.stamp.bytes != file.movieStamp.bytes)
        || (!take.stamp.fingerprint.isEmpty() && take.stamp.fingerprint != file.movieStamp.fingerprint))
        return false;
    take.stamp = file.movieStamp;
    m_sequenceModified = true;
    return true;
}

bool Project::relinkSource(const QUuid& id, std::shared_ptr<media::MediaSource> source,
                           int64_t replacementFrameCount)
{
    const int index = indexForId(id);
    if (index < 0 || !source || replacementFrameCount <= 0
        || !relinkSequenceTake(id, source->metadata())) return false;
    SourceEntry& entry = m_entries[index];
    // The hold and rate are review state, like the bookmarks: a still relinked
    // to a re-rendered still keeps the extent its bookmarks were made against,
    // and a relinked sequence keeps its rate (its range is the replacement's).
    if (entry.source && entry.source->isStillImage() && source->isStillImage()) {
        source->setImageOptions(entry.source->imageOptions());
    } else if (entry.source && entry.source->isImageSequence() && source->isImageSequence()) {
        media::ImageSourceOptions options = source->imageOptions();
        options.frameRate = entry.source->imageOptions().frameRate;
        source->setImageOptions(options);
    }
    entry.source = std::move(source);
    entry.probeToken = 0;
    entry.storedPath.clear();
    entry.displayName = entry.source->displayName();
    entry.missing = false;
    entry.reviewOffline = false;
    entry.availability = entry.source->metadata().isValid()
        ? SourceAvailability::Ready : SourceAvailability::Unknown;
    entry.availabilityError.clear();
    const int64_t last = replacementFrameCount - 1;
    QVector<timeline::Bookmark> retained;
    for (timeline::Bookmark bookmark : entry.bookmarks) {
        if (bookmark.frame > last) continue;
        if (bookmark.endFrame > last) bookmark.endFrame = last;
        if (bookmark.type == timeline::BookmarkType::Range && bookmark.endFrame == bookmark.frame)
            bookmark.type = timeline::BookmarkType::Point;
        retained.append(std::move(bookmark));
    }
    entry.bookmarks = std::move(retained);
    entry.footageMarkers.trimTo(last);
    entry.annotations.trimTo(last);
    if (entry.playbackRange.enabled) {
        entry.playbackRange.startFrame = std::min(entry.playbackRange.startFrame, last);
        entry.playbackRange.endFrame = std::clamp(entry.playbackRange.endFrame,
                                                   entry.playbackRange.startFrame, last);
    }
    emit entriesChanged();
    setModified(true);
    return true;
}

QSet<QUuid> Project::recoverMissingMedia(const QVector<RelinkTarget>& targets)
{
    QHash<QUuid, qsizetype> positions;
    for (qsizetype i = 0; i < m_entries.size(); ++i) positions.insert(m_entries.at(i).id, i);
    QSet<QUuid> applied;
    for (const auto& target : targets) {
        const qsizetype index = positions.value(target.id, -1);
        if (index < 0 || !target.wasMissing || !target.stillAppliesTo(m_entries.at(index))
            || !target.metadata.isValid() || target.metadata.effectiveFrameCount() <= 0
            || target.path.isEmpty() || target.metadata.filePath != target.path
            || !relinkSequenceTake(target.id, target.metadata)) {
            if (applied.isEmpty()) return {};
            continue;
        }
        SourceEntry& entry = m_entries[index];
        // Recovery is not a trim operation. Keep all review state, including
        // notes, drawings, custom names, offsets and the original stable id.
        const bool autoName = entry.displayName.isEmpty() || entry.displayName == entry.source->displayName();
        entry.source = std::make_shared<media::MediaSource>(target.path);
        entry.source->setImageOptions(target.options);
        entry.source->setMetadata(target.metadata);
        entry.source->setFrameOffset(entry.frameOffset);
        if (autoName) entry.displayName = entry.source->displayName();
        entry.storedPath.clear();
        entry.probeToken = 0;
        entry.missing = false;
        entry.reviewOffline = false;
        entry.availability = SourceAvailability::Ready;
        entry.availabilityError.clear();
        applied.insert(target.id);
    }
    if (!applied.isEmpty()) {
        emit entriesChanged();
        setModified(true);
    }
    return applied;
}

bool Project::beginProbe(const QUuid& id, const QString& path, quint64 token)
{
    const int index = indexForId(id);
    if (index < 0 || !m_entries[index].source || m_entries[index].source->filePath() != path) return false;
    auto& entry = m_entries[index];
    entry.probeToken = token; entry.availability = SourceAvailability::Probing;
    entry.availabilityError.clear(); emit entriesChanged(); return true;
}

bool Project::applyProbeResult(const QUuid& id, const QString& path, quint64 token,
                               const media::MediaMetadata& metadata, const QString& error,
                               bool missing)
{
    const int index = indexForId(id);
    if (index < 0) return false;
    auto& entry = m_entries[index];
    if (!entry.source || entry.source->filePath() != path || entry.probeToken != token
        || entry.reviewOffline) return false;
    if (m_sequence && metadata.isValid()) {
        const auto take = m_sequence->takes.constFind(id);
        if (take != m_sequence->takes.cend() && !take->stamp.matches(metadata.movieStamp)) {
            entry.missing = entry.reviewOffline = true;
            entry.availability = SourceAvailability::Missing;
            emit entriesChanged();
            return false;
        }
    }
    entry.missing = missing;
    entry.availabilityError = error;
    if (missing) entry.availability = SourceAvailability::Missing;
    else if (!error.isEmpty() || !metadata.isValid()) entry.availability = SourceAvailability::Error;
    else { entry.availability = SourceAvailability::Ready; entry.source->setMetadata(metadata); }
    emit entriesChanged();
    return true;
}

void Project::clear()
{
    // A clip opened on its own starts from the default export choices, not
    // the ones of the review it replaces.
    m_exportFolder.clear();
    m_exportBurnIns.reset();
    m_categories.clear();
    m_lockedAuthors.clear();
    emit authorLocksChanged();
    if (m_entries.isEmpty() && m_activeIndex < 0 && !m_sequence) {
        return;
    }
    m_sequence.reset();
    m_entries.clear();
    m_activeIndex = -1;
    m_compareA = -1;
    m_compareB = -1;
    emit entriesChanged();
    emit activeIndexChanged(m_activeIndex);
    emit compareAssignmentChanged();
    setModified(true);
}

void Project::setActiveIndex(int index)
{
    const int clamped = isValidIndex(index) ? index : -1;
    if (m_activeIndex == clamped) {
        return;
    }
    m_activeIndex = clamped;
    emit activeIndexChanged(m_activeIndex);
}

void Project::setCompareIndex(CompareSlot slot, int playlistIndex)
{
    const int clamped = isValidIndex(playlistIndex) ? playlistIndex : -1;
    switch (slot) {
    case CompareSlot::A:
        if (m_compareA == clamped) return;
        m_compareA = clamped;
        break;
    case CompareSlot::B:
        if (m_compareB == clamped) return;
        m_compareB = clamped;
        break;
    case CompareSlot::None:
        return;
    }
    emit compareAssignmentChanged();
    setModified(true);
}

} // namespace atk::project
