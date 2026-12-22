#include "project/ReviewMerge.h"

#include "annotation/ReviewLayers.h"
#include "platform/PlatformInfo.h"

#include <QCoreApplication>
#include <QDataStream>
#include <QDir>
#include <QFileInfo>
#include <QIODevice>

#include <algorithm>
#include <type_traits>
#include <utility>

namespace atk::project {
namespace {

QString imageLimitError()
{
    return QCoreApplication::translate("ReviewMerge", "The combined reference images exceed the project limit.");
}

// Share identical embedded pictures across input files as well as within each file.
// Only decoded annotation assets are handled here. Never read referenced media.
bool poolImages(annotation::SourceAnnotations& annotations, annotation::AnnotationImages& images)
{
    auto pooled = annotations;
    for (const auto& frame : annotations.frames()) {
        auto copy = frame;
        bool changed = false;
        for (qsizetype i = 0; i < frame.items.size(); ++i) {
            const auto& image = frame.items[i].image;
            if (image.isNull()) continue;
            if (!images.add(image)) return false;
            copy.items[i].image = images.find(image.id());
            changed = true;
        }
        if (changed) pooled.setFrame(std::move(copy));
    }
    annotations = std::move(pooled);
    return true;
}

QString sourceName(const SourceEntry& entry)
{
    const auto path = entry.source ? entry.source->filePath() : entry.storedPath;
    return path.section(QLatin1Char('/'), -1).section(QLatin1Char('\\'), -1);
}

} // namespace

SerializerResult readReviewInputs(QVector<ReviewInput>& result, const QStringList& paths,
                                  const media::ImageSourceOptions& defaults, const std::function<bool()>& canceled)
{
    QVector<ReviewInput> files;
    annotation::AnnotationImages images;
    for (const auto& path : paths) {
        ReviewInput input;
        const auto read = ProjectSerializer::read(input.document, path, defaults, canceled,
                                                  ProjectSerializer::MediaAccess::ProjectOnly);
        if (canceled && canceled()) return SerializerResult::failure({});
        if (!read.ok) return SerializerResult::failure(QFileInfo(path).fileName() + QStringLiteral("\n") + read.errorMessage);
        for (auto& entry : input.document.entries) {
            if (canceled && canceled()) return SerializerResult::failure({});
            if (!poolImages(entry.annotations, images)) return SerializerResult::failure(imageLimitError());
        }
        files.append(std::move(input));
    }
    result = std::move(files);
    return SerializerResult::success();
}

void checkLocalReviewPaths(QVector<ReviewInput>& inputs, const std::function<bool()>& canceled)
{
    QHash<QString, bool> checked;
    for (auto& input : inputs) {
        for (auto& entry : input.document.entries) {
            if (canceled && canceled()) return;
            if (entry.reviewOffline || !entry.source || entry.source->isImageSequence()) continue;
            const QString path = entry.source->filePath();
            if (!checked.contains(path)) checked.insert(path, platform::PlatformInfo::isLocalReviewFile(path));
            if (checked.value(path)) {
                entry.missing = false;
                entry.availability = SourceAvailability::Unknown;
            }
        }
    }
}

QString reviewFileKey(const SourceEntry& entry, const ReviewMergeOptions& options)
{
    QString name = sourceName(entry);
    const auto dot = name.lastIndexOf(QLatin1Char('.'));
    if (options.ignoreExtension && dot > 0) name.truncate(dot);
    return options.caseSensitive ? name : name.toCaseFolded();
}

namespace {

using namespace annotation;

// A different edit kept alongside its original gets its own stable identity.
// The input here is the instruction alone, including the embedded image's
// existing reference ID. No filename or fingerprint of the video is used.
template<class T>
QUuid alternativeId(const T& entry, qint64 frame)
{
    QByteArray data;
    QDataStream out(&data, QIODevice::WriteOnly);
    out.setVersion(QDataStream::Qt_6_0);
    out << frame << entry.author << entry.text;
    if constexpr (std::is_same_v<T, FrameNote>) {
        out << entry.createdMsUtc << entry.resolved;
    } else {
        out << toolName(entry.tool) << entry.color.rgba() << entry.size << entry.opacity
            << entry.textureSeed << entry.brushId << entry.rotation << entry.image.id();
        for (const auto& p : entry.points) out << p.x << p.y << p.pressure << p.tiltX << p.tiltY;
    }
    return QUuid::createUuidV5(entry.reviewId, data);
}

struct Position {
    int64_t frame;
    qsizetype index;
    bool note;
};

struct Destination {
    SourceEntry entry;
    QHash<QUuid, Position> identities;
    quint64 lastId = 0;
    bool initialized = false;
    int addedIndex = -1;

