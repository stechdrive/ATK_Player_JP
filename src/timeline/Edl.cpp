#include "timeline/Edl.h"

#include "timeline/CutName.h"
#include "timeline/Timecode.h"
#include <QFile>
#include <QFileInfo>
#include <QMap>
#include <QRegularExpression>
#include <QStringDecoder>

#include <algorithm>

namespace atk::timeline {
namespace {

int trackNumber(const QString& name)
{
    static const QRegularExpression track(QStringLiteral(R"((?:^|[_. -])V(\d{1,3})$)"),
                                           QRegularExpression::CaseInsensitiveOption);
    return track.match(name).captured(1).toInt();
}

void classify(EdlEvent& event)
{
    if (event.title) return;
    const auto cut = identifyCut(event.clip, CutNameSource::Edl);
    event.filler = cut.filler;
    event.label = cut.markerLabel();
    event.sourceLength = cut.sourceLength;
}

} // namespace

Edl Edl::read(const QStringList& paths, media::FrameRate rate, bool acceptWipes)
{
    Edl edl;
    if (!rate.isValid() || paths.isEmpty() || paths.size() > 32) {
        edl.m_error = tr("Select 1 to 32 EDL tracks for a movie with a known frame rate.");
        return edl;
    }
    QMap<int, QString> tracks;
    for (const auto& path : paths) {
        const auto name = QFileInfo(path).completeBaseName();
        const int track = trackNumber(name);
        if ((!track && paths.size() > 1) || tracks.contains(track)) {
            edl.m_error = tr("For multiple tracks, use distinct file names ending in V1.edl, V2.edl, etc.");
            return edl;
        }
        tracks.insert(track ? track : 1, path);
    }
    qint64 budget = 16 * 1024 * 1024;
    for (auto it = tracks.cbegin(); it != tracks.cend(); ++it) {
        QFile file(it.value());
        const auto name = QFileInfo(file).fileName();
        if (!file.open(QIODevice::ReadOnly)) {
            edl.m_error = tr("Cannot open %1.").arg(name);
            return edl;
        }
        const auto bytes = file.read(budget + 1);
        budget -= bytes.size();
        if (budget < 0 || file.error() != QFileDevice::NoError || bytes.contains('\0')) {
            edl.m_error = tr("Cannot read %1. Choose text EDL files up to 16 MB in total.").arg(name);
            return edl;
        }
        QStringDecoder utf8(QStringDecoder::Utf8);
        QString text = utf8(bytes);
        if (utf8.hasError()) text = QString::fromLocal8Bit(bytes);
        text.replace(QStringLiteral("\r\n"), QStringLiteral("\n")).replace(QLatin1Char('\r'), QLatin1Char('\n'));
        if (!edl.parseTrack(text, it.key(), name, rate, acceptWipes)) return edl;
        edl.m_files.append(name);
    }
    if (edl.firstCut() < 0)
        edl.m_error = tr("No identifiable picture cuts. Check the clip names and include the main video track.");
    return edl;
}

bool Edl::parseTrack(const QString& text, int track, const QString& name, media::FrameRate rate, bool acceptWipes)
{
    static const QRegularExpression clipName(QStringLiteral(R"(^\*\s*(FROM|TO)\s+CLIP\s+NAME\s*:\s*(.+)$)"),
                                              QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression title(QStringLiteral(R"(^\*\s*(タイトル|TITLE)(?:[ ,:]|$))"),
                                           QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression spaces(QStringLiteral(R"(\s+)"));
    static const QRegularExpression audio(QStringLiteral(R"(^(?:A+|A\d+(?:/\d+)*|\d+)$)"));
    const auto first = m_events.size();
    EdlEvent* event = nullptr;
    std::optional<EdlAudio> sound;
    const auto finishSound = [&] {
        if (!sound) return;
        // Picture tracks often repeat the very same AA row. A sequence
        // of edited audio clips does not define a single file origin.
        if (m_audio && *m_audio != *sound) m_multipleAudio = true;
        if (m_multipleAudio) m_audio.reset();
        else m_audio = sound;
        sound.reset();
    };
    int lineNo = 0;
    const auto fail = [&](const QString& reason) {
        m_error = tr("%1, line %2 — %3").arg(name).arg(lineNo).arg(reason);
        return false;
    };
    for (const auto raw : QStringView(text).tokenize(QLatin1Char('\n'))) {
        ++lineNo;
        if (raw.size() > 8192 || m_events.size() >= 50000) return fail(tr("EDL is too large."));
        const auto line = raw.trimmed().toString();
        if (line.isEmpty()) continue;
        if (line.startsWith(QStringLiteral("FCM:"), Qt::CaseInsensitive)) {
            if (!line.contains(QStringLiteral("NON-DROP"), Qt::CaseInsensitive))
                return fail(tr("Only non-drop-frame EDLs are supported."));
            continue;
        }
        if (line.startsWith(QLatin1Char('*'))) {
            if (sound) {
                const auto clip = clipName.match(line);
                if (clip.hasMatch() && clip.captured(1).compare(QStringLiteral("FROM"), Qt::CaseInsensitive) == 0)
                    sound->clip = clip.captured(2).trimmed();
            }
            if (!event) continue;
            if (title.match(line).hasMatch()) event->title = true;
            if (line.contains(QStringLiteral("PICTUREINPICTURE"), Qt::CaseInsensitive)
                || line.startsWith(QStringLiteral("*AVX"), Qt::CaseInsensitive))
                event->composite = true;
            const auto match = clipName.match(line);
            if (match.hasMatch() && (match.captured(1).compare(QStringLiteral("TO"), Qt::CaseInsensitive) == 0)
                                      == (event->dissolve > 0))
                event->clip = match.captured(2).trimmed();
            continue;
        }
        if (line.startsWith(QStringLiteral("M2 "), Qt::CaseInsensitive)) {
            if (event) event->retimed = true;
            if (sound) m_multipleAudio = true;
        }
        if (!line.front().isDigit()) continue;
        finishSound();
        event = nullptr;
        const auto fields = line.split(spaces, Qt::SkipEmptyParts);
        const auto tc = fields.size() - 4;
        if (tc < 4) return fail(tr("Incomplete edit event."));
        static const QRegularExpression wipeCode(QStringLiteral(R"(^W(R?)(\d{1,3})(R?)$)"));
        const auto effect = tc >= 5 ? fields[tc - 2].toUpper() : QString();
        const auto wipe = wipeCode.match(effect);
        const bool dissolve = effect == QLatin1String("D") || (acceptWipes && wipe.hasMatch());
        const auto channel = tc - (dissolve ? 3 : 2);
        const auto kind = fields[channel].toUpper();
        if (audio.match(kind).hasMatch()) {
            const auto src = timecode::toFrame(fields[tc], rate);
            const auto end = timecode::toFrame(fields[tc + 1], rate);
            const auto in = timecode::toFrame(fields[tc + 2], rate);
            const auto out = timecode::toFrame(fields[tc + 3], rate);
            if (!m_multipleAudio && fields[tc - 1] == QLatin1String("C") && src >= 0
                && in >= 0 && out > in && end - src == out - in) {
                sound = EdlAudio{fields.mid(1, channel - 1).join(QLatin1Char(' ')), src, in, out};
            } else {
                m_multipleAudio = true;
                m_audio.reset();
            }
            continue;
        }
        if (!(kind.contains(QLatin1Char('V')) || kind == QLatin1String("B"))
            || (!dissolve && fields[tc - 1] != QLatin1String("C")))
            return fail(tr("Unsupported edit. Export cuts and dissolves."));
        EdlEvent item;
        item.track = track;
        item.clip = fields.mid(1, channel - 1).join(QLatin1Char(' '));
        item.sourceIn = timecode::toFrame(fields[tc], rate);
        item.sourceOut = timecode::toFrame(fields[tc + 1], rate);
        item.in = timecode::toFrame(fields[tc + 2], rate);
        item.out = timecode::toFrame(fields[tc + 3], rate);
        if (item.sourceIn < 0 || item.sourceOut < 0 || item.in < 0 || item.out < item.in)
            return fail(tr("Invalid timecode. Check the movie frame rate and the EDL."));
        // Avid emits the outgoing side of a dissolve as a zero-length C
        // followed by D under the same event number. Only D starts a span.
        if (item.in == item.out && !dissolve) continue;
        if (dissolve) {
            if (wipe.hasMatch()) {
                item.wipe = wipe.captured(2).toInt();
                if (item.wipe == 0) return fail(tr("Invalid wipe pattern."));
                if (!wipe.captured(1).isEmpty() || !wipe.captured(3).isEmpty()) item.wipe *= -1;
            }
            item.dissolve = fields[tc - 1].toInt();
            if (item.dissolve <= 0 || item.dissolve > item.out - item.in)
                return fail(tr("Invalid dissolve duration."));
        }
        item.retimed = item.sourceOut - item.sourceIn != item.out - item.in;
        m_events.append(item);
        event = &m_events.last();
    }
    finishSound();
    std::sort(m_events.begin() + first, m_events.end(), [](const auto& a, const auto& b) { return a.in < b.in; });
    for (auto i = first; i < m_events.size(); ++i) {
        if (i > first && m_events[i - 1].out > m_events[i].in) {
            m_error = tr("Overlapping events in %1. Export each video track separately.").arg(name);
            return false;
        }
        classify(m_events[i]);
    }
    return true;
}

qint64 Edl::firstCut() const
{
    qint64 first = -1;
    for (const auto& item : m_events)
        if (!item.label.isEmpty() && (first < 0 || item.in < first)) first = item.in;
    return first;
}

} // namespace atk::timeline
