#include "timeline/EditReview.h"

#include <QFileInfo>
#include <QRegularExpression>

#include <algorithm>
#include <limits>
#include <utility>

namespace atk::timeline {
namespace {

struct Name {
    QString key;
    QString cut;
    qint64 frames = 0;
};

QString clipName(QString file)
{
    // Avid appends the speed to the clip comment, outside its extension.
    static const QRegularExpression speed(QStringLiteral(R"(\s+\([+-]?\d+(?:\.\d+)?\s+FPS\)$)"),
                                          QRegularExpression::CaseInsensitiveOption);
    return file.remove(speed);
}

// Keep the production and episode in the key. In particular, a CG stage
// suffix such as "_C1" must never be mistaken for a shot named "C1".
Name parseName(const QString& file)
{
    const auto stem = QFileInfo(clipName(file).section(QLatin1Char('/'), -1)
                                   .section(QLatin1Char('\\'), -1)).completeBaseName().toUpper();
    static const QRegularExpression pattern(QStringLiteral(
        R"(^(?:(.+?)[_. -])?(?:C(?:UT)?[_. -]?(\d{1,5}[A-Z]?)|(\d{3,5}[A-Z]?(?:[-_]\d{3,5}[A-Z]?)?|EC))(?:[_. -](?:(?:T(?:AKE)?|S|C)\d+[A-Z]?|CG_T\d+_\d{1,2}))?(?:[_. -]F(\d+)(?:_\d{1,2})?)?$)"));
    const auto m = pattern.match(stem);
    if (!m.hasMatch()) return {};
    auto show = m.captured(1);
    show.replace(QLatin1Char('-'), QLatin1Char('_'));
    const auto id = m.captured(2).isEmpty() ? m.captured(3) : m.captured(2);
    const auto label = id == QLatin1String("EC") ? id : QStringLiteral("C") + id;
    return {show + QLatin1Char('/') + label, label, m.captured(4).toLongLong()};
}

QString number(qint64 n)
{
    return QStringLiteral("%1").arg(n, 3, 10, QLatin1Char('0'));
}

struct Picture {
    const EdlEvent* event;
    QString key;
    qint64 outgoing = 0;
    qint64 runOut = 0;
    qint64 underlyingOut = 0;
    bool layered = false;
};

} // namespace

qint64 EditPath::length() const
{
    return spans.isEmpty() ? 0 : spans.last().offset + spans.last().length;
}

const EditSpan* EditPath::spanAt(qint64 offset) const
{
    if (offset < 0 || offset >= length()) return nullptr;
    const auto upper = std::upper_bound(spans.cbegin(), spans.cend(), offset,
        [](qint64 pos, const EditSpan& span) { return pos < span.offset; });
    return upper == spans.cbegin() ? nullptr : &*std::prev(upper);
}

qint64 EditPath::sourceAt(qint64 offset) const
{
    const auto* span = spanAt(offset);
    return span ? span->source + offset - span->offset : -1;
}

qint64 EditPath::offsetOf(qint64 source, qint64 preferred) const
{
    if (source < 0) return -1;
    if (const auto* span = spanAt(preferred);
        span && source >= span->source && source - span->source < span->length)
        return span->offset + source - span->source;
    for (const auto& span : spans)
        if (source >= span.source && source - span.source < span.length)
            return span.offset + source - span.source;
    return -1;
}

bool EditPath::validFor(qint64 first, qint64 end) const
{
    if (first < 0 || end <= first || spans.isEmpty()) return false;
    qint64 offset = 0;
    for (const auto& span : spans) {
        if (span.offset != offset || span.length <= 0 || span.source < first
            || span.source >= end || span.length > end - span.source
            || span.length > std::numeric_limits<qint64>::max() - offset) return false;
        offset += span.length;
    }
    return true;
}

QString EditPath::label(int board) const
{
    QStringList parts;
    for (const auto& span : spans) {
        const auto first = span.source - board + 1;
        parts << (span.length == 1 ? number(first)
            : number(first) + QStringLiteral("–") + number(first + span.length - 1));
    }
    return parts.join(QStringLiteral(" → "));
}

const EditOccurrence* EditMatch::occurrence() const
{
    return selected >= 0 && selected < occurrences.size() ? &occurrences.at(selected) : nullptr;
}

EditPath EditMatch::continuous(qint64 first, int board) const
{
    const auto* shot = occurrence();
    if (!shot || board < 0 || first < 1 || first > body
        || shot->out - shot->in > body - (first - 1)) return {};
    return {{{board + first - 1, shot->out - shot->in, 0}}};
}

EditReview EditReview::read(const QStringList& paths, media::FrameRate rate)
{
    EditReview result;
    result.m_rate = rate;
    const auto edl = Edl::read(paths, rate, true);
    if (!edl.error().isEmpty()) {
        result.m_error = edl.error();
        return result;
    }

    return fromEvents(edl.events(), rate, edl.audio());
}

QString EditReview::shotKey(const QString& name)
{
    return parseName(name).key;
}

EditReview EditReview::fromEvents(const QVector<EdlEvent>& events, media::FrameRate rate,
                                  const std::optional<EdlAudio>& audio)
{
    EditReview result;
    result.m_rate = rate;
    result.m_events = events;
    result.m_audio = audio;
    // The outgoing side of a dissolve continues past its EDL OUT. Count
    // that handle once, also for dissolves to a colour or a filler.
    QVector<Picture> pictures;
    for (const auto& event : events) {
        if (event.dissolve && !pictures.isEmpty()) {
            auto& previous = pictures.last();
            if (previous.event->track == event.track && previous.event->out == event.in)
                previous.outgoing = event.dissolve;
        }
        pictures.append({&event, parseName(event.clip).key});
    }
    // Before interleaving tracks, find the end of each contiguous run on
    // its own track. A short replacement sometimes exposes an older tail.
    for (auto i = pictures.size(); i-- > 0;) {
        auto& pic = pictures[i];
        pic.runOut = pic.event->out;
        if (pic.key.isEmpty() || i + 1 == pictures.size()) continue;
        const auto& next = pictures.at(i + 1);
        if (pic.event->track == next.event->track && next.event->in == pic.runOut
            && next.key == pic.key && !next.event->composite && !next.event->title)
            pic.runOut = next.runOut;
    }
    std::sort(pictures.begin(), pictures.end(), [](const Picture& a, const Picture& b) {
        if (a.event->in != b.event->in) return a.event->in < b.event->in;
        return a.event->track < b.event->track;
    });

    // A lower shot remains a distinct identity even under a window or
    // a partial cover. Identical intervals on stacked tracks count once.
    QMap<int, Picture*> active;
    QMap<QString, QVector<Picture*>> byName;
    for (auto& pic : pictures) {
        const auto& event = *pic.event;
        if (event.title) continue;
        for (auto* other : std::as_const(active)) {
            const auto& under = *other->event;
            if (under.out <= event.in) continue;
            if (under.in != event.in || under.out != event.out || under.sourceIn != event.sourceIn
                || other->key != pic.key || event.composite || under.composite)
                pic.layered = other->layered = true;
            if (under.track < event.track && under.in == event.in && !other->key.isEmpty()
                && !under.filler && !under.composite && !event.composite && other->runOut > event.out)
                pic.underlyingOut = other->runOut;
        }
        active[event.track] = &pic;
        if (pic.key.isEmpty() || event.filler) continue;
        auto& list = byName[pic.key];
        if (!list.isEmpty() && list.last()->event->in == event.in
            && list.last()->event->out == event.out) {
            pic.outgoing = std::max(pic.outgoing, list.last()->outgoing);
            list.last() = &pic;
        } else {
            list.append(&pic);
        }
    }
    for (auto it = byName.cbegin(); it != byName.cend(); ++it) {
        auto& shots = result.m_index[it.key()];
        const EdlEvent* prev = nullptr;
        for (const auto* pic : it.value()) {
            const auto& e = *pic->event;
            if (!prev || shots.last().out != e.in) {
                shots.append(EditOccurrence{});
                shots.last().in = e.in;
                shots.last().underlyingOut = pic->underlyingOut;
                ++result.m_occurrences;
                prev = nullptr;
            }
            auto& shot = shots.last();
            shot.out = e.out + pic->outgoing;
            shot.transition |= e.dissolve > 0 || pic->outgoing > 0;
            shot.layered |= pic->layered || e.composite;
            shot.retimed |= e.retimed;
            shot.unusualSource |= e.sourceIn >= qRound64(rate.toDouble()) * 3600
                || (e.sourceLength > 0 && e.sourceOut > e.sourceLength);
            if (prev) {
                const qint64 jump = e.sourceIn - prev->sourceOut;
                shot.mixed |= clipName(prev->clip).compare(clipName(e.clip), Qt::CaseInsensitive) != 0
                    || prev->track != e.track;
                if (!prev->retimed && !e.retimed) {
                    if (jump > 0) shot.skipped += jump;
                    if (jump < 0) shot.repeated = true;
                }
            }
            shot.original.spans.append({e.sourceIn, shot.out - e.in, e.in - shot.in});
            prev = &e;
        }
    }
    if (result.m_index.isEmpty())
        result.m_error = tr("No shot names matched. Check the production, episode and cut numbers.");
    return result;
}

bool EditReview::sameShot(const QString& a, const QString& b)
{
    const auto key = parseName(a).key;
    return !key.isEmpty() && key == parseName(b).key;
}

EditPath EditReview::companionPath(const media::MediaMetadata& a, const media::MediaMetadata& b,
                                   const EditMatch& primary, const EditPath& selected, int board, int tail) const
{
    if (!primary.occurrence() || selected.spans.isEmpty() || !sameShot(a.fileName, b.fileName)) return {};
    const auto other = match(b, board, tail, primary.selected);
    if (!other.error.isEmpty() || !other.occurrence()
        || primary.occurrence()->in != other.occurrence()->in) return {};
    // Equal-length takes share even a manual start or a repeated drawing.
    // With different handles, prefer the same editorial choice on B. A
    // finished take may already contain the offline jump, so align it by
    // its own record path rather than applying A's source trim a second time.
    if (primary.body == other.body && selected.validFor(board, b.frameCount - tail)) return selected;
    for (const auto& choice : primary.choices) {
        if (choice.path != selected) continue;
        for (const auto& candidate : other.choices)
            if (candidate.kind == choice.kind && candidate.path.length() == selected.length())
                return candidate.path;
    }
    if (!other.choices.isEmpty() && other.choices.first().path.length() == selected.length())
        return other.choices.first().path;
    return {};
}

EditMatch EditReview::match(const media::MediaMetadata& movie, int board, int tail, int occurrence) const
{
    EditMatch match;
    const auto name = parseName(movie.fileName);
    match.cut = name.cut;
    match.occurrences = m_index.value(name.key);
    if (!m_error.isEmpty()) match.error = m_error;
    else if (name.key.isEmpty() || match.occurrences.isEmpty())
        match.error = tr("No match for this production, episode and cut.");
    else if (!movie.hasVideo || movie.isStillImage || movie.isImageSequence || movie.variableTimingHint
             || !movie.hasExactFrameCount() || !movie.frameRate.isValid()
             || qint64(movie.frameRate.numerator) * m_rate.denominator
                 != qint64(m_rate.numerator) * movie.frameRate.denominator)
        match.error = tr("Use a constant-rate movie matching the edit rate and frame count metadata.");
    else if (board < 0 || tail < 0 || movie.frameCount <= qint64(board) + tail)
        match.error = tr("No picture remains after removing the slate and tail.");
    else if (name.frames && name.frames != movie.frameCount)
        match.error = tr("Filename says %1 frames, file has %2. Check the take.").arg(name.frames).arg(movie.frameCount);
    if (!match.error.isEmpty()) return match;

    match.body = movie.frameCount - board - tail;
    match.selected = match.occurrences.size() == 1 ? 0 : occurrence;
    const auto* shot = match.occurrence();
    if (!shot) {
        match.error = tr("This cut occurs more than once. Choose its record timecode.");
        return match;
    }
    const qint64 length = shot->out - shot->in;
    const qint64 first = shot->original.spans.first().source - board + 1;
    const bool exact = match.body == length;
    const auto flag = [&](const QString& note) {
        match.notes << note;
        match.needsReview = true;
    };
    if (shot->skipped > 0) flag(tr("Offline cut removes %1 frames").arg(shot->skipped));
    if (shot->repeated) flag(tr("Offline frames repeated"));
    if (shot->mixed) flag(tr("Multiple source takes"));
    if (shot->transition) flag(tr("Includes dissolve handles"));
    if (shot->layered) flag(tr("Check overlapping layers"));
    if (shot->retimed) flag(tr("Speed effect or freeze"));
    if (shot->unusualSource || first < 1) flag(tr("Check the original source TC and slate length"));
    if (match.body < length) flag(tr("Short by %1 frames").arg(length - match.body));
    else if (!exact && !shot->unusualSource && first > 1 && first - 1 > match.body - length)
        flag(tr("Not enough frames after the original head trim"));

    const auto add = [&](EditChoice::Kind kind, const EditPath& path) {
        if (path.length() != length || !path.validFor(board, movie.frameCount - tail)) return;
        for (const auto& choice : std::as_const(match.choices))
            if (choice.path == path) return;
        match.choices.append({kind, path});
    };
    if (!exact && first > 1 && !shot->unusualSource)
        add(EditChoice::OriginalHead, match.continuous(first, board));
    add(EditChoice::Head, match.continuous(1, board));
    add(EditChoice::Tail, match.continuous(match.body - length + 1, board));
    if (shot->original.spans.size() > 1 && !shot->retimed && !shot->unusualSource)
        add(EditChoice::Offline, shot->original);
    // Never automatically extend the guide into a different shot. Offer
    // a distinct, explicit option only if the whole new drawing fits.
    if (!match.choices.isEmpty() && shot->underlyingOut > shot->out
        && shot->underlyingOut - shot->in == match.body && !shot->retimed)
        match.choices.append({EditChoice::Underlying, {{{board, match.body, 0}}}});
    if (match.choices.isEmpty())
        match.error = tr("No valid playback range. Check the source length and edit.");
    return match;
}

} // namespace atk::timeline