    void index()
    {
        if (initialized) return;
        initialized = true;
        for (const auto& frame : entry.annotations.frames()) {
            const auto record = [&](const auto& list, bool note) {
                for (qsizetype i = 0; i < list.size(); ++i) {
                    const auto& item = list[i];
                    identities.insert(reviewIdentity(entry.id, item.id, item.reviewId), {frame.frame, i, note});
                    lastId = std::max(lastId, item.id);
                }
            };
            record(frame.items, false);
            record(frame.notes, true);
        }
    }
};

template<class T>
bool identical(const Position& pos, const FrameAnnotation& target, const T& value)
{
    if (pos.frame != target.frame || pos.note != std::is_same_v<T, FrameNote>) return false;
    const auto& stored = target;
    T previous;
    if constexpr (std::is_same_v<T, FrameNote>) previous = stored.notes[pos.index];
    else previous = stored.items[pos.index];
    previous.id = value.id;
    previous.reviewId = value.reviewId;
    return previous == value;
}

struct MergeContext {
    ReviewMergePlan& plan;
    const ReviewMergeOptions& options;
    const QSet<QString>& known;
    AnnotationImages images;

    template<class T>
    void append(T value, const QUuid& clip, const QString& fallback, Destination& dest,
                FrameAnnotation& target, ReviewMergeRow& row)
    {
        constexpr bool note = std::is_same_v<T, FrameNote>;
        if (value.author.trimmed().isEmpty()) value.author = fallback;
        value.reviewId = reviewIdentity(clip, value.id, value.reviewId);
        auto found = dest.identities.constFind(value.reviewId);
        if (found != dest.identities.cend()) {
            if (identical(*found, target, value)) {
                ++row.duplicates;
                return;
            }
            const auto original = found->frame;
            // A previously accepted alternate edit may itself have been edited.
            // Follow its lineage without ever replacing the existing version.
            do {
                value.reviewId = alternativeId(value, target.frame);
                found = dest.identities.constFind(value.reviewId);
                if (found != dest.identities.cend() && identical(*found, target, value)) {
                    ++row.duplicates;
                    return;
                }
            } while (found != dest.identities.cend());
            ++row.conflicts;
            const auto choice = options.conflicts.value(row.position, ReviewConflict::Ask);
            if (choice == ReviewConflict::Ask) row.needsChoice = true;
            if (row.differences.size() < 12) {
                const auto label = note ? QCoreApplication::translate("ReviewMerge", "Comment")
                                        : QCoreApplication::translate("ReviewMerge", "Drawing");
                row.differences.append(QCoreApplication::translate("ReviewMerge", "%1 · frame %2 → %3 · %4 %5")
                    .arg(label).arg(original + 1).arg(target.frame + 1).arg(value.author, value.text.simplified().left(64)));
            }
            if (choice != ReviewConflict::KeepBoth) return;
        }
        if (options.protectNewAuthors && !value.author.isEmpty() && value.author != options.postingAuthor
            && !known.contains(value.author)) plan.change.protect.insert(value.author);
        value.id = ++dest.lastId;
        const auto index = note ? target.notes.size() : target.items.size();
        dest.identities.insert(value.reviewId, {target.frame, index, note});
        if constexpr (note) {
            target.notes.append(std::move(value));
            ++row.comments;
        } else {
            if (!value.image.isNull()) {
                if (!images.add(value.image)) {
                    plan.error = imageLimitError();
                    return;
                }
                value.image = images.find(value.image.id());
            }
            target.items.append(std::move(value));
            ++row.drawings;
        }
    }

