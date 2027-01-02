#include "timeline/ReviewSequence.h"

#include <QFileInfo>
#include <QRegularExpression>
#include <QSet>
#include <algorithm>
#include <limits>
#include <utility>

namespace atk::timeline {
namespace {

struct Revision {
    QString series;
    int number = -1;
    QString tag;
};

Revision revision(const QString& file)
{
    static const QRegularExpression token(QStringLiteral(
        R"((?:^|[_. -])(CG_T|TAKE|T|S|C)(\d{1,7})([A-Z]?)(?:_\d{1,2})?(?:[_. -]F\d+(?:_\d{1,2})?)?$)"));
    const auto m = token.match(QFileInfo(file).completeBaseName().toUpper());
    if (!m.hasMatch()) return {};
    const auto stage = m.captured(1) == QLatin1String("TAKE") ? QStringLiteral("T") : m.captured(1);
    // Lettered variants of a take are not automatically interchangeable.
    return {stage + m.captured(3), m.captured(2).toInt(), stage + m.captured(2) + m.captured(3)};
}

SequenceEvent::Kind fill(const EdlEvent& e)
{
    const auto stem = QFileInfo(e.clip).completeBaseName().toUpper();
    static const QRegularExpression white(QStringLiteral(R"(^(?:WHITE|SHIRO|SIRO|白味?)(?:[\d_ .(-].*)?$)"));
    static const QRegularExpression black(QStringLiteral(R"(^(?:BL|BLACK|KURO|黒味?)(?:[\d_ .(-].*)?$)"));
    if (white.match(stem).hasMatch()) return SequenceEvent::White;
    if (black.match(stem).hasMatch()) return SequenceEvent::Black;
    return SequenceEvent::Reference;
}

} // namespace

media::MediaMetadata SequenceTake::metadata() const
{
    media::MediaMetadata m;
    m.hasVideo = true;
    m.frameRate = rate;
    m.frameCount = frames;
    m.frameCountSource = media::FrameCountSource::Counted;
    m.variableTimingHint = variableRate;
    m.fileName = name;
    return m;
}

QString ReviewSequence::takeTag(const QString& name)
{
    return revision(name).tag;
}

bool ReviewSequence::acceptsReference(const media::MediaMetadata& movie, media::FrameRate rate)
{
    if (!movie.hasVideo || movie.variableTimingHint || !movie.frameRate.isValid() || !rate.isValid())
        return false;
    if (qint64(movie.frameRate.numerator) * rate.denominator
        == qint64(rate.numerator) * movie.frameRate.denominator) return true;
    // A reference export can use the rounded decimal 23.976. Accept only
    // rounding that never reaches half a frame across the entire reference.
    // The sequence clock and the take matching rules remain exact.
    const auto difference = qAbs(movie.frameRate.toDouble() - rate.toDouble());
    return movie.hasExactFrameCount() && movie.frameCount > 0 && difference <= 0.0001
        && difference * movie.frameCount < 0.5 * movie.frameRate.toDouble();
}

bool ReviewSequence::canKeepAssignments(const EditReview& review, int slate, int trimTail) const
{
    return length() > 0 && rate() == review.rate() && board == slate && tail == trimTail
        && index.events() == review.events();
}

bool ReviewSequence::build(const EditReview& review)
{
    if (!review.error().isEmpty() || !review.rate().isValid() || review.events().isEmpty()) return false;
    editId = QUuid::createUuid();
    index = review;
    cuts.clear();
    tracks.clear();
    first = review.events().first().in;
    end = first;
    for (auto it = index.shots().cbegin(); it != index.shots().cend(); ++it) {
        for (int i = 0; i < it->size(); ++i) {
            const auto& occurrence = it->at(i);
            SequenceCut cut;
            cut.key = it.key();
            cut.occurrence = i;
            cut.in = occurrence.in;
            cut.out = occurrence.out;
            cuts.append(cut);
        }
    }
    std::stable_sort(cuts.begin(), cuts.end(), [](const auto& a, const auto& b) { return a.in < b.in; });
    QHash<QString, QVector<int>> byKey;
    for (int i = 0; i < cuts.size(); ++i) byKey[cuts[i].key].append(i);
    for (const auto& e : review.events()) {
        first = std::min(first, e.in);
        end = std::max(end, e.out);
        SequenceEvent event;
        event.edit = e;
        event.kind = fill(e);
        const auto candidates = byKey.constFind(EditReview::shotKey(e.clip));
        if (!e.title && !e.filler && candidates != byKey.cend()) {
            const auto after = std::upper_bound(candidates->cbegin(), candidates->cend(), e.in,
                [this](qint64 pos, int i) { return pos < cuts.at(i).in; });
            if (after != candidates->cbegin()) {
                const int cut = *std::prev(after);
                if (e.in < cuts.at(cut).out) {
                    event.cut = cut;
                    event.kind = SequenceEvent::Picture;
                }
            }
        }
        if (event.cut >= 0 && !e.dissolve && !e.composite) {
            // A replacement track starting exactly on a lower fade from
            // white or black should inherit that fade, not the old picture.
            for (auto lower = tracks.lowerBound(e.track); lower != tracks.cbegin();) {
                const auto& track = *--lower;
                const int j = visibleEvent(track, e.in);
                if (j < 0) continue;
                const auto& under = track.at(j).edit;
                if (j && under.in == e.in && under.dissolve && !under.wipe
                    && track.at(j - 1).edit.out == e.in && under.dissolve <= e.out - e.in) {
                    const auto color = track.at(j - 1).kind;
                    if (color == SequenceEvent::White || color == SequenceEvent::Black) {
                        event.fadeFrom = color;
                        event.edit.dissolve = under.dissolve;
                    }
                }
                break;
            }
        }
        tracks[e.track].append(event);
    }
    if (cuts.isEmpty() || length() < 1) return false;
    updateVisibleCuts();
    position = visibleCuts.isEmpty() ? 0 : cuts.at(visibleCuts.first()).firstVisible;
    return true;
}

int ReviewSequence::visibleEvent(const QVector<SequenceEvent>& track, qint64 record) const
{
    const auto after = std::upper_bound(track.cbegin(), track.cend(), record,
        [](qint64 frame, const SequenceEvent& e) { return frame < e.edit.in; });
    if (after == track.cbegin()) return -1;
    const auto& e = *std::prev(after);
    if (record >= e.edit.out) {
        if (e.cut < 0) return -1;
        const auto& shot = cuts.at(e.cut);
        if (shot.path.length() <= shot.out - shot.in || record >= shot.in + shot.path.length())
            return -1;
    }
    return int(after - track.cbegin()) - 1;
}

int ReviewSequence::cutAt(qint64 frame) const
{
    const qint64 record = frame + first;
    for (auto t = tracks.cend(); t != tracks.cbegin();) {
        const auto& track = *--t;
        const int i = visibleEvent(track, record);
        if (i < 0) continue;
        const auto& e = track[i];
        if (e.cut >= 0) return e.cut;
        if (e.kind == SequenceEvent::Reference && (e.edit.title || e.edit.composite)) continue;
        if (i > 0 && record < e.edit.in + e.edit.dissolve
            && track.at(i - 1).edit.out == e.edit.in) return track.at(i - 1).cut;
        return -1;
    }
    return -1;
}

void ReviewSequence::updateVisibleCuts()
{
    // Visibility changes only on edit boundaries. A short V2 patch may
    // reveal V1 at its tail, while a full-length replacement hides it all.
    QVector<qint64> boundaries;
    for (const auto& event : index.events()) {
        boundaries.append(event.in - first);
        boundaries.append(event.out - first);
        // A fade to a solid still shows the outgoing picture until the fade ends.
        if (event.dissolve > 0 && event.in + event.dissolve < event.out)
            boundaries.append(event.in + event.dissolve - first);
    }
    for (auto& c : cuts) {
        c.firstVisible = -1;
        if (c.path.length() > c.out - c.in) boundaries.append(c.in - first + c.path.length());
    }
    std::sort(boundaries.begin(), boundaries.end());
    boundaries.erase(std::unique(boundaries.begin(), boundaries.end()), boundaries.end());
    visibleCuts.clear();
    m_pictureSpans.clear();
    for (qsizetype j = 1; j < boundaries.size(); ++j) {
        const auto frame = boundaries.at(j - 1);
        const int i = cutAt(frame);
        if (i < 0) continue;
        if (cuts.at(i).firstVisible < 0) {
            cuts[i].firstVisible = frame;
            visibleCuts.append(i);
        }
        const auto in = first + frame;
        const auto out = first + boundaries.at(j);
        if (!m_pictureSpans.isEmpty() && m_pictureSpans.last().cut == i && m_pictureSpans.last().out == in)
            m_pictureSpans.last().out = out;
        else
            m_pictureSpans.append({i, in, out});
    }
}

ReviewSequence::Coverage ReviewSequence::referenceCoverage(qint64 start, qint64 frames) const
{
    Coverage result;
    if (start < 0 || frames <= 0) return result;
    result.end = start + std::min(frames, std::numeric_limits<qint64>::max() - start);
    QSet<int> affected;
    for (const auto& span : m_pictureSpans) {
        if (span.in < result.end && start < span.out) result.overlaps = true;
        if (span.in >= start && span.out <= result.end) continue;
        // The same occurrence may be exposed on both sides of a V2 insert.
        affected.insert(span.cut);
        if (span.in < start)
            result.gaps.append({span.cut, span.in, std::min(span.out, start)});
        if (span.out > result.end)
            result.gaps.append({span.cut, std::max(span.in, result.end), span.out});
    }
    result.affected = int(affected.size());
    return result;
}

int ReviewSequence::adjacent(int direction, qint64 frame, bool latest) const
{
    const auto after = std::lower_bound(visibleCuts.cbegin(), visibleCuts.cend(), frame,
        [this](int i, qint64 at) { return cuts.at(i).firstVisible < at; });
    int j = int(after - visibleCuts.cbegin()) - (direction < 0);
    for (; j >= 0 && j < visibleCuts.size(); j += direction > 0 ? 1 : -1) {
        const int i = visibleCuts.at(j);
        const auto& cut = cuts.at(i);
        if (latest && (batch == 0 || cut.lastChange != batch)) continue;
        if (direction > 0 ? cut.firstVisible > frame : cut.firstVisible < frame) return i;
    }
    return -1;
}

EditMatch ReviewSequence::match(int cut, const QUuid& id) const
{
    const auto it = takes.constFind(id);
    if (it == takes.cend() || cut < 0 || cut >= cuts.size()
        || EditReview::shotKey(it->name) != cuts[cut].key) return {};
    return index.match(it->metadata(), board, tail, cuts[cut].occurrence);
}

ReviewSequence::PlaylistMatch ReviewSequence::playlistMatch(const QUuid& id,
                                                           const media::MediaMetadata& movie) const
{
    PlaylistMatch result;
    const auto key = EditReview::shotKey(movie.fileName);
    if (!index.shots().contains(key) || movie.isStillImage || movie.isImageSequence) return result;

    const int here = cutAt(position);
    int assigned = -1, uses = 0;
    for (int i = 0; i < cuts.size(); ++i) {
        const auto& cut = cuts.at(i);
        if (cut.key != key) continue;
        auto& path = result.paths[cut.occurrence];
        if (i == here) result.occurrence = cut.occurrence;
        if (!id.isNull() && cut.source == id) {
            ++uses;
            assigned = cut.occurrence;
            path = cut.path;
        } else if (const auto adopted = takes.constFind(cut.source); adopted != takes.cend()) {
            // Old takes and unadopted files use the same alignment rules
            // as A/B comparison, including trims and non-contiguous edits.
            const auto primary = adopted->metadata();
            path = index.companionPath(primary, movie, index.match(primary, board, tail, cut.occurrence),
                                       cut.path, board, tail);
        }
    }
    // Prefer the cut the reviewer was just watching. For unresolved repeats
    // leave the TC selector open rather than playing another scene's mix.
    if (result.paths.size() == 1) result.occurrence = result.paths.cbegin().key();
    else if (result.occurrence < 0 && uses == 1) result.occurrence = assigned;
    return result;
}

bool ReviewSequence::assign(int cut, const QUuid& id, const EditPath& path, bool pin)
{
    const auto take = takes.constFind(id);
    if (take == takes.cend() || cut < 0 || cut >= cuts.size()) return false;
    auto& shot = cuts[cut];
    const auto extended = index.shots().value(shot.key).at(shot.occurrence).underlyingOut;
    if (take->variableRate || !take->rate.isValid()
        || qint64(take->rate.numerator) * rate().denominator != qint64(rate().numerator) * take->rate.denominator
        || EditReview::shotKey(take->name) != shot.key || !path.validFor(board, take->frames - tail)
        || (path.length() != shot.out - shot.in
            && !(extended > shot.out && path.length() == extended - shot.in))) return false;
    const bool extends = (shot.path.length() > shot.out - shot.in) != (path.length() > shot.out - shot.in);
    if (shot.source != id || shot.path != path) shot.lastChange = batch;
    if (shot.source != id) shot.previous = shot.source;
    shot.source = id;
    shot.path = path;
    shot.locked = pin;
    shot.check = false;
    if (extends) updateVisibleCuts();
    return true;
}

int ReviewSequence::assignedCount() const
{
    return int(std::count_if(visibleCuts.cbegin(), visibleCuts.cend(),
        [this](int i) { return !cuts.at(i).source.isNull(); }));
}

static bool sameAssignment(const SequenceCut& a, const SequenceCut& b)
{
    return a.key == b.key && a.occurrence == b.occurrence && a.in == b.in && a.out == b.out
        && a.source == b.source && a.previous == b.previous && a.path == b.path
        && a.locked == b.locked && a.check == b.check && a.lastChange == b.lastChange;
}

QVector<ReviewSequence::TakeChange> ReviewSequence::takeChanges(const QVector<SequenceCut>& before) const
{
    QVector<TakeChange> result;
    if (before.size() != cuts.size()) return result;
    for (int i = 0; i < cuts.size(); ++i)
        if (!sameAssignment(before.at(i), cuts.at(i)))
            result.append({i, before.at(i), cuts.at(i)});
    return result;
}

int ReviewSequence::replayTakes(const QVector<TakeChange>& changes, bool forward)
{
    int applied = 0;
    for (const auto& change : changes) {
        const auto& from = forward ? change.before : change.after;
        const auto& to = forward ? change.after : change.before;
        if (change.row < 0 || change.row >= cuts.size()
            || !sameAssignment(cuts.at(change.row), from)
            || (!to.source.isNull() && !takes.contains(to.source))
            || (!to.previous.isNull() && !takes.contains(to.previous))) continue;
        cuts[change.row] = to;
        ++applied;
    }
    if (applied) updateVisibleCuts();
    return applied;
}

void ReviewSequence::forget(const QSet<QUuid>& ids)
{
    for (const auto& id : ids) takes.remove(id);
    for (auto& c : cuts) {
        if (ids.contains(c.previous)) c.previous = {};
        if (!ids.contains(c.source)) continue;
        c.source = {};
        c.path = {};
        c.locked = false;
        c.check = false;
        c.lastChange = 0;
    }
    updateVisibleCuts();
}

ReviewSequence::Result ReviewSequence::addRoll(const QVector<SequenceTake>& incoming)
{
    Result result;
    if (incoming.isEmpty()) return result;
    QHash<QString, QVector<QUuid>> candidates;
    for (auto take : incoming) {
        const auto key = EditReview::shotKey(take.name);
        if (!index.shots().contains(key) || take.id.isNull() || takes.contains(take.id)) continue;
        take.batch = batch + 1;
        takes.insert(take.id, take);
        candidates[key].append(take.id);
    }
    if (candidates.isEmpty()) return result;
    ++batch;
    for (int i = 0; i < cuts.size(); ++i) {
        const auto& cut = cuts.at(i);
        const auto found = candidates.constFind(cut.key);
        if (found == candidates.cend()) continue;
        if (cut.locked) {
            result.reasons.insert(i, tr("Locked take"));
            result.retained.append(i);
            continue;
        }
        const bool vacant = cut.source.isNull();
        const auto current = revision(takes.value(cut.source).name);
        QUuid best;
        Revision top;
        bool tie = false, ambiguous = false;
        for (const auto& id : *found) {
            const auto next = revision(takes.value(id).name);
            if ((!vacant && (next.series != current.series || next.number < 0))
                || (!best.isNull() && next.series != top.series)) {
                ambiguous = true;
                continue;
            }
            if (best.isNull() || next.number > top.number) {
                top = next;
                best = id;
                tie = false;
            } else if (next.number == top.number) tie = true;
        }
        if (!vacant && !ambiguous && top.number < current.number) {
            result.reasons.insert(i, tr("Older take"));
            result.retained.append(i);
            continue;
        }
        if (ambiguous || tie || (!vacant && top.number == current.number)) {
            result.reasons.insert(i, ambiguous ? tr("Take numbers cannot be compared")
                : tr("Same take number. Compare the files before adopting."));
            result.check.append(i);
            continue;
        }
        // If the highest take does not fit, retain the current one, even
        // when a lower-numbered candidate happens to fit.
        const auto m = match(i, best);
        const bool preserve = !vacant && !cut.check && takes.value(cut.source).frames == takes.value(best).frames;
        if (!m.error.isEmpty() || m.choices.isEmpty() || !m.occurrence()
            || m.occurrence()->retimed || m.occurrence()->mixed
            || !assign(i, best, preserve ? cut.path : m.choices.first().path, false)) {
            result.reasons.insert(i, !m.error.isEmpty() ? m.error
                : m.notes.isEmpty() ? tr("Check the source range") : m.notes.join(QStringLiteral(" · ")));
            result.check.append(i);
            continue;
        }
        result.applied.append(i);
        if (vacant) ++result.added;
        else ++result.changed;
        if (m.needsReview) {
            result.reasons.insert(i, m.notes.join(QStringLiteral(" · ")));
            result.check.append(i);
        }
    }
    result.kept = int(result.retained.size());
    for (const int i : std::as_const(result.check)) cuts[i].check = true;
    return result;
}

} // namespace atk::timeline
