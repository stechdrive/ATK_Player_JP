#include "annotation/AnnotationStore.h"

#include <QMap>
#include <QSignalBlocker>

#include <algorithm>
#include <utility>

namespace atk::annotation {

namespace {
class ProjectEdit final : public QUndoCommand {
public:
    using Action = std::function<bool(bool)>;
    explicit ProjectEdit(const QString& label, Action action = {})
        : QUndoCommand(label), apply(std::move(action)) {}

    void undo() override { if (apply && !apply(false)) setObsolete(true); }
    void redo() override { if (apply && !apply(true)) setObsolete(true); }

    Action apply;
};
} // namespace

// Strokes and eraser groups have already been drawn by the time the
// transaction closes. Only later redo operations should replay the snapshots.
class AnnotationStore::AnnotationCommand final : public QUndoCommand {
public:
    AnnotationCommand(AnnotationStore& store, Edit edit)
        : QUndoCommand(AnnotationStore::tr("Drawing or note")), m_store(store), m_edit(std::move(edit)) {}

    void undo() override { replay(false); }
    void redo() override
    {
        if (!std::exchange(m_initial, false)) replay(true);
    }

private:
    void replay(bool forward)
    {
        m_store.apply(m_edit, forward);
        emit m_store.annotationsEdited();
    }

