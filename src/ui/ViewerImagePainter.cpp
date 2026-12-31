#include "ui/ViewerImagePainter.h"
#include "core/ParallelRows.h"
#include "ui/DisplayColor.h"
#include "ui/DisplayTransform.h"

#include <QPainter>
#include <QThreadPool>

#include <algorithm>
#include <latch>
#include <vector>

namespace atk::ui {
namespace {

// Between half size and 1:1 an output pixel spans two or three input
// pixels per axis. Express the overlap in units of 1/256. Give the middle
// pixel the remainder so a flat colour always survives unchanged.
struct Coverage {
    int start;
    unsigned first;
    unsigned third;
};

std::vector<Coverage> coverage(int source, int target)
{
    std::vector<Coverage> weights(target);
    for (int i = 0; i < target; ++i) {
        const qint64 begin = qint64(i) * source;
        const int first = target - int(begin % target);
        const int third = std::max(0, source - first - target);
        const auto weight = [source](int overlap) {
            return unsigned((256LL * overlap + source / 2) / source);
        };
        weights[i] = {int(begin / target), weight(first), weight(third)};
    }
    return weights;
}

// Four 16-bit lanes let one integer multiply weight all four channels.
// 255 * 256 + 128 fits in each lane, including the rounding bias.
quint64 expand(QRgb pixel)
{
    return (pixel & 0x00ff00ffu) | (quint64(pixel & 0xff00ff00u) << 24);
}

QRgb average(quint64 sum)
{
    const quint64 rounded = (sum + 0x0080008000800080ull) >> 8;
    return QRgb((rounded & 0x00ff00ffu) | ((rounded >> 24) & 0xff00ff00u));
}

QRgb filter(const QRgb* pixels, qsizetype step, const Coverage& c)
{
    quint64 sum = expand(pixels[0]) * c.first + expand(pixels[step]) * (256 - c.first - c.third);
    if (c.third) sum += expand(pixels[2 * step]) * c.third;
    return average(sum);
}

// Reuse the destination allocation during playback. Larger reductions and
// other image formats use Qt's general area scaler instead.
void reduce(const QImage& source, const QSize& pixels, QImage& output)
{
    const int w = pixels.width(), h = pixels.height();
    const int sw = source.width(), sh = source.height();
    if (source.format() != QImage::Format_RGB32 || w >= sw || h >= sh
        || 2 * w < sw || 2 * h < sh) {
        output = source.scaled(pixels, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
        return;
    }

    if (output.size() != pixels || output.format() != QImage::Format_RGB32)
        output = QImage(pixels, QImage::Format_RGB32);
    if (output.isNull()) return;
    const auto* src = reinterpret_cast<const QRgb*>(source.constBits());
    const qsizetype stride = source.bytesPerLine() / sizeof(QRgb);
    auto* dst = reinterpret_cast<QRgb*>(output.bits());
    const bool half = sw == 2 * w && sh == 2 * h;
    const auto xs = half ? std::vector<Coverage>() : coverage(sw, w);
    const auto ys = half ? std::vector<Coverage>() : coverage(sh, h);

    // Each task owns distinct rows and one scratch scanline. Use available
    // threads only, join all tasks before returning the image to the painter.
    auto* pool = QThreadPool::globalInstance();
    const int bands = std::max(1, std::min({h, 16, pool->maxThreadCount(), 1 + sw * sh / 131072}));
    std::vector<QRgb> rows(half ? 0 : qsizetype(sw) * bands);
    std::latch done(bands);
    auto render = [&](int band) {
        for (int y = band * h / bands; y < (band + 1) * h / bands; ++y) {
            auto* row = dst + y * w;
            if (half) {
                const auto* a = src + 2 * y * stride;
                const auto* b = a + stride;
                for (int x = 0; x < w; ++x) {
                    const int i = 2 * x;
                    row[x] = average((expand(a[i]) + expand(a[i + 1])
                                    + expand(b[i]) + expand(b[i + 1])) * 64);
                }
            } else {
                auto* temp = rows.data() + band * sw;
                const auto* a = src + ys[y].start * stride;
                for (int x = 0; x < sw; ++x) temp[x] = filter(a + x, stride, ys[y]);
                for (int x = 0; x < w; ++x) row[x] = filter(temp + xs[x].start, 1, xs[x]);
            }
        }
        done.count_down();
    };
    for (int i = 1; i < bands; ++i) {
        if (!pool->tryStart([&, i] { render(i); })) render(i);
    }
    render(0);
    done.wait();
}

QRect pixelRect(const QRectF& target, qreal dpr)
{
    const QSize size = (target.size() * dpr).toSize();
    const QPointF half(size.width() / 2., size.height() / 2.);
    return {(target.center() * dpr - half).toPoint(), size};
}

// At magnification each display pixel overlaps at most two source cells
// per axis. Measure only the part beyond the first cell, in units of 1/65536.
// Keep positions relative to the entire picture, even for a panned crop.
struct Span {
    int index;
    unsigned second;
};

Span spanAt(int pixel, int source, int target)
{
    // Preserve centre sampling for an exceptional reduction that could not
    // use the bounded reduction buffer, or a compressed pixel aspect ratio.
    if (target < source) return {int((2LL * pixel + 1) * source / (2LL * target)), 0};
    const qint64 begin = qint64(pixel) * source;
    const int overlap = std::max(0, int(begin % target) - (target - source));
    return {int(begin / target), unsigned((65536LL * overlap + source / 2) / source)};
}

// Keep the horizontal sums unrounded. Even a 16-bit channel fits in 32
// bits until the vertical weights are applied.
struct Area {
    unsigned x, y;

    unsigned channel(unsigned a, unsigned b, unsigned c, unsigned d) const
    {
        const quint64 top = a * (65536 - x) + b * x;
        const quint64 bottom = c * (65536 - x) + d * x;
        return unsigned((top * (65536 - y) + bottom * y + 0x80000000ull) >> 32);
    }

    QRgb mix(QRgb a, QRgb b, QRgb c, QRgb d) const
    {
        return qRgba(channel(qRed(a), qRed(b), qRed(c), qRed(d)),
                     channel(qGreen(a), qGreen(b), qGreen(c), qGreen(d)),
                     channel(qBlue(a), qBlue(b), qBlue(c), qBlue(d)),
                     channel(qAlpha(a), qAlpha(b), qAlpha(c), qAlpha(d)));
    }

    QRgba64 mix(QRgba64 a, QRgba64 b, QRgba64 c, QRgba64 d) const
    {
        return QRgba64::fromRgba64(channel(a.red(), b.red(), c.red(), d.red()),
                                   channel(a.green(), b.green(), c.green(), d.green()),
                                   channel(a.blue(), b.blue(), c.blue(), d.blue()), 65535);
    }
};

template<typename Pixel>
bool magnify(const QImage& source, const QRect& picture, const QRect& bounds, bool flipped,
             QImage& output)
{
    if (output.size() != bounds.size() || output.format() != source.format())
        output = QImage(bounds.size(), source.format());
    if (output.isNull()) return false;

    const auto* src = reinterpret_cast<const Pixel*>(source.constBits());
    const qsizetype stride = source.bytesPerLine() / sizeof(Pixel);
    auto* dst = reinterpret_cast<Pixel*>(output.bits());
    const int w = bounds.width();
    std::vector<Span> xs(w);
    for (int x = 0; x < w; ++x) {
        const int column = x + bounds.left() - picture.left();
        xs[x] = spanAt(flipped ? picture.width() - 1 - column : column,
                       source.width(), picture.width());
    }
    parallelRows(output.rect(), [&](int from, int until) {
        for (int y = from; y < until; ++y) {
            const Span sy = spanAt(y + bounds.top() - picture.top(), source.height(), picture.height());
            const auto* row = src + sy.index * stride;
            const auto* next = sy.second ? row + stride : row;
            auto* out = dst + qsizetype(y) * w;
            for (int x = 0; x < w; ++x) {
                const Span sx = xs[x];
                const int i = sx.index;
                if (!sx.second && !sy.second) {
                    out[x] = row[i];
                    continue;
                }
                const int j = sx.second ? i + 1 : i;
                out[x] = Area{sx.second, sy.second}.mix(row[i], row[j], next[i], next[j]);
            }
        }
    });
    return true;
}

} // namespace

void ViewerImagePainter::blit(QPainter& painter, const QRectF& target, const QImage& source,
                              qreal zoomRatio, bool flipped)
{
    // QPainter's smooth transform samples only neighbouring pixels. On a
    // reduction that can miss whole lines. Filter the original into the actual
    // device pixels once, including on fractional-scale displays.
    const qreal dpr = painter.device()->devicePixelRatioF();
    const QSize pixels = (target.size() * dpr).toSize();
    // Bound the extra buffer when panning over a very large image.
    constexpr qint64 maxPixels = 16 * 1024 * 1024;
    if (zoomRatio < 1.0 && !pixels.isEmpty() && pixels != source.size()
        && qint64(pixels.width()) * pixels.height() <= maxPixels) {
        if (m_sourceKey != source.cacheKey() || m_reduced.size() != pixels) {
            reduce(source, pixels, m_reduced);
            m_sourceKey = source.cacheKey();
        }
    } else {
        m_reduced = {};
    }

    // Blit the reduction 1:1. Snap integer zooms to the device grid so a
    // half-pixel margin or a fractional pan never blurs the original.
    const bool reduced = !m_reduced.isNull();
    QRectF destination = target;
    if (reduced) {
        destination.setSize(QSizeF(pixels) / dpr);
        destination.moveCenter(target.center());
    } else if (zoomRatio >= 1.0) {
        const QRect picture = pixelRect(target, dpr);
        destination = QRectF(QPointF(picture.topLeft()) / dpr, QSizeF(pixels) / dpr);
    }
    painter.save();
    painter.setRenderHint(QPainter::SmoothPixmapTransform, !reduced && zoomRatio < 1.0);
    if (flipped) {
        painter.translate(destination.left() + destination.right(), 0.0);
        painter.scale(-1.0, 1.0);
    }
    painter.drawImage(destination, reduced ? m_reduced : source);
    painter.restore();
}

bool ViewerImagePainter::drawPrecise(QPainter& painter, const QRectF& target, const QImage& source,
                                    qreal zoomRatio, bool flipped, const QSize& viewport,
                                    const DisplayMapping& mapping)
{
    // Do not let a 32-bit backing store round the frame before the monitor
    // transform. Dither in physical output pixels, even on a scaled desktop.
    const qreal dpr = painter.device()->devicePixelRatioF();
    const QRect screen(QPoint(), (QSizeF(viewport) * dpr).toSize());
    const QRect picture = pixelRect(target, dpr);
    const QSize size = picture.size();
    const QRect bounds = screen.intersected(picture);
    if (bounds.isEmpty()) return true;
    const QImage* input = &source;
    const bool direct = !flipped && bounds == picture
        && (size == source.size() || size == source.size() * 2);
    if (direct) {
        m_preciseStage = {};
        m_reduced = {};
    } else {
        // Area filtering for reductions, then crop and/or mirror at native
        // precision. Limit scratch storage to the visible part when zoomed.
        const bool shrink = zoomRatio < 1.0 && size != source.size()
            && qint64(size.width()) * size.height() <= 16 * 1024 * 1024;
        if (shrink) {
            if (m_sourceKey != source.cacheKey() || m_reduced.size() != size) {
                m_reduced = source.scaled(size, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
                m_sourceKey = source.cacheKey();
            }
            if (m_reduced.format() != QImage::Format_RGBX64) return false;
            input = &m_reduced;
        } else {
            m_reduced = {};
        }
        if (flipped || bounds != picture || input->size() != size) {
            if (!magnify<QRgba64>(*input, picture, bounds, flipped, m_preciseStage)) return false;
            input = &m_preciseStage;
        }
    }
    if (m_display.size() != bounds.size() || m_display.format() != QImage::Format_RGB32)
        m_display = QImage(bounds.size(), QImage::Format_RGB32);
    if (m_display.isNull()) return false;
    m_display.setDevicePixelRatio(dpr);
    const auto convert = [&](const QRect& area, const DisplayTransform* transform) {
        return DisplayTransform::convertPrecise(*input, m_display, area, mapping.gamma24,
                                                transform, bounds.topLeft());
    };
    QRegion remaining(m_display.rect());
    for (const auto& region : mapping.regions) {
        const QRect area = region.pixels.intersected(bounds).translated(-bounds.topLeft());
        if (area.isEmpty()) continue;
        if (!convert(area, region.transform.get())) return false;
        remaining -= area;
    }
    for (const auto& area : remaining)
        if (!convert(area, nullptr)) return false;
    painter.drawImage(QPointF(bounds.topLeft()) / dpr, m_display);
    return true;
}

void ViewerImagePainter::drawForDisplay(QPainter& painter, const QRectF& target, const QImage& source,
                                       qreal zoomRatio, bool flipped, const QSize& viewport,
                                       const DisplayMapping& mapping)
{
    if (source.format() == QImage::Format_RGBX64) {
        if (drawPrecise(painter, target, source, zoomRatio, flipped, viewport, mapping)) return;
        // A failed scratch allocation must never leave an old frame onscreen.
        const auto fallback = source.convertToFormat(QImage::Format_RGB32);
        if (!fallback.isNull())
            drawForDisplay(painter, target, fallback, zoomRatio, flipped, viewport, mapping);
        return;
    }
    m_preciseStage = {};
    const auto original = [&] {
        m_display = {};
        blit(painter, target, source, zoomRatio, flipped);
    };
    if (source.isNull()) return;
    const auto dpr = painter.device()->devicePixelRatioF();
    const QRect pixels = pixelRect(target, dpr);
    const bool fractional = zoomRatio >= 1.0
        && (pixels.width() % source.width() || pixels.height() % source.height());
    if (!fractional && mapping.isEmpty()) return original();
    const QRectF picture(target.topLeft() * dpr, target.size() * dpr);
    const QRect screen(QPoint(), (QSizeF(viewport) * dpr).toSize());
    const bool direct = !flipped && source.format() == QImage::Format_RGB32
        && picture == QRectF(screen) && source.size() == screen.size();
    // Rounding a positive half-pixel to a new origin can leave the image
    // starting at -0.5 in scratch space. Qt then rounds in the opposite
    // direction. Include both edges and keep the original sampling phase.
    const QRect bounds = (fractional ? pixels : picture.toAlignedRect().adjusted(-1, -1, 1, 1))
                             .intersected(screen);
    if (bounds.isEmpty()) return;
    const auto firstRegion = std::find_if(mapping.regions.cbegin(), mapping.regions.cend(),
        [&](const auto& part) { return part.pixels.intersects(bounds); });
    const bool manual = firstRegion != mapping.regions.cend();
    if (!fractional && !mapping.gamma24 && !manual) return original();

    // Only integer enlargement commutes with the monitor colour transform.
    if (!fractional && zoomRatio > 1.0 && source.format() == QImage::Format_RGB32
        && qint64(source.width()) * source.height() < qint64(bounds.width()) * bounds.height()
        && (!manual || firstRegion->pixels.contains(bounds))) {
        if (m_display.size() != source.size() || m_display.format() != source.format())
            m_display = QImage(source.size(), source.format());
        if (!DisplayTransform::convert(source, m_display, source.rect(), mapping.gamma24,
                                       manual ? firstRegion->transform.get() : nullptr))
            return original();
        m_display.setDevicePixelRatio(source.devicePixelRatio());
        return blit(painter, target, m_display, zoomRatio, flipped);
    }

    // Only rasterise the visible picture, even for a very large zoom. Keep
    // letterbox, tracing paper, annotations and counters out of the transform.
    const QPointF origin = QPointF(bounds.topLeft()) / dpr;
    if (fractional) {
        m_reduced = {};
        const auto input = source.format() == QImage::Format_RGB32
            ? source : source.convertToFormat(QImage::Format_ARGB32_Premultiplied);
        if (input.isNull() || !magnify<QRgb>(input, pixels, bounds, flipped, m_display))
            return original();
        m_display.setDevicePixelRatio(dpr);
    } else {
        const bool opaque = picture == QRectF(screen) && source.format() == QImage::Format_RGB32;
        const auto format = opaque ? QImage::Format_RGB32 : QImage::Format_ARGB32_Premultiplied;
        if (m_display.size() != bounds.size() || m_display.format() != format)
            m_display = QImage(bounds.size(), format);
        if (m_display.isNull()) return original();
        m_display.setDevicePixelRatio(dpr);
        if (!direct) {
            if (!opaque) m_display.fill(Qt::transparent);
            QPainter stage(&m_display);
            stage.translate(-origin);
            blit(stage, target, source, zoomRatio, flipped);
        }
    }
    const auto& input = direct ? source : m_display;
    QRegion remaining(m_display.rect());
    for (const auto& region : mapping.regions) {
        const QRect area = region.pixels.intersected(bounds).translated(-bounds.topLeft());
        if (area.isEmpty()) continue;
        if (!DisplayTransform::convert(input, m_display, area, mapping.gamma24, region.transform.get()))
            return original();
        remaining -= area;
    }
    // On ACM displays Windows receives sRGB. Apply only the input curve.
    if (direct || mapping.gamma24) {
        for (const auto& area : remaining) {
            if (!DisplayTransform::convert(input, m_display, area, mapping.gamma24, nullptr))
                return original();
        }
    }
    painter.drawImage(origin, m_display);
}

} // namespace atk::ui
