#include "annotation/AnnotationRenderer.h"

#include "annotation/AnnotationTransform.h"
#include "annotation/BrushTip.h"

#include <QFont>
#include <QFontMetricsF>
#include <QHash>
#include <QMutex>
#include <QPainter>
#include <QPainterPath>
#include <QPainterPathStroker>
#include <QTextLayout>
#include <QTransform>
#include <QtMath>

#include <algorithm>
#include <cmath>

namespace atk::annotation {
namespace {

QPointF toPainter(const QRectF& rect, const StrokePoint& p)
{
    return {rect.left() + qreal(p.x) * rect.width(), rect.top() + qreal(p.y) * rect.height()};
}

/// How each freehand tool turns pressure into width and opacity.
struct BrushShape {
    qreal minWidth = 1.0;    // radius factor at zero pressure
    qreal minOpacity = 1.0;  // alpha factor at zero pressure
    bool constantWidth = false;
    bool soft = false;
    bool grainy = false;
};

BrushShape brushShape(AnnotationTool tool)
{
    switch (tool) {
    case AnnotationTool::Pencil: return {0.35, 0.30, false, false, true};
    case AnnotationTool::Pen: return {0.12, 1.00, false, false, false};
    case AnnotationTool::Brush: return {0.25, 0.25, false, true, false};
    case AnnotationTool::Marker: return {1.00, 1.00, true, false, false};
    case AnnotationTool::Stamp: return {0.25, 0.35, false, false, false};
    default: return {};
    }
}

qreal mix(qreal a, qreal b, qreal t) { return a + (b - a) * t; }

/// Catmull-Rom point at t between p1 and p2.
QPointF catmullRom(const QPointF& p0, const QPointF& p1, const QPointF& p2, const QPointF& p3, qreal t)
{
    const qreal t2 = t * t;
    const qreal t3 = t2 * t;
    return 0.5 * ((2.0 * p1) + (-p0 + p2) * t + (2.0 * p0 - 5.0 * p1 + 4.0 * p2 - p3) * t2
                  + (-p0 + 3.0 * p1 - 3.0 * p2 + p3) * t3);
}

/// Convex hull of two circles as a fill path (round caps, round joins).
void addCapsule(QPainterPath& path, const QPointF& a, qreal ra, const QPointF& b, qreal rb)
{
    path.addEllipse(a, ra, ra);
    path.addEllipse(b, rb, rb);
    const QPointF d = b - a;
    const qreal length = std::hypot(d.x(), d.y());
    if (length <= std::abs(ra - rb) || length < 1e-6) return; // one circle contains the other
    const QPointF n(-d.y() / length, d.x() / length);
    QPolygonF quad;
    quad << a + n * ra << b + n * rb << b - n * rb << a - n * ra;
    path.addPolygon(quad);
    path.closeSubpath();
}

qreal distanceToSegment(const QPointF& p, const QPointF& a, const QPointF& b)
{
    const QPointF ab = b - a;
    const qreal len2 = QPointF::dotProduct(ab, ab);
    qreal t = len2 > 0.0 ? QPointF::dotProduct(p - a, ab) / len2 : 0.0;
    t = std::clamp(t, 0.0, 1.0);
    const QPointF closest = a + ab * t;
    return std::hypot(p.x() - closest.x(), p.y() - closest.y());
}

/// A rectangle's or ellipse's outline, turned by its rotation.
QPainterPath shapeOutline(const QRectF& rect, const AnnotationItem& item)
{
    const QRectF box = QRectF(toPainter(rect, item.points[0]), toPainter(rect, item.points[1])).normalized();
    QPainterPath outline;
    if (item.tool == AnnotationTool::Rectangle) outline.addRect(box);
    else outline.addEllipse(box);
    if (qFuzzyIsNull(item.rotation)) return outline;
    QTransform turn;
    turn.translate(box.center().x(), box.center().y());
    turn.rotate(item.rotation);
    turn.translate(-box.center().x(), -box.center().y());
    return turn.map(outline);
}

QRectF textRect(const QRectF& rect, const AnnotationItem& item)
{
    return AnnotationRenderer::layoutText(rect, item).bounds;
}

void paintStamp(QPainter& painter, const QRectF& rect, const AnnotationItem& item, const BrushTip& tip);

/// The tip scaled to fit `side` pixels and tinted with `color`. Imported tips
/// can be thousands of pixels across, and every stamp stroke needs its dab on
/// every repaint (each pen move, and every stroke of the frame when the frame
/// is redrawn), so the result is kept rather than rescaled each time. Export
/// threads render too, hence the lock; QImage copies are cheap and shared.
QImage tintedDab(const BrushTip& tip, int side, const QColor& color)
{
    static QMutex mutex;
    static QHash<QString, QImage> cache;
    constexpr int kMaxEntries = 64; // a handful of tips, sizes and colours in use
    const QString key = QStringLiteral("%1|%2|%3").arg(tip.id).arg(side).arg(color.rgba(), 8, 16);
    {
        QMutexLocker lock(&mutex);
        const auto it = cache.constFind(key);
        if (it != cache.constEnd()) return *it;
    }
    const QImage scaledMask = tip.mask.scaled(side, side, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    QImage dab(scaledMask.size(), QImage::Format_ARGB32_Premultiplied);
    for (int y = 0; y < dab.height(); ++y) {
        const uchar* m = scaledMask.constScanLine(y);
        auto* out = reinterpret_cast<QRgb*>(dab.scanLine(y));
        for (int x = 0; x < dab.width(); ++x) {
            const int a = m[x] * color.alpha() / 255;
            out[x] = qRgba(color.red() * a / 255, color.green() * a / 255, color.blue() * a / 255, a);
        }
    }
    QMutexLocker lock(&mutex);
    if (cache.size() >= kMaxEntries) cache.clear();
    cache.insert(key, dab);
    return dab;
}

/// The layer a stroke renders into: its bounds, cut to the painter's clip
/// (only the area being repainted, such as around the pen while drawing),
/// with the origin snapped so it lands on whole device pixels. The snap keeps
/// antialiasing and pencil grain identical however the area is cut.
QRect layerRect(const QPainter& painter, QRectF bounds, qreal dpr)
{
    if (painter.hasClipping()) bounds = bounds.intersected(painter.clipBoundingRect().adjusted(-2, -2, 2, 2));
    QRect rect = bounds.toAlignedRect();
    if (rect.isEmpty()) return {};
    int step = 1; // smallest step whose device size is whole (2 at 150%)
    for (int k = 1; k <= 8; ++k) {
        if (std::abs(k * dpr - std::round(k * dpr)) < 1e-6) {
            step = k;
            break;
        }
    }
    auto down = [step](int v) { return v >= 0 ? v / step * step : -((-v + step - 1) / step) * step; };
    rect.setLeft(down(rect.left()));
    rect.setTop(down(rect.top()));
    return rect;
}

/// The part of the painter's space its device covers. combinedTransform() maps
/// to device pixels, high-DPI scale included, but a widget reports its size in
/// logical pixels (an image in real ones). Mixing the two cuts live strokes off
/// partway across the viewer on a scaled display: halfway at 200%.
QRectF visibleArea(const QPainter& painter, const QRectF& bounds)
{
    const QPaintDevice* device = painter.device();
    if (!device) return bounds;
    bool invertible = false;
    const QTransform inverse = painter.combinedTransform().inverted(&invertible);
    if (!invertible) return bounds;
    const qreal scale = device->devType() == QInternal::Widget ? device->devicePixelRatioF() : 1.0;
    const QRectF deviceRect(0, 0, device->width() * scale, device->height() * scale);
    return bounds.intersected(inverse.mapRect(deviceRect).adjusted(-2, -2, 2, 2));
}

void paintFreehand(QPainter& painter, const QRectF& rect, const AnnotationItem& item)
{
    if (item.tool == AnnotationTool::Stamp) {
        const BrushTip tip = BrushTipRegistry::instance().find(item.brushId);
        if (tip.isValid()) {
            paintStamp(painter, rect, item, tip);
            return;
        }
        // The tip is not available (a set removed and no copy in the
        // project): draw a soft round brush rather than nothing.
        AnnotationItem fallback = item;
        fallback.tool = AnnotationTool::Brush;
        fallback.brushId.clear();
        paintFreehand(painter, rect, fallback);
        return;
    }
    const BrushShape shape = brushShape(item.tool);
    if (item.points.isEmpty()) return;
    // Layer covering the stroke, in device pixels so strokes stay crisp on
    // high-DPI displays.
    QRectF bounds = AnnotationRenderer::itemBounds(rect, item).adjusted(-2, -2, 2, 2);
    qreal dpr = 1.0;
    if (QPaintDevice* device = painter.device()) {
        dpr = std::max<qreal>(1.0, device->devicePixelRatioF());
        // Only the visible part needs a layer: at high zoom a stroke can be far
        // larger than the screen.
        bounds = visibleArea(painter, bounds);
    }
    const QRect clipped = layerRect(painter, bounds, dpr);
    if (clipped.isEmpty()) return;
    const QSize layerSize(std::max(1, qCeil(clipped.width() * dpr)), std::max(1, qCeil(clipped.height() * dpr)));
    // Hard cap so a pathological transform can never allocate gigabytes.
    if (qint64(layerSize.width()) * layerSize.height() > 64LL * 1024 * 1024) return;
    // While drawing, the layer is only the few pixels being repainted, but the
    // stroke can be thousands of samples long: smooth only what reaches it.
    const qreal reach = AnnotationRenderer::baseRadius(rect, item) + 4.0;
    const QVector<AnnotationRenderer::PathSample> path =
        AnnotationRenderer::smoothedPath(rect, item, QRectF(clipped).adjusted(-reach, -reach, reach, reach));

    QImage layer(layerSize, QImage::Format_ARGB32_Premultiplied);
    layer.setDevicePixelRatio(dpr);
    layer.fill(Qt::transparent);
    {
        QPainter lp(&layer);
        lp.setRenderHint(QPainter::Antialiasing, true);
        lp.translate(-clipped.topLeft());
        lp.setPen(Qt::NoPen);
        lp.setCompositionMode(QPainter::CompositionMode_Source);

        auto radiusAt = [&](qreal p) { return AnnotationRenderer::inkRadius(rect, item, p); };
        auto alphaAt = [&](qreal p) { return mix(shape.minOpacity, 1.0, p); };
        // Segments that cannot touch the layer change none of its pixels, so
        // skip building them.
        const QRectF layerBounds = QRectF(clipped).adjusted(-2, -2, 2, 2);
        auto reaches = [&](const QPointF& a, const QPointF& b, qreal radius) {
            return QRectF(a, b).normalized().adjusted(-radius, -radius, radius, radius).intersects(layerBounds);
        };

        // Soft brush: concentric passes, outer faint to inner full, so the
        // edge falls off. Each pass overwrites (Source), so they never stack.
        const qreal rings[] = {1.0, 0.82, 0.62};
        const qreal ringAlpha[] = {0.30, 0.65, 1.0};
        const int passes = shape.soft ? 3 : 1;
        for (int pass = 0; pass < passes; ++pass) {
            const qreal ringScale = shape.soft ? rings[pass] : 1.0;
            const qreal ringOpacity = shape.soft ? ringAlpha[pass] : 1.0;
            if (path.size() == 1) {
                QColor c = item.color;
                c.setAlphaF(c.alphaF() * alphaAt(path[0].pressure) * ringOpacity);
                lp.setBrush(c);
                const qreal r = radiusAt(path[0].pressure) * ringScale;
                lp.drawEllipse(path[0].position, r, r);
                continue;
            }
            for (int i = 1; i < path.size(); ++i) {
                const auto& a = path[i - 1];
                const auto& b = path[i];
                if (!reaches(a.position, b.position,
                             std::max(radiusAt(a.pressure), radiusAt(b.pressure)) * ringScale + 1.0))
                    continue;
                QPainterPath capsule;
                capsule.setFillRule(Qt::WindingFill);
                addCapsule(capsule, a.position, radiusAt(a.pressure) * ringScale, b.position,
                           radiusAt(b.pressure) * ringScale);
                QColor c = item.color;
                c.setAlphaF(c.alphaF() * alphaAt(0.5 * (a.pressure + b.pressure)) * ringOpacity);
                lp.setBrush(c);
                lp.drawPath(capsule);
            }
        }
    }

    if (shape.grainy) {
        // Paper grain: knock alpha back per pixel, deterministic per seed.
        constexpr float kStrength = 0.55f;
        const int grainX = qRound(clipped.left() * dpr);
        const int grainY = qRound(clipped.top() * dpr);
        for (int y = 0; y < layer.height(); ++y) {
            auto* line = reinterpret_cast<QRgb*>(layer.scanLine(y));
            for (int x = 0; x < layer.width(); ++x) {
                const QRgb px = line[x];
                if (qAlpha(px) == 0) continue;
                // Keyed to device position, not layer position, so a stroke
                // split by the eraser keeps exactly the grain it had.
                const float keep = 1.0f - kStrength * AnnotationRenderer::grain(x + grainX, y + grainY, item.textureSeed);
                line[x] = qRgba(int(qRed(px) * keep), int(qGreen(px) * keep), int(qBlue(px) * keep),
                                int(qAlpha(px) * keep));
            }
        }
    }

    painter.save();
    painter.setOpacity(painter.opacity() * item.opacity);
    painter.drawImage(QRectF(clipped), layer);
    painter.restore();
}

/// Repeats a brush tip along the stroke, like a Photoshop sampled brush:
/// dab size and opacity follow pressure, dabs are spaced by the tip's spacing
/// and build up within the stroke, and the whole stroke takes the item opacity.
void paintStamp(QPainter& painter, const QRectF& rect, const AnnotationItem& item, const BrushTip& tip)
{
    const QVector<AnnotationRenderer::PathSample> path = AnnotationRenderer::smoothedPath(rect, item);
    if (path.isEmpty()) return;
    QRectF bounds = AnnotationRenderer::itemBounds(rect, item).adjusted(-2, -2, 2, 2);
    qreal dpr = 1.0;
    if (QPaintDevice* device = painter.device()) {
        dpr = std::max<qreal>(1.0, device->devicePixelRatioF());
        bounds = visibleArea(painter, bounds);
    }
    const QRect clipped = layerRect(painter, bounds, dpr);
    if (clipped.isEmpty()) return;
    const QSize layerSize(std::max(1, qCeil(clipped.width() * dpr)), std::max(1, qCeil(clipped.height() * dpr)));
    if (qint64(layerSize.width()) * layerSize.height() > 64LL * 1024 * 1024) return;

    // The tip tinted at no more resolution than the largest dab needs.
    const qreal maxDiameter = 2.0 * AnnotationRenderer::inkRadius(rect, item, 1.0);
    const int side = std::clamp(qCeil(maxDiameter * dpr), 2, 1024);
    const QImage dab = tintedDab(tip, side, item.color);
    const qreal aspect = qreal(dab.width()) / std::max(1, dab.height());

    QImage layer(layerSize, QImage::Format_ARGB32_Premultiplied);
    layer.setDevicePixelRatio(dpr);
    layer.fill(Qt::transparent);
    {
        QPainter lp(&layer);
        lp.setRenderHint(QPainter::SmoothPixmapTransform, true);
        lp.translate(-clipped.topLeft());
        const QRectF layerBounds = QRectF(clipped).adjusted(-2, -2, 2, 2);
        // inkRadius() at each dab, without working out the brush's base size
        // again: a long stroke has many thousands of dabs.
        const qreal fullRadius = AnnotationRenderer::baseRadius(rect, item);
        const BrushShape shape = brushShape(item.tool);
        auto radiusAt = [&](qreal pressure) {
            return shape.constantWidth ? fullRadius
                                       : fullRadius * mix(shape.minWidth, 1.0, std::clamp(pressure, 0.0, 1.0));
        };
        auto stampAt = [&](const QPointF& at, qreal pressure) {
            const qreal diameter = 2.0 * radiusAt(pressure);
            // A dab is at most `diameter` across however it is rotated; one
            // that misses the layer changes nothing, so skip drawing it.
            if (!QRectF(at - QPointF(diameter, diameter), QSizeF(2 * diameter, 2 * diameter)).intersects(layerBounds))
                return;
            const QSizeF size = aspect >= 1.0 ? QSizeF(diameter, diameter / aspect) : QSizeF(diameter * aspect, diameter);
            lp.save();
            lp.translate(at);
            if (!qFuzzyIsNull(tip.angle)) lp.rotate(-tip.angle);
            lp.setOpacity(mix(0.35, 1.0, std::clamp(pressure, 0.0, 1.0)));
            lp.drawImage(QRectF(QPointF(-size.width() / 2.0, -size.height() / 2.0), size), dab);
            lp.restore();
        };
        // Walk the path, placing a dab every `spacing` diameters.
        stampAt(path[0].position, path[0].pressure);
        qreal carried = 0.0;
        for (int i = 1; i < path.size(); ++i) {
            const QPointF a = path[i - 1].position;
            const QPointF b = path[i].position;
            const qreal length = std::hypot(b.x() - a.x(), b.y() - a.y());
            qreal travelled = 0.0;
            for (;;) {
                const qreal t = travelled / std::max(length, 1e-9);
                const qreal pressure = mix(path[i - 1].pressure, path[i].pressure, std::clamp(t, 0.0, 1.0));
                const qreal step = std::max(0.5, tip.spacing * 2.0 * radiusAt(pressure));
                if (travelled + (step - carried) > length) {
                    carried += length - travelled;
                    break;
                }
                travelled += step - carried;
                carried = 0.0;
                const qreal u = travelled / std::max(length, 1e-9);
                stampAt(a + (b - a) * u, mix(path[i - 1].pressure, path[i].pressure, u));
            }
        }
    }
    painter.save();
    painter.setOpacity(painter.opacity() * item.opacity);
    painter.drawImage(QRectF(clipped), layer);
    painter.restore();
}

void paintShape(QPainter& painter, const QRectF& rect, const AnnotationItem& item)
{
    const QPointF a = toPainter(rect, item.points[0]);
    const QPointF b = toPainter(rect, item.points[1]);
    const qreal width = 2.0 * AnnotationRenderer::baseRadius(rect, item);
    painter.save();
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setOpacity(painter.opacity() * item.opacity);
    QPen pen(item.color, width, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
    painter.setPen(pen);
    painter.setBrush(Qt::NoBrush);
    switch (item.tool) {
    case AnnotationTool::Line:
        painter.drawLine(a, b);
        break;
    case AnnotationTool::Arrow: {
        QPainterPath arrow;
        arrow.moveTo(a);
        arrow.lineTo(b);
        const qreal angle = std::atan2(b.y() - a.y(), b.x() - a.x());
        const qreal head = std::max(width * 4.0, rect.height() * 0.02);
        for (qreal side : {-1.0, 1.0}) {
            const qreal theta = angle + M_PI + side * qDegreesToRadians(28.0);
            arrow.moveTo(b);
            arrow.lineTo(b + QPointF(std::cos(theta), std::sin(theta)) * head);
        }
        painter.drawPath(arrow);
        break;
    }
    case AnnotationTool::Rectangle:
    case AnnotationTool::Ellipse: {
        // Drawn in the shape's own turned frame so a rotated rectangle keeps
        // its round joins exactly as an upright one does.
        const QRectF box = QRectF(a, b).normalized();
        painter.translate(box.center());
        painter.rotate(item.rotation);
        const QRectF local(-box.width() / 2.0, -box.height() / 2.0, box.width(), box.height());
        if (item.tool == AnnotationTool::Rectangle) painter.drawRect(local);
        else painter.drawEllipse(local);
        break;
    }
    default:
        break;
    }
    painter.restore();
}

void paintText(QPainter& painter, const QRectF& rect, const AnnotationItem& item)
{
    const AnnotationRenderer::TextBlock block = AnnotationRenderer::layoutText(rect, item);
    QPainterPath path;
    for (const AnnotationRenderer::TextLine& line : block.lines)
        if (!line.text.isEmpty()) path.addText(line.baseline, block.font, line.text);
    painter.save();
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setOpacity(painter.opacity() * item.opacity);
    // A thin dark outline keeps text readable over any picture.
    const qreal outline = std::max<qreal>(1.0, block.font.pixelSize() / 10.0);
    painter.strokePath(path, QPen(QColor(0, 0, 0, 160), outline * 2, Qt::SolidLine, Qt::RoundCap,
                                  Qt::RoundJoin));
    painter.fillPath(path, item.color);
    painter.restore();
}

} // namespace

QFont AnnotationRenderer::textFont(const QRectF& imageRect, const AnnotationItem& item)
{
    QFont font;
    font.setPixelSize(std::max(6, qRound(item.size * 5.0 * imageRect.height())));
    font.setBold(true);
    return font;
}

AnnotationRenderer::TextBlock AnnotationRenderer::layoutText(const QRectF& imageRect, const AnnotationItem& item)
{
    TextBlock block;
    block.font = textFont(imageRect, item);
    if (item.points.isEmpty()) return block;
    const QPointF anchor = toPainter(imageRect, item.points.constFirst());
    const bool box = isBoxText(item);
    const qreal boxWidth = box ? std::max<qreal>(1.0, (item.points[1].x - item.points[0].x) * imageRect.width()) : 0.0;

    QString text = item.text;
    text.replace(QLatin1Char('\n'), QChar::LineSeparator);
    QTextLayout layout(text, block.font);
    QTextOption option;
    option.setWrapMode(box ? QTextOption::WrapAtWordBoundaryOrAnywhere : QTextOption::NoWrap);
    layout.setTextOption(option);
    layout.setCacheEnabled(true);
    layout.beginLayout();
    qreal y = 0.0;
    qreal widest = 0.0;
    for (;;) {
        QTextLine line = layout.createLine();
        if (!line.isValid()) break;
        line.setLineWidth(box ? boxWidth : 1.0e7);
        line.setPosition(QPointF(0.0, y));
        QString segment = text.mid(line.textStart(), line.textLength());
        while (!segment.isEmpty() && (segment.back() == QChar::LineSeparator || segment.back().isSpace()))
            segment.chop(1);
        block.lines.append({segment, anchor + QPointF(0.0, y + line.ascent()), line.naturalTextWidth()});
        widest = std::max(widest, line.naturalTextWidth());
        y += line.height();
    }
    layout.endLayout();
    // A box keeps the size it was drawn at, even before it is filled.
    const qreal boxHeight = box ? (item.points[1].y - item.points[0].y) * imageRect.height() : 0.0;
    block.bounds = QRectF(anchor, QSizeF(box ? boxWidth : widest, std::max(y, boxHeight)));
    return block;
}

qreal AnnotationRenderer::inkRadius(const QRectF& imageRect, const AnnotationItem& item, qreal pressure)
{
    const BrushShape shape = brushShape(item.tool);
    const qreal radius = baseRadius(imageRect, item);
    return shape.constantWidth ? radius : radius * mix(shape.minWidth, 1.0, std::clamp(pressure, 0.0, 1.0));
}

qreal AnnotationRenderer::baseRadius(const QRectF& imageRect, const AnnotationItem& item)
{
    return std::max<qreal>(0.5, 0.5 * item.size * imageRect.height());
}

qreal AnnotationRenderer::pathSpacing(const QRectF& imageRect, const AnnotationItem& item)
{
    return std::max<qreal>(2.0, baseRadius(imageRect, item) / 8.0);
}

QVector<AnnotationRenderer::PathSample> AnnotationRenderer::smoothedPath(const QRectF& imageRect,
                                                                         const AnnotationItem& item,
                                                                         const QRectF& area)
{
    QVector<PathSample> raw;
    raw.reserve(item.points.size());
    // Samples packed much closer than a wide brush's own size do not change its
    // outline but each costs a full-width shape to draw. One whose pressure has
    // moved on does change it, however close, and is kept. Choosing them walks
    // from the start, so adding to a stroke never changes the earlier choices.
    constexpr qreal kPressureStep = 0.04;
    const qreal spacing = pathSpacing(imageRect, item);
    const bool thin = spacing > 2.0;
    qreal travelled = 0.0;
    QPointF previous;
    for (qsizetype i = 0; i < item.points.size(); ++i) {
        const QPointF p = toPainter(imageRect, item.points[i]);
        if (i > 0) travelled += std::hypot(p.x() - previous.x(), p.y() - previous.y());
        previous = p;
        if (thin && i > 0 && i + 1 < item.points.size() && travelled < spacing
            && std::abs(qreal(item.points[i].pressure) - raw.constLast().pressure) < kPressureStep)
            continue;
        raw.append({p, qreal(item.points[i].pressure)});
        travelled = 0.0;
    }
    if (raw.size() < 3) return raw;

    QVector<PathSample> out;
    out.reserve(raw.size() * 2);
    out.append(raw.constFirst());
    for (int i = 0; i + 1 < raw.size(); ++i) {
        const QPointF p0 = raw[std::max(0, i - 1)].position;
        const QPointF p1 = raw[i].position;
        const QPointF p2 = raw[i + 1].position;
        const QPointF p3 = raw[std::min<int>(int(raw.size()) - 1, i + 2)].position;
        const qreal length = std::hypot(p2.x() - p1.x(), p2.y() - p1.y());
        // About one sample per 2 px (more for wide brushes) keeps curves round
        // without bloating.
        int steps = std::clamp(thin ? qCeil(length / spacing) : int(length / spacing), 1, 16);
        if (steps > 1 && !area.isNull()) {
            // The curve stays within the hull of its ends and control points,
            // so if that misses the area, so do the curve and its chord.
            const QPointF c1 = p1 + (p2 - p0) / 6.0;
            const QPointF c2 = p2 - (p3 - p1) / 6.0;
            const auto [minX, maxX] = std::minmax({p1.x(), p2.x(), c1.x(), c2.x()});
            const auto [minY, maxY] = std::minmax({p1.y(), p2.y(), c1.y(), c2.y()});
            if (maxX < area.left() || minX > area.right() || maxY < area.top() || minY > area.bottom()) steps = 1;
        }
        for (int s = 1; s <= steps; ++s) {
            const qreal t = qreal(s) / steps;
            out.append({catmullRom(p0, p1, p2, p3, t), mix(raw[i].pressure, raw[i + 1].pressure, t)});
        }
    }
    return out;
}

QRectF AnnotationRenderer::itemBounds(const QRectF& imageRect, const AnnotationItem& item)
{
    if (item.points.isEmpty()) return {};
    if (item.tool == AnnotationTool::Text) return textRect(imageRect, item);
    if (item.tool == AnnotationTool::Image)
        return transformBox(item, imageRect.size()).polygon().boundingRect().translated(imageRect.topLeft());
    if (!qFuzzyIsNull(item.rotation)) {
        const qreal pad = baseRadius(imageRect, item);
        return shapeOutline(imageRect, item).boundingRect().adjusted(-pad - 1, -pad - 1, pad + 1, pad + 1);
    }
    qreal minX = 1e18, minY = 1e18, maxX = -1e18, maxY = -1e18;
    for (const StrokePoint& p : item.points) {
        const QPointF q = toPainter(imageRect, p);
        minX = std::min(minX, q.x());
        minY = std::min(minY, q.y());
        maxX = std::max(maxX, q.x());
        maxY = std::max(maxY, q.y());
    }
    qreal pad = baseRadius(imageRect, item);
    if (item.tool == AnnotationTool::Arrow)
        pad = std::max(pad * 8.0 + 2.0, imageRect.height() * 0.02 + pad);
    if (item.tool == AnnotationTool::Stamp) pad *= 1.42; // a rotated square tip
    return QRectF(QPointF(minX, minY), QPointF(maxX, maxY)).adjusted(-pad - 1, -pad - 1, pad + 1, pad + 1);
}

bool AnnotationRenderer::hitTest(const QRectF& imageRect, const AnnotationItem& item,
                                 const QPointF& position, qreal tolerance)
{
    if (item.points.isEmpty()) return false;
    if (item.tool == AnnotationTool::Image) {
        if (!imageRect.contains(position) || item.image.isNull()) return false;
        const auto box = transformBox(item, imageRect.size());
        if (box.size.isEmpty()) return false;
        const auto p = box.toLocal(position - imageRect.topLeft());
        const qreal x = p.x() / box.size.width() + 0.5;
        const qreal y = p.y() / box.size.height() + 0.5;
        if (x < 0 || x >= 1 || y < 0 || y >= 1) return false;
        const QImage pixels = item.image.pixels();
        return qAlpha(pixels.pixel(int(x * pixels.width()), int(y * pixels.height()))) != 0;
    }
    const qreal reach = baseRadius(imageRect, item) + tolerance;
    if (!itemBounds(imageRect, item).adjusted(-tolerance, -tolerance, tolerance, tolerance).contains(position))
        return false;

    if (item.tool == AnnotationTool::Text)
        return textRect(imageRect, item).adjusted(-tolerance, -tolerance, tolerance, tolerance).contains(position);

    if (isFreehandTool(item.tool)) {
        if (item.points.size() == 1) {
            const QPointF c = toPainter(imageRect, item.points[0]);
            return std::hypot(position.x() - c.x(), position.y() - c.y()) <= reach;
        }
        for (int i = 1; i < item.points.size(); ++i) {
            if (distanceToSegment(position, toPainter(imageRect, item.points[i - 1]),
                                  toPainter(imageRect, item.points[i])) <= reach)
                return true;
        }
        return false;
    }

    const QPointF a = toPainter(imageRect, item.points[0]);
    const QPointF b = toPainter(imageRect, item.points[1]);
    if (item.tool == AnnotationTool::Line || item.tool == AnnotationTool::Arrow)
        return distanceToSegment(position, a, b) <= reach;

    const QPainterPath outline = shapeOutline(imageRect, item);
    QPainterPathStroker stroker;
    stroker.setWidth(2.0 * reach);
    return stroker.createStroke(outline).contains(position);
}

float AnnotationRenderer::grain(int x, int y, quint32 seed)
{
    // Small integer hash (PCG-style mix); cheap, stable across platforms.
    quint32 h = quint32(x) * 0x8da6b343u ^ quint32(y) * 0xd8163841u ^ seed * 0xcb1ab31fu;
    h ^= h >> 15;
    h *= 0x2c1b3c6du;
    h ^= h >> 12;
    h *= 0x297a2d39u;
    h ^= h >> 15;
    return float(h & 0xFFFFFFu) / float(0x1000000);
}

void AnnotationRenderer::paintItem(QPainter& painter, const QRectF& imageRect, const AnnotationItem& item)
{
    if (!isValidItem(item) || imageRect.isEmpty()) return;
    if (isFreehandTool(item.tool)) paintFreehand(painter, imageRect, item);
    else if (isShapeTool(item.tool)) paintShape(painter, imageRect, item);
    else if (item.tool == AnnotationTool::Text) paintText(painter, imageRect, item);
    else if (item.tool == AnnotationTool::Image) {
        const auto box = transformBox(item, imageRect.size());
        painter.save();
        painter.setClipRect(imageRect, Qt::IntersectClip);
        painter.setRenderHint(QPainter::SmoothPixmapTransform);
        painter.setOpacity(painter.opacity() * item.opacity);
        painter.translate(imageRect.topLeft() + box.center);
        painter.rotate(box.angle);
        painter.drawImage(QRectF(QPointF(-box.size.width() / 2, -box.size.height() / 2), box.size),
                          item.image.pixels());
        painter.restore();
    }
}

void AnnotationRenderer::paintFrame(QPainter& painter, const QRectF& imageRect, const FrameAnnotation& frame)
{
    for (const AnnotationItem& item : frame.items) paintItem(painter, imageRect, item);
}

void AnnotationRenderer::renderOnto(QImage& image, const FrameAnnotation& frame)
{
    if (image.isNull() || frame.isEmpty()) return;
    QPainter painter(&image);
    const qreal dpr = image.devicePixelRatio();
    paintFrame(painter, QRectF(QPointF(0, 0), QSizeF(image.size()) / dpr), frame);
}

} // namespace atk::annotation