    AnnotationStore& m_store; // The owning store also owns this command's stack.
    Edit m_edit;
    bool m_initial = true;
};

AnnotationStore::AnnotationStore(QObject* parent) : QObject(parent)
{
    m_history.setUndoLimit(kUndoLimit);
    connect(&m_history, &QUndoStack::indexChanged, this, &AnnotationStore::historyChanged);
}
AnnotationStore::~AnnotationStore() = default;

void AnnotationStore::setAnnotations(SourceAnnotations annotations, BindMode mode)
{
    m_annotations = std::move(annotations);
    if (mode == BindMode::RefreshProjectEdit) {
        // Merging may add IDs. Keep IDs reserved by earlier undo commands too.
        m_nextId = std::max(m_nextId, m_annotations.maxItemId() + 1);
    } else {
        m_groupDepth = 0;
        m_group.clear();
        m_nextId = m_annotations.maxItemId() + 1;
        if (mode == BindMode::SwitchClip) {
            // A playlist edit can replace the active source synchronously.
            // Never rebuild the stack from inside the command being run.
            if (m_inHistoryStep) m_filterHistory = true;
            else retainProjectEdits();
        } else m_history.clear();
    }
    emit annotationsReset();
}

void AnnotationStore::retainProjectEdits()
{
    // Clip-local snapshots cannot be applied to another clip. QUndoStack
    // has no selective removal, so rebuild only the project commands,
    // preserving the undo/redo boundary without replaying any changes.
    QVector<std::pair<QString, ProjectEdit::Action>> kept;
    int applied = 0;
    for (int i = 0; i < m_history.count(); ++i) {
        const auto* edit = dynamic_cast<const ProjectEdit*>(m_history.command(i));
        if (!edit) continue;
        kept.emplaceBack(edit->text(), edit->apply);
        if (i < m_history.index()) ++applied;
    }
    if (kept.size() == m_history.count()) return;
    {
        const QSignalBlocker blocker(&m_history);
        m_history.clear();
        // push() calls redo(), and setIndex() can call undo(). Attach the
        // callbacks only after both operations have finished.
        QVector<ProjectEdit*> restored;
        for (const auto& step : std::as_const(kept)) {
            auto* edit = new ProjectEdit(step.first);
            m_history.push(edit);
            restored.append(edit);
        }
        m_history.setIndex(applied);
        for (qsizetype i = 0; i < kept.size(); ++i) restored[i]->apply = std::move(kept[i].second);
    }
    emit historyChanged();
}

quint64 AnnotationStore::allocateId() { return m_nextId++; }

void AnnotationStore::prepareNew(AnnotationItem& item)
{
    item.id = allocateId();
    item.reviewId = QUuid::createUuid();
    if (m_author) item.author = *m_author;
}

void AnnotationStore::prepareNew(FrameNote& note)
{
    note.id = allocateId();
    note.reviewId = QUuid::createUuid();
    if (m_author) note.author = *m_author;
}

quint64 AnnotationStore::addItem(int64_t frame, int64_t mediaTimeUs, AnnotationItem item)
{
    if (frame < 0 || !isValidItem(item) || !m_layers.editable(m_author.value_or(item.author))) return 0;

    FrameAnnotation before = m_annotations.frame(frame);
    if (before.items.size() >= AnnotationLimits::kMaxItemsPerFrame) return 0;
    if (before.isEmpty() && m_annotations.frameCount() >= AnnotationLimits::kMaxAnnotatedFrames)
        return 0;

    FrameAnnotation after = before;
    if (after.isEmpty()) after.mediaTimeUs = mediaTimeUs;
    prepareNew(item);
    after.items.append(std::move(item));
    const quint64 id = after.items.constLast().id;
    commit({{frame, std::move(before), std::move(after)}});
    return id;
}

bool AnnotationStore::replaceItem(int64_t frame, const AnnotationItem& item)
{
    const FrameAnnotation* found = m_annotations.find(frame);
    if (!found || !isValidItem(item)) return false;
    const auto it = std::find_if(found->items.cbegin(), found->items.cend(),
                                 [&](const AnnotationItem& i) { return i.id == item.id; });
    if (it == found->items.cend() || !m_layers.editable(it->author)) return false;
    auto replacement = item;
    replacement.reviewId = it->reviewId;
    replacement.author = it->author;
    if (*it == replacement) return false;
    FrameAnnotation before = *found;
    FrameAnnotation after = before;
    after.items[int(it - found->items.cbegin())] = std::move(replacement);
    commit({{frame, std::move(before), std::move(after)}});
    return true;
}

bool AnnotationStore::removeItem(int64_t frame, quint64 itemId)
{
    const FrameAnnotation* found = m_annotations.find(frame);
    if (!found) return false;
    const auto it = std::find_if(found->items.cbegin(), found->items.cend(),
                                 [itemId](const AnnotationItem& i) { return i.id == itemId; });
    if (it == found->items.cend() || !m_layers.editable(it->author)) return false;

    FrameAnnotation before = *found;
    FrameAnnotation after = before;
    after.items.remove(int(it - found->items.cbegin()));
    commit({{frame, std::move(before), std::move(after)}});
    return true;
}

quint64 AnnotationStore::removeLastItemAmong(int64_t frame, const QVector<quint64>& ids)
{
    const FrameAnnotation* found = m_annotations.find(frame);
    if (!found) return 0;
    for (auto it = found->items.crbegin(); it != found->items.crend(); ++it) {
        if (ids.contains(it->id) && m_layers.editable(it->author)) {
            const quint64 id = it->id;
            return removeItem(frame, id) ? id : 0;
        }
    }
    return 0;
}

bool AnnotationStore::clearFrame(int64_t frame)
{
    const FrameAnnotation* found = m_annotations.find(frame);
    if (!found || found->items.isEmpty()) return false;
    FrameAnnotation before = *found;
    FrameAnnotation after = before;
    if (!after.items.removeIf([&](const auto& i) { return m_layers.editable(i.author); })) return false;
    commit({{frame, std::move(before), std::move(after)}});
    return true;
}

quint64 AnnotationStore::addNote(int64_t frame, int64_t mediaTimeUs, FrameNote note)
{
    if (frame < 0 || !isValidNote(note) || !m_layers.editable(m_author.value_or(note.author))) return 0;
    FrameAnnotation before = m_annotations.frame(frame);
    if (before.notes.size() >= AnnotationLimits::kMaxNotesPerFrame) return 0;
    if (before.isEmpty() && m_annotations.frameCount() >= AnnotationLimits::kMaxAnnotatedFrames) return 0;
    FrameAnnotation after = before;
    if (after.isEmpty()) after.mediaTimeUs = mediaTimeUs;
    prepareNew(note);
    const quint64 id = note.id;
    after.notes.append(std::move(note));
    commit({{frame, std::move(before), std::move(after)}});
    return id;
}

bool AnnotationStore::updateNote(int64_t frame, const FrameNote& note)
{
    const FrameAnnotation* found = m_annotations.find(frame);
    if (!found || !isValidNote(note)) return false;
    const auto it = std::find_if(found->notes.cbegin(), found->notes.cend(),
                                 [&](const FrameNote& n) { return n.id == note.id; });
    if (it == found->notes.cend() || !m_layers.editable(it->author)) return false;
    auto replacement = note;
    replacement.reviewId = it->reviewId;
    replacement.author = it->author;
    if (*it == replacement) return false;
    FrameAnnotation before = *found;
    FrameAnnotation after = before;
    after.notes[int(it - found->notes.cbegin())] = std::move(replacement);
    commit({{frame, std::move(before), std::move(after)}});
    return true;
}

bool AnnotationStore::removeNote(int64_t frame, quint64 noteId)
{
    const FrameAnnotation* found = m_annotations.find(frame);
    if (!found) return false;
    const auto it = std::find_if(found->notes.cbegin(), found->notes.cend(),
                                 [&](const FrameNote& n) { return n.id == noteId; });
    if (it == found->notes.cend() || !m_layers.editable(it->author)) return false;
    FrameAnnotation before = *found;
    FrameAnnotation after = before;
    after.notes.remove(int(it - found->notes.cbegin()));
    commit({{frame, std::move(before), std::move(after)}});
    return true;
}

bool AnnotationStore::clearAll()
{
    if (m_annotations.isEmpty()) return false;
    Edit edit;
    for (const FrameAnnotation& frame : m_annotations.frames()) {
        FrameChange change;
        change.frame = frame.frame;
        change.before = frame;
        change.after = frame;
        const auto editable = [&](const auto& entry) { return m_layers.editable(entry.author); };
        change.after.items.removeIf(editable);
        change.after.notes.removeIf(editable);
        if (change.after == frame) continue;
        edit.append(std::move(change));
    }
    if (edit.isEmpty()) return false;
    commit(std::move(edit));
    return true;
}

bool AnnotationStore::canAccept(const FrameAnnotation& target, qsizetype itemCount, qsizetype noteCount) const
{
    if (target.items.size() + itemCount > AnnotationLimits::kMaxItemsPerFrame) return false;
    if (target.notes.size() + noteCount > AnnotationLimits::kMaxNotesPerFrame) return false;
    return !target.isEmpty() || m_annotations.frameCount() < AnnotationLimits::kMaxAnnotatedFrames;
}

QVector<quint64> AnnotationStore::pasteContent(int64_t frame, int64_t mediaTimeUs,
                                               const QVector<AnnotationItem>& items,
                                               const QVector<FrameNote>& notes)
{
    if (frame < 0 || (items.isEmpty() && notes.isEmpty())) return {};
    const auto allowed = [&](const auto& entry) { return m_layers.editable(m_author.value_or(entry.author)); };
    if (!std::all_of(items.cbegin(), items.cend(), allowed)
        || !std::all_of(notes.cbegin(), notes.cend(), allowed)
        || !std::all_of(items.cbegin(), items.cend(), isValidItem)
        || !std::all_of(notes.cbegin(), notes.cend(), isValidNote))
        return {};
    FrameAnnotation before = m_annotations.frame(frame);
    if (!canAccept(before, items.size(), notes.size())) return {};

    FrameAnnotation after = before;
    if (after.isEmpty()) after.mediaTimeUs = mediaTimeUs;
    QVector<quint64> ids;
    ids.reserve(items.size() + notes.size());
    for (AnnotationItem item : items) {
        prepareNew(item);
        ids.append(item.id);
        after.items.append(std::move(item));
    }
    for (FrameNote note : notes) {
        prepareNew(note);
        ids.append(note.id);
        after.notes.append(std::move(note));
    }
    commit({{frame, std::move(before), std::move(after)}});
    return ids;
}

bool AnnotationStore::removeContent(int64_t frame, const QVector<quint64>& itemIds, const QVector<quint64>& noteIds)
{
    const FrameAnnotation* found = m_annotations.find(frame);
    if (!found) return false;
    FrameAnnotation before = *found;
    FrameAnnotation after = before;
    after.items.removeIf([&](const AnnotationItem& i) { return itemIds.contains(i.id) && m_layers.editable(i.author); });
    after.notes.removeIf([&](const FrameNote& n) { return noteIds.contains(n.id) && m_layers.editable(n.author); });
    if (after == before) return false;
    commit({{frame, std::move(before), std::move(after)}});
    return true;
}

bool AnnotationStore::moveFrameContent(int64_t from, int64_t to, int64_t toMediaTimeUs, bool copy)
{
    if (from < 0 || to < 0 || from == to) return false;
    return moveFramesContent({from}, to - from, [toMediaTimeUs](int64_t) { return toMediaTimeUs; }, copy);
}

bool AnnotationStore::moveFramesContent(const QVector<int64_t>& frames, int64_t offset,
                                        const std::function<int64_t(int64_t)>& mediaTimeUs, bool copy)
{
    if (offset == 0) return false;
    // The sources, read before anything is written, so a frame that is both
    // moved and moved onto keeps its own content.
    QMap<int64_t, FrameAnnotation> sources;
    for (const int64_t frame : frames) {
        if (frame + offset < 0) return false;
        auto source = m_annotations.frame(frame);
        const auto blocked = [&](const auto& entry) { return !m_layers.editable(entry.author); };
        source.items.removeIf(blocked);
        source.notes.removeIf(blocked);
        if (!source.isEmpty()) sources.insert(frame, std::move(source));
    }
    if (sources.isEmpty() || (copy && m_author && !m_layers.editable(*m_author))) return false;

    // Every frame the edit touches, as it will end up.
    QMap<int64_t, FrameAnnotation> after;
    const auto current = [&](int64_t frame) -> FrameAnnotation& {
        auto it = after.find(frame);
        if (it == after.end()) it = after.insert(frame, m_annotations.frame(frame));
        return *it;
    };
    if (!copy) {
        for (auto it = sources.cbegin(); it != sources.cend(); ++it) {
            FrameAnnotation& remaining = current(it.key());
            const auto editable = [&](const auto& entry) { return m_layers.editable(entry.author); };
            remaining.items.removeIf(editable);
            remaining.notes.removeIf(editable);
        }
    }
    for (auto it = sources.cbegin(); it != sources.cend(); ++it) {
        const int64_t to = it.key() + offset;
        FrameAnnotation& target = current(to);
        if (target.isEmpty()) target.mediaTimeUs = mediaTimeUs ? mediaTimeUs(to) : 0;
        for (AnnotationItem item : it->items) {
            if (copy) prepareNew(item);
            target.items.append(std::move(item));
        }
        for (FrameNote note : it->notes) {
            if (copy) prepareNew(note);
            target.notes.append(std::move(note));
        }
        if (target.items.size() > AnnotationLimits::kMaxItemsPerFrame
            || target.notes.size() > AnnotationLimits::kMaxNotesPerFrame)
            return false;
    }

    Edit edit;
    int annotatedFrames = m_annotations.frameCount();
    for (auto it = after.begin(); it != after.end(); ++it) {
        FrameAnnotation before = m_annotations.frame(it.key());
        if (before == *it) continue;
        annotatedFrames += int(!it->isEmpty()) - int(!before.isEmpty());
        edit.append({it.key(), std::move(before), std::move(*it)});
    }
    if (edit.isEmpty() || annotatedFrames > AnnotationLimits::kMaxAnnotatedFrames) return false;
    commit(std::move(edit));
    return true;
}

void AnnotationStore::commit(Edit edit)
{
    apply(edit, true);
    if (m_groupDepth > 0) {
        // Merge into the open group: keep each frame's first "before" and
        // latest "after", so undo returns to the state before the group.
        for (FrameChange& change : edit) {
            auto it = std::find_if(m_group.begin(), m_group.end(),
                                   [&](const FrameChange& g) { return g.frame == change.frame; });
            if (it == m_group.end()) m_group.append(std::move(change));
            else it->after = std::move(change.after);
        }
        emit annotationsEdited();
        return;
    }
    m_history.push(new AnnotationCommand(*this, std::move(edit)));
    emit annotationsEdited();
}

void AnnotationStore::beginEditGroup()
{
    ++m_groupDepth;
}

void AnnotationStore::endEditGroup()
{
    if (m_groupDepth == 0) return;
    if (--m_groupDepth > 0) return;
    Edit group = std::move(m_group);
    m_group.clear();
    // Drop frames the group left exactly as it found them.
    group.erase(std::remove_if(group.begin(), group.end(),
                               [](const FrameChange& c) { return c.before == c.after; }),
                group.end());
    if (group.isEmpty()) return;
    m_history.push(new AnnotationCommand(*this, std::move(group)));
}

bool AnnotationStore::eraseDiscs(int64_t frame, const QVector<QPointF>& centers, qreal radius,
                                 const QSizeF& imageSize, EraserMode mode, const QSet<quint64>& targets)
{
    const FrameAnnotation* found = m_annotations.find(frame);
    if (!found || centers.isEmpty()) return false;
    FrameAnnotation before = *found;
    QVector<AnnotationItem> items = before.items;
    QSet<quint64> eligible = targets;
    bool changed = false;
    for (const QPointF& center : centers) {
        QVector<AnnotationItem> next;
        next.reserve(items.size());
        for (const AnnotationItem& item : items) {
            if (!m_layers.editable(item.author) || (!targets.isEmpty() && !eligible.contains(item.id))) {
                next.append(item);
                continue;
            }
            EraseResult result = eraseDisc(item, imageSize, center, radius, mode);
            if (!result.changed) {
                next.append(item);
                continue;
            }
            changed = true;
            bool first = true;
            for (AnnotationItem& piece : result.pieces) {
                if (!isValidItem(piece)) continue;
                // Only the first surviving piece continues the original stroke.
                piece.id = allocateId();
                piece.reviewId = first && (!item.reviewId.isNull() || !m_clipId.isNull())
                    ? reviewIdentity(m_clipId, item.id, item.reviewId) : QUuid::createUuid();
                first = false;
                if (!targets.isEmpty()) eligible.insert(piece.id);
                next.append(std::move(piece));
            }
        }
        items = std::move(next);
    }
    if (!changed) return false;
    // Never evict an unrelated stroke because a split hit the frame limit.
    if (items.size() > AnnotationLimits::kMaxItemsPerFrame) return false;
    FrameAnnotation after = before;
    after.items = std::move(items);
    commit({{frame, std::move(before), std::move(after)}});
    return true;
}

void AnnotationStore::apply(const Edit& edit, bool forward)
{
    for (const FrameChange& change : edit) {
        m_annotations.setFrame(forward ? change.after : change.before);
        // setFrame() of an empty annotation removes it, keyed by its own frame.
        emit frameChanged(change.frame);
    }
}

void AnnotationStore::pushReviewCommand(std::unique_ptr<QUndoCommand> command)
{
    while (inEditGroup()) endEditGroup();
    if (!command || m_inHistoryStep) return;
    m_inHistoryStep = true;
    m_history.push(command.release());
    finishHistoryStep();
}

void AnnotationStore::finishHistoryStep()
{
    m_inHistoryStep = false;
    if (std::exchange(m_filterHistory, false)) retainProjectEdits();
}

void AnnotationStore::pushProjectEdit(const QString& label, std::function<bool(bool)> apply)
{
    pushReviewCommand(std::make_unique<ProjectEdit>(label, std::move(apply)));
}

bool AnnotationStore::undo()
{
    while (inEditGroup()) endEditGroup(); // never undo half a swipe
    if (!canUndo() || m_inHistoryStep) return false;
    m_inHistoryStep = true;
    m_history.undo();
    finishHistoryStep();
    return true;
}

bool AnnotationStore::redo()
{
    if (!canRedo() || m_inHistoryStep) return false;
    m_inHistoryStep = true;
    m_history.redo();
    finishHistoryStep();
    return true;
}

void AnnotationStore::clearHistory()
{
    m_history.clear();
}

} // namespace atk::annotation
