#include "ui/ViewerImagePainter.h"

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

} // namespace

void ViewerImagePainter::draw(QPainter& painter, const QRectF& target, const QImage& source,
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

    // Blit the filtered result 1:1. Don't filter it again at a fractional
    // origin. Keep the original pixel-inspection behaviour above 100%.
    const bool reduced = !m_reduced.isNull();
    QRectF destination = target;
    if (reduced) {
        destination.setSize(QSizeF(pixels) / dpr);
        destination.moveCenter(target.center());
    }
    painter.save();
    painter.setRenderHint(QPainter::SmoothPixmapTransform, !reduced && zoomRatio <= 1.0);
    if (flipped) {
        painter.translate(target.left() + target.right(), 0.0);
        painter.scale(-1.0, 1.0);
    }
    painter.drawImage(destination, reduced ? m_reduced : source);
    painter.restore();
}

} // namespace atk::ui
