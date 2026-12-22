#include "export/ExportBurnInRenderer.h"
#include "annotation/AnnotationRenderer.h"
#include "timeline/Bookmark.h"
#include "timeline/Timecode.h"
#include <QFontMetrics>
#include <QHash>
#include <utility>
#include <QPainter>
#include <algorithm>

namespace atk::exporter {

QString ExportBurnInRenderer::frameNumberText(qint64 frame)
{
    return QStringLiteral("FRAME %1").arg(frame + 1);
}

QString ExportBurnInRenderer::bookmarkTitle(const ExportBookmark& bookmark)
{
    return bookmark.name.trimmed().isEmpty() ? QStringLiteral("Bookmark") : bookmark.name.trimmed();
}

QString ExportBurnInRenderer::bookmarkFrameText(const ExportBookmark& bookmark)
{
    return bookmark.range && bookmark.endFrame > bookmark.startFrame
        ? QStringLiteral("Frames %1–%2").arg(bookmark.startFrame + 1).arg(bookmark.endFrame + 1)
        : QStringLiteral("Frame %1").arg(bookmark.startFrame + 1);
}

QVector<ExportBookmark> ExportBurnInRenderer::activeBookmarks(const ExportSpec& spec, qint64 frame)
{
    QVector<ExportBookmark> active;
    for (const auto& bookmark : spec.bookmarks) {
        const bool applies = bookmark.range
            ? frame >= bookmark.startFrame && frame <= bookmark.endFrame
            : frame == bookmark.startFrame;
        if (applies) active.push_back(bookmark);
    }
    std::sort(active.begin(), active.end(), [](const auto& left, const auto& right) {
        return left.startFrame != right.startFrame ? left.startFrame < right.startFrame : left.id < right.id;
    });
    active.erase(std::unique(active.begin(), active.end(), [](const auto& a, const auto& b) {
        return a.id == b.id;
    }), active.end());
    return active;
}

QRect ExportBurnInRenderer::frameNumberBounds(const QSize& size)
{
    const int margin = std::max(8, size.height() / 54);
    const int availableWidth = std::max(1, size.width() - margin * 2);
    const int availableHeight = std::max(1, size.height() - margin * 2);
    return {margin, margin, std::min(availableWidth, std::max(130, size.height() / 5)),
            std::min(availableHeight, std::max(34, size.height() / 18))};
}

QRect ExportBurnInRenderer::bookmarkBounds(const QSize& size)
{
    const int margin = std::max(8, size.height() / 54);
    return {margin, size.height() * 2 / 3,
            std::min(std::max(1, size.width() - margin * 2), std::max(280, size.width() * 2 / 5)),
            std::max(1, size.height() / 3 - margin)};
}

const annotation::FrameAnnotation* ExportBurnInRenderer::annotationFor(const ExportSpec& spec, qint64 frame)
{
    if ((!spec.burnIns.annotations && !spec.burnIns.annotationNotes) || spec.comparison) return nullptr;
    const auto& frames = spec.annotations.frames();
    // The latest annotated frame at or before this one...
    auto it = frames.upperBound(frame);
    if (it == frames.cbegin()) return nullptr;
    --it;
    // ...counts if it is this frame, or still within the hold.
    const qint64 hold = std::max(0, spec.burnIns.annotationHoldFrames);
    if (frame - it.key() > hold) return nullptr;
    const annotation::FrameAnnotation& found = it.value();
    const bool shows = (spec.burnIns.annotations && found.hasDrawings())
        || (spec.burnIns.annotationNotes && !found.notes.isEmpty());
    return shows ? &found : nullptr;
}

bool ExportBurnInRenderer::freezesOn(const ExportSpec& spec, qint64 frame)
{
    if (spec.burnIns.annotationFreezeFrames <= 0) return false;
    const annotation::FrameAnnotation* shown = annotationFor(spec, frame);
    return shown && shown->frame == frame;
}

QVector<ExportBurnInRenderer::ScheduledFrame> ExportBurnInRenderer::videoSchedule(const ExportSpec& spec)
{
    QVector<ScheduledFrame> schedule;
    const qint64 total = spec.frameCount();
    const qint64 freeze = std::clamp(spec.burnIns.annotationFreezeFrames, 0, 240);
    schedule.reserve(qsizetype(std::max<qint64>(0, total)));
    for (qint64 n = 0; n < total; ++n) {
        const qint64 frame = spec.exportStartFrame() + n;
        schedule.append({frame, false});
        if (freeze > 0 && freezesOn(spec, frame))
            for (qint64 k = 0; k < freeze; ++k) schedule.append({frame, true});
    }
    return schedule;
}

qint64 ExportBurnInRenderer::samplesAtFrame(qint64 n, media::FrameRate rate, int sampleRate)
{
    if (rate.numerator <= 0) return 0;
    return (n * rate.denominator * sampleRate + rate.numerator / 2) / rate.numerator;
}

QByteArray ExportBurnInRenderer::scheduleAudio(const QByteArray& sourcePcm, const QVector<ScheduledFrame>& schedule,
                                               media::FrameRate rate, int sampleRate, int bytesPerSample)
{
    const qint64 outSamples = samplesAtFrame(schedule.size(), rate, sampleRate);
    QByteArray out(qsizetype(outSamples * bytesPerSample), '\0');
    qint64 sourceIndex = 0; // source frames consumed so far
    for (qsizetype j = 0; j < schedule.size(); ++j) {
        const qint64 outStart = samplesAtFrame(j, rate, sampleRate);
        const qint64 outLength = samplesAtFrame(j + 1, rate, sampleRate) - outStart;
        if (schedule[j].repeat) continue; // silence while the picture is frozen
        const qint64 srcStart = samplesAtFrame(sourceIndex, rate, sampleRate);
        const qint64 srcLength = samplesAtFrame(sourceIndex + 1, rate, sampleRate) - srcStart;
        ++sourceIndex;
        const qint64 bytes = std::min(outLength, srcLength) * bytesPerSample;
        const qint64 from = srcStart * bytesPerSample;
        const qint64 available = std::max<qint64>(0, std::min<qint64>(bytes, sourcePcm.size() - from));
        if (available > 0)
            std::copy_n(sourcePcm.constData() + from, available, out.data() + outStart * bytesPerSample);
    }
    return out;
}

QRect ExportBurnInRenderer::noteBounds(const QSize& size)
{
    // Bottom right, beside the bookmark cards (bottom left), so both fit.
    const int margin = std::max(8, size.height() / 54);
    const int width = std::min(std::max(1, size.width() - margin * 2), std::max(280, size.width() * 2 / 5));
    return {size.width() - margin - width, size.height() / 2, width, std::max(1, size.height() / 2 - margin)};
}

// Video/sequence holds use a bounded window. Each reviewer keeps their own
// latest instruction. Preserve both the original stacking order and the
// actual source number of any held comments.
static QVector<annotation::FrameAnnotation> heldReviews(const ExportSpec& spec, qint64 frame)
{
    if (spec.comparison || (!spec.burnIns.annotations && !spec.burnIns.annotationNotes)) return {};
    if (spec.burnIns.annotationHoldFrames <= 0) {
        if (auto* own = ExportBurnInRenderer::annotationFor(spec, frame)) return {*own};
        return {};
    }
    const auto& data = spec.annotations.frames();
    const auto begin = data.lowerBound(std::max<qint64>(0, frame - spec.burnIns.annotationHoldFrames));
    const auto end = data.upperBound(frame);
    QHash<QString, qint64> latest;
    for (auto it = begin; it != end; ++it) {
        for (const auto& item : it->items) latest.insert(item.author, it.key());
        for (const auto& note : it->notes) latest.insert(note.author, it.key());
    }
    QVector<annotation::FrameAnnotation> result;
    for (auto it = begin; it != end; ++it) {
        auto shown = *it;
        const auto superseded = [&](const auto& item) { return latest.value(item.author) != it.key(); };
        shown.items.removeIf(superseded);
        shown.notes.removeIf(superseded);
        if (!shown.isEmpty()) result.append(std::move(shown));
    }
    return result;
}

void ExportBurnInRenderer::apply(QImage& image, const ExportSpec& spec, qint64 frame)
{
    if (!spec.burnIns.enabled() || image.isNull()) return;
    QPainter painter(&image);
    painter.setRenderHint(QPainter::Antialiasing);
    const int unit = std::max(4, image.height() / 180);
    QFont font = painter.font();
    font.setPixelSize(std::max(14, image.height() / 42));
    painter.setFont(font);

    // Tracing paper over the picture, under everything drawn on it.
    const QSize contentSize = spec.contentSize().isEmpty() ? image.size() : spec.contentSize();
    if (spec.burnIns.tracingPaperPercent > 0 && !spec.comparison)
        painter.fillRect(QRect(QPoint(0, 0), contentSize),
                         QColor(255, 255, 255, std::clamp(spec.burnIns.tracingPaperPercent, 0, 100) * 255 / 100));

    // Drawings go on the picture first, so labels stay readable on top. The
    // content rect excludes the even-size padding of video output.
    const auto reviews = heldReviews(spec, frame);
    QStringList captions;
    for (const auto& drawn : reviews) {
        if (spec.burnIns.annotations && drawn.hasDrawings()) {
            painter.save();
            annotation::AnnotationRenderer::paintFrame(painter, QRectF(QPointF(0, 0), QSizeF(contentSize)), drawn);
            painter.restore();
        }
        if (!spec.burnIns.annotationNotes || drawn.notes.isEmpty()) continue;
        captions << QStringLiteral("Frame %1  ·  %2").arg(drawn.frame + 1)
                     .arg(timeline::timecode::fromFrame(drawn.frame, spec.sourceA.metadata.frameRate));
        for (const auto& note : drawn.notes) {
            const QString author = note.author.trimmed();
            captions << (author.isEmpty() ? note.text.trimmed() : author + QStringLiteral(": ") + note.text.trimmed())
                     + (note.resolved ? QStringLiteral("  ✓") : QString());
        }
    }
    if (!captions.isEmpty()) {
        const QRect safe = noteBounds(image.size());
        const QString text = captions.join(QLatin1Char('\n'));
        const QRect measure = QFontMetrics(font).boundingRect(
            QRect(0, 0, safe.width() - unit * 8, safe.height()), Qt::TextWordWrap, text);
        const int cardHeight = std::min(safe.height(), measure.height() + unit * 6);
        const QRect card(safe.left(), safe.bottom() - cardHeight + 1, safe.width(), cardHeight);
        painter.setPen(Qt::NoPen);
        painter.setBrush(QColor(0, 0, 0, 190));
        painter.drawRoundedRect(card, unit * 2, unit * 2);
        painter.fillRect(QRect(card.left(), card.top() + unit * 2, unit, card.height() - unit * 4),
                         QColor(255, 96, 64)); // the timeline's drawn-frame colour
        painter.setPen(Qt::white);
        painter.drawText(card.adjusted(unit * 4, unit * 2, -unit * 3, -unit * 2),
                         Qt::AlignLeft | Qt::AlignVCenter | Qt::TextWordWrap, text);
    }
    if (spec.burnIns.frameNumber) {
        const QRect badge = frameNumberBounds(image.size());
        painter.setPen(Qt::NoPen); painter.setBrush(QColor(0, 0, 0, 185));
        painter.drawRoundedRect(badge, unit * 2, unit * 2);
        painter.setPen(Qt::white);
        painter.drawText(badge.adjusted(unit * 3, 0, -unit * 3, 0), Qt::AlignVCenter | Qt::AlignLeft,
                         frameNumberText(frame));
    }
    if (!spec.burnIns.bookmarkLabels && !spec.burnIns.bookmarkNotes) return;
    const auto active = activeBookmarks(spec, frame);
    QRect safe = bookmarkBounds(image.size());
    int bottom = safe.bottom();
    int hidden = 0;
    for (auto it = active.crbegin(); it != active.crend(); ++it) {
        QStringList lines;
        if (spec.burnIns.bookmarkLabels)
            lines << bookmarkTitle(*it) << bookmarkFrameText(*it);
        if (spec.burnIns.bookmarkNotes && !it->note.trimmed().isEmpty()) lines << it->note.trimmed();
        if (lines.isEmpty()) continue;
        const int cardHeight = std::min(safe.height(), std::max(unit * 12,
            QFontMetrics(font).boundingRect(QRect(0, 0, safe.width() - unit * 8, safe.height()),
                Qt::TextWordWrap, lines.join(QLatin1Char('\n'))).height() + unit * 6));
        if (bottom - cardHeight + 1 < safe.top()) { ++hidden; continue; }
        QRect card(safe.left(), bottom - cardHeight + 1, safe.width(), cardHeight);
        painter.setPen(Qt::NoPen); painter.setBrush(QColor(0, 0, 0, 190));
        painter.drawRoundedRect(card, unit * 2, unit * 2);
        QColor accent = timeline::bookmarkColor(it->colorIndex);
        if (!accent.isValid()) accent = QColor(150, 160, 175);
        painter.fillRect(QRect(card.left(), card.top() + unit * 2, unit, card.height() - unit * 4), accent);
        painter.setPen(Qt::white);
        painter.drawText(card.adjusted(unit * 4, unit * 2, -unit * 3, -unit * 2),
                         Qt::AlignLeft | Qt::AlignVCenter | Qt::TextWordWrap,
                         lines.join(QLatin1Char('\n')));
        bottom = card.top() - unit * 2;
    }
    if (hidden > 0) {
        painter.setPen(Qt::white);
        painter.drawText(QRect(safe.left(), safe.top(), safe.width(), unit * 5), Qt::AlignLeft,
                         QStringLiteral("+%1 more").arg(hidden));
    }
}

} // namespace atk::exporter