    void merge(const SourceEntry& source, const QString& fallback, Destination& dest, ReviewMergeRow& row)
    {
        dest.index();
        auto& annotations = dest.entry.annotations;
        for (const auto& frame : source.annotations.frames()) {
            auto target = annotations.frame(frame.frame);
            if (target.isEmpty()) target.mediaTimeUs = frame.mediaTimeUs;
            const int count = row.drawings + row.comments;
            for (const auto& item : frame.items) append(item, source.id, fallback, dest, target, row);
            for (const auto& note : frame.notes) append(note, source.id, fallback, dest, target, row);
            if (!plan.error.isEmpty()) return;
            if (count == row.drawings + row.comments) continue;
            if (target.items.size() > AnnotationLimits::kMaxItemsPerFrame
                || target.notes.size() > AnnotationLimits::kMaxNotesPerFrame
                || (!annotations.hasFrame(frame.frame) && annotations.frameCount() >= AnnotationLimits::kMaxAnnotatedFrames)
                || dest.lastId > (quint64(1) << 53)) {
                plan.error = QCoreApplication::translate("ReviewMerge", "Too many instructions on %1, frame %2.")
                    .arg(sourceName(source)).arg(frame.frame + 1);
                return;
            }
            annotations.setFrame(std::move(target));
        }
    }
};

} // namespace

ReviewMergePlan planReviewMerge(const QVector<SourceEntry>& current, const QSet<QString>& locks,
                                const QStringList& categories, const QVector<ReviewInput>& inputs,
                                const ReviewMergeOptions& options)
{
    ReviewMergePlan plan;
    QSet<QString> known = locks;
    MergeContext context{plan, options, known, {}};
    QMap<int, Destination> destinations;
    QHash<QString, QVector<int>> matching;
    annotation::AuthorCounts authors;
    QStringList knownCategories = categories;
    const auto registerSlot = [&](int slot, const SourceEntry& entry) {
        auto& target = destinations[slot];
        target.entry = entry;
        const QString name = entry.source ? entry.source->filePath() : entry.storedPath;
        plan.destinations.insert(slot, QDir::toNativeSeparators(name));
    };
    for (int i = 0; i < current.size(); ++i) {
        const auto& entry = current[i];
        registerSlot(i, entry);
        matching[reviewFileKey(entry, options)].append(i);
        annotation::countAuthors(authors, entry.annotations);
        for (const auto& frame : entry.annotations.frames()) {
            for (const auto& item : frame.items) {
                if (!item.image.isNull() && !context.images.add(item.image)) {
                    plan.error = imageLimitError();
                    return plan;
                }
            }
        }
    }
    for (auto it = authors.cbegin(); it != authors.cend(); ++it) known.insert(it.key());
    int position = 0;
    int added = 0;
    for (int file = 0; file < inputs.size(); ++file) {
        const auto& input = inputs[file];
        const QString fallback = input.anonymousAuthor.trimmed();
        if (fallback.size() > annotation::AnnotationLimits::kMaxAuthorLength) {
            plan.error = QCoreApplication::translate("ReviewMerge", "The reviewer name is too long.");
            return plan;
        }
        // Preserve separate same-name clips within a playlist. Subsequent input
        // files must choose between them, just as for the initial playlist.
        QVector<int> newSlots;
        bool used = false;
        for (int i = 0; i < input.document.entries.size(); ++i, ++position) {
            const auto& source = input.document.entries[i];
            if (!source.source || (!options.includeEmpty && source.annotations.isEmpty())) continue;
            auto& row = plan.rows.emplaceBack();
            row.input = file;
            row.source = i;
            row.position = position;
            row.candidates = matching.value(reviewFileKey(source, options));
            const int choice = options.choices.value(position, -3);
            if (choice == ReviewMergeOptions::kSkip) {
                row.skipped = true;
                continue;
            }
            if (row.candidates.contains(choice)) {
                row.destination = choice;
            } else if (choice == ReviewMergeOptions::kAdd || row.candidates.isEmpty()) {
                row.destination = int(current.size()) + position;
                row.add = true;
                newSlots.append(row.destination);
                auto entry = source;
                entry.id = QUuid::createUuid();
                entry.source = std::make_shared<media::MediaSource>(*source.source);
                entry.source->setFrameOffset(entry.frameOffset);
                entry.reviewOffline = source.isMissing();
                entry.annotations.clear();
                entry.probeToken = 0;
                if (!entry.category.isEmpty()) {
                    const int index = knownCategories.indexOf(entry.category);
                    if (index < 0 && !knownCategories.contains(entry.category, Qt::CaseInsensitive)) {
                        plan.change.addedCategories.append(entry.category);
                        knownCategories.append(entry.category);
                    } else if (index < 0) {
                        for (const auto& name : std::as_const(knownCategories))
                            if (!name.compare(entry.category, Qt::CaseInsensitive)) entry.category = name;
                    }
                }
                registerSlot(row.destination, entry);
                destinations[row.destination].addedIndex = added++;
            } else if (row.candidates.size() == 1) {
                row.destination = row.candidates.first();
            } else {
                row.needsChoice = true;
                ++plan.pending;
                continue;
            }
            auto& dest = destinations[row.destination];
            if (dest.addedIndex >= 0 && dest.entry.reviewOffline && !source.isMissing()) {
                // Only a brand new offline row may borrow another input's
                // locally available reference. Existing links always win.
                dest.entry.source = std::make_shared<media::MediaSource>(*source.source);
                dest.entry.source->setFrameOffset(dest.entry.frameOffset);
                dest.entry.storedPath = source.storedPath;
                dest.entry.missing = false;
                dest.entry.reviewOffline = false;
                dest.entry.availability = SourceAvailability::Unknown;
                plan.destinations[row.destination] = QDir::toNativeSeparators(dest.entry.source->filePath());
            }
            context.merge(source, fallback, dest, row);
            if (!plan.error.isEmpty()) return plan;
            if (row.needsChoice) ++plan.pending;
            if (row.drawings > 0) used = true;
            if (!row.add && row.comments + row.drawings > 0) ++plan.merged;
            plan.conflicts += row.conflicts;
            plan.duplicates += row.duplicates;
        }
        for (int slot : std::as_const(newSlots))
            matching[reviewFileKey(destinations[slot].entry, options)].append(slot);
        if (used) plan.change.tips += input.document.tips;
    }
    QSet<int> offline;
    for (auto& row : plan.rows) {
        if (row.destination < 0) continue;
        row.offline = destinations[row.destination].entry.isMissing();
        if (row.offline) offline.insert(row.destination);
    }
    plan.offline = int(offline.size());
    for (auto it = destinations.begin(); it != destinations.end(); ++it) {
        auto& dest = it.value();
        if (dest.addedIndex >= 0) {
            plan.change.additions.append(std::move(dest.entry));
        } else if (dest.initialized && current[it.key()].annotations != dest.entry.annotations) {
            plan.change.updates.append({dest.entry.id, current[it.key()].annotations, std::move(dest.entry.annotations)});
        }
    }
    return plan;
}

bool Project::applyReviewMerge(const ReviewMergeChange& change, bool forward)
{
    if (change.empty()) return false;
    // Check the entire operation before publishing anything. A later removal,
    // relink or edit must never be silently rolled back by a stale snapshot.
    QHash<QUuid, int> positions;
    for (int i = 0; i < m_entries.size(); ++i) positions.insert(m_entries.at(i).id, i);
    for (const auto& update : change.updates) {
        const int index = positions.value(update.clip, -1);
        if (index < 0 || m_entries.at(index).annotations != (forward ? update.before : update.after)) return false;
    }
    QSet<QUuid> added;
    for (const auto& entry : change.additions) {
        const int index = positions.value(entry.id, -1);
        if (forward != (index < 0)) return false;
        if (!forward) {
            const auto& live = m_entries.at(index);
            if (live.annotations != entry.annotations || live.bookmarks != entry.bookmarks
                || live.footageMarkers != entry.footageMarkers || live.leaderFrames != entry.leaderFrames
                || live.status != entry.status || live.category != entry.category
                || live.displayName != entry.displayName || live.frameOffset != entry.frameOffset
                || live.playbackRange != entry.playbackRange || live.source != entry.source) return false;
        }
        added.insert(entry.id);
    }
    const auto active = currentSourceId();
    const auto slotId = [&](int index) { return isValidIndex(index) ? m_entries.at(index).id : QUuid(); };
    const auto a = slotId(m_compareA);
    const auto b = slotId(m_compareB);
    for (const auto& update : change.updates)
        m_entries[positions[update.clip]].annotations = forward ? update.after : update.before;
    if (forward) {
        auto& registry = annotation::BrushTipRegistry::instance();
        for (const auto& tip : change.tips)
            if (!registry.contains(tip.id)) registry.add(tip);
        m_entries += change.additions;
        m_lockedAuthors.unite(change.protect);
        for (const auto& name : change.addedCategories)
            if (!m_categories.contains(name, Qt::CaseInsensitive)) m_categories.append(name);
    } else {
        m_entries.removeIf([&](const auto& entry) { return added.contains(entry.id); });
        m_lockedAuthors.subtract(change.protect);
        for (const auto& name : change.addedCategories)
            if (std::none_of(m_entries.cbegin(), m_entries.cend(), [&](const auto& e) { return e.category == name; }))
                m_categories.removeAll(name);
    }
    const int previous = m_activeIndex;
    m_activeIndex = indexForId(active);
    m_compareA = indexForId(a);
    m_compareB = indexForId(b);
    setModified(true);
    if (!change.protect.isEmpty()) emit authorLocksChanged();
    emit entriesChanged();
    if (previous != m_activeIndex) emit activeIndexChanged(m_activeIndex);
    if (!forward && (added.contains(a) || added.contains(b))) emit compareAssignmentChanged();
    for (const auto& update : change.updates) emit annotationsChanged(update.clip);
    return true;
}

} // namespace atk::project
