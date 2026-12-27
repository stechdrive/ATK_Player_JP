#include "ui/DisplayTransform.h"
#include "core/ParallelRows.h"

#include <QColorSpace>
#include <QColorTransform>
#include <QRgba64>
#include <QtEndian>
#include <QtGui/qrgbafloat.h>

#include <algorithm>
#include <cmath>
#include <limits>

namespace atk::ui {
namespace {

const std::array<uchar, 256>& sRgbCodes()
{
    static const auto codes = [] {
        std::array<uchar, 256> result{};
        for (int i = 0; i < 256; ++i) {
            const double linear = std::pow(i / 255., 2.4);
            const double encoded = linear <= 0.0031308 ? 12.92 * linear
                : 1.055 * std::pow(linear, 1. / 2.4) - 0.055;
            result[i] = static_cast<uchar>(qRound(255. * encoded));
        }
        return result;
    }();
    return codes;
}

// Rank the least crowded point on a torus at each step. Small deterministic
// tie breaks give dispersed dots without long diagonal lines or frame noise.
constexpr int kTile = 32;
using DitherTile = std::array<std::array<unsigned, kTile>, kTile>;
const DitherTile& ditherTile()
{
    static const auto tile = [] {
        DitherTile result{};
        std::array<float, kTile * kTile> density{};
        quint32 seed = 1;
        for (auto& v : density) {
            seed = 1664525u * seed + 1013904223u;
            v = float(seed >> 16) * 1.e-8f;
        }
        std::array<float, 9> kernel{};
        for (int i = -4; i <= 4; ++i) kernel[i + 4] = std::exp(-float(i * i) / 4.f);
        constexpr int count = kTile * kTile;
        for (int rank = 0; rank < count; ++rank) {
            const auto point = std::min_element(density.begin(), density.end());
            const int i = int(point - density.begin());
            const int x = i % kTile, y = i / kTile;
            result[y][x] = (2 * rank + 1) * 257 / (2 * count);
            *point = std::numeric_limits<float>::infinity();
            for (int dy = -4; dy <= 4; ++dy) {
                const int row = ((y + dy + kTile) % kTile) * kTile;
                for (int dx = -4; dx <= 4; ++dx)
                    density[row + (x + dx + kTile) % kTile] += kernel[dy + 4] * kernel[dx + 4];
            }
        }
        return result;
    }();
    return tile;
}

QRgb dither(QRgba64 p, unsigned threshold)
{
    // A common threshold preserves neutral greys. Exact multiples of 257
    // survive all thresholds, including full black and full white.
    return qRgb((p.red() + threshold) / 257, (p.green() + threshold) / 257,
                (p.blue() + threshold) / 257);
}

struct InputCurves {
    std::array<float, 65536> srgb, gamma;
    std::array<quint16, 65536> gammaToSrgb;
    InputCurves()
    {
        for (int i = 0; i < 65536; ++i) {
            const double v = i / 65535.;
            const double linear = std::pow(v, 2.4);
            gamma[i] = float(linear);
            srgb[i] = float(v <= 0.04045 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4));
            const double encoded = linear <= 0.0031308 ? 12.92 * linear : 1.055 * v - 0.055;
            gammaToSrgb[i] = quint16(qRound(65535. * encoded));
        }
    }
};

} // namespace

struct DisplayTransform::Precise {
    // Three contiguous ranges of linear light. Increase the sampling density
    // 16-fold below 1/64 and 256-fold below 1/4096 to resolve deep shadows.
    static constexpr int darkOffset = 16 * (256 - 16);
    static constexpr int brightOffset = darkOffset + 1024 * (16 - 1);
    static constexpr int last = 65536 + brightOffset;
    using Curve = std::array<quint16, last + 1>;
    Curve red{}, green{}, blue{};
    struct Column { float r, g, b; };
    Column r, g, b;

    static float position(float x)
    {
        return std::min(x * 256.f, std::min(x * 16.f + darkOffset, x + brightOffset));
    }

    Precise(const Primaries& matrix, const QColorTransform& forward)
    {
        // Unit primaries from the same linear transform as the 8-bit path.
        const auto column = [](const Contribution& c) {
            constexpr float scale = 65536.f / (kSteps * 256.f);
            return Column{float(c.r) * scale, float(c.g) * scale, float(c.b) * scale};
        };
        r = column(matrix.r[255]);
        g = column(matrix.g[255]);
        b = column(matrix.b[255]);

        // Invert each forward TRC at 16-bit output boundaries. Keep zero
        // anchored even for a monitor with a flat segment above black.
        int ri = 1, gi = 1, bi = 1;
        for (int i = 0; i < 65535; ++i) {
            const float v = (float(i) + 0.5f) / 65535.f;
            const auto t = forward.map(QRgbaFloat32{v, v, v, 1.f});
            const auto fill = [i](Curve& curve, int& at, float light) {
                const float end = position(light * 65536.f);
                while (at < last && float(at) < end) curve[at++] = quint16(i);
            };
            fill(red, ri, t.r);
            fill(green, gi, t.g);
            fill(blue, bi, t.b);
        }
        std::fill(red.begin() + ri, red.end(), 65535);
        std::fill(green.begin() + gi, green.end(), 65535);
        std::fill(blue.begin() + bi, blue.end(), 65535);
    }

    QRgba64 map(QRgba64 p, const std::array<float, 65536>& decode) const
    {
        const float x = decode[p.red()], y = decode[p.green()], z = decode[p.blue()];
        const auto index = [](float v) {
            return int(std::clamp(position(v), 0.f, float(last)) + 0.5f);
        };
        return QRgba64::fromRgba64(red[index(x * r.r + y * g.r + z * b.r)],
                                   green[index(x * r.g + y * g.g + z * b.g)],
                                   blue[index(x * r.b + y * g.b + z * b.b)], 65535);
    }
};

std::shared_ptr<const DisplayTransform> DisplayTransform::fromIcc(const QByteArray& icc)
{
    const QByteArrayView bytes(icc);
    if (bytes.size() < 132 || bytes.size() > 16 * 1024 * 1024
        || qFromBigEndian<quint32>(bytes.data()) != static_cast<quint32>(bytes.size())
        || bytes.sliced(12, 4) != "mntr" || bytes.sliced(16, 4) != "RGB "
        || bytes.sliced(20, 4) != "XYZ " || bytes.sliced(36, 4) != "acsp") return {};
    const auto target = QColorSpace::fromIccProfile(icc);
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
    if (!target.isValidTarget() || target.colorModel() != QColorSpace::ColorModel::Rgb
        || target.transformModel() != QColorSpace::TransformModel::ThreeComponentMatrix) return {};
#endif
    if (!target.isValid()) return {};
    auto result = std::make_shared<DisplayTransform>();
    return result->build(target) ? result : nullptr;
}

bool DisplayTransform::build(const QColorSpace& target)
{
    const auto linear = target.withTransferFunction(QColorSpace::TransferFunction::Linear);
    const QColorSpace srgb(QColorSpace::SRgb);
    const QColorSpace gamma(QColorSpace::Primaries::SRgb, QColorSpace::TransferFunction::Gamma, 2.4f);
    if (!linear.isValid()) return false;

    // A matrix is additive in linear light. Store signed contributions for
    // each input code; clip only after all three primaries have been added.
    const auto prepare = [&](const QColorSpace& input, Primaries& table) {
        const auto transform = input.transformationToColorSpace(linear);
        if (transform.isIdentity()) return false;
        const auto add = [&](int r, int g, int b, Contribution& result) {
            const auto c = transform.map(QRgbaFloat32::fromRgba(r, g, b, 255));
            // Includes NaN and infinity. Bound all three sums in signed 32 bits.
            if (!(std::abs(c.r) < 8 && std::abs(c.g) < 8 && std::abs(c.b) < 8)) return false;
            constexpr float scale = kSteps * 256.f;
            result = {qRound(c.r * scale), qRound(c.g * scale), qRound(c.b * scale)};
            return true;
        };
        for (int i = 0; i < 256; ++i) {
            if (!add(i, 0, 0, table.r[i]) || !add(0, i, 0, table.g[i])
                || !add(0, 0, i, table.b[i])) return false;
        }
        return true;
    };
    if (!prepare(srgb, m_srgb) || !prepare(gamma, m_gamma24)) return false;

    // Determine output code boundaries from the forward TRCs. Sampling a
    // quantised inverse curve directly can bias an entire ramp by a code.
    const auto forward = target.transformationToColorSpace(linear);
    std::array<QRgbaFloat32, 256> thresholds{};
    for (int i = 0; i < 255; ++i) {
        const float v = (i + 0.5f) / 255.f;
        const auto t = forward.map(QRgbaFloat32{v, v, v, 1.f});
        if (!(std::isfinite(t.r) && std::isfinite(t.g) && std::isfinite(t.b))) return false;
        if (i > 0 && (t.r < thresholds[i - 1].r || t.g < thresholds[i - 1].g
                     || t.b < thresholds[i - 1].b)) return false;
        thresholds[i] = t;
    }
    thresholds[255] = {2.f, 2.f, 2.f, 1.f};
    int r = 0, g = 0, b = 0;
    for (int i = 0; i <= kSteps + kDarkSteps; ++i) {
        // Sixteen times finer near black, where rounding to 16-bit linear
        // light before applying inverse gamma can skip an entire output code.
        const float v = i < kDarkSteps ? float(i) / (16.f * kSteps)
                                      : float(i - kDarkSteps) / kSteps;
        if (i == kDarkSteps) r = g = b = 0;
        while (v >= thresholds[r].r) ++r;
        while (v >= thresholds[g].g) ++g;
        while (v >= thresholds[b].b) ++b;
        m_red[i] = static_cast<uchar>(r);
        m_green[i] = static_cast<uchar>(g);
        m_blue[i] = static_cast<uchar>(b);
    }
    if (target != srgb) m_precise = std::make_shared<Precise>(m_srgb, forward);
    return true;
}

QRgb DisplayTransform::map(QRgb rgb, const Primaries& from) const
{
    const auto index = [](int x) {
        return x < kDarkSteps * 16 - 8 ? (std::max(x, 0) + 8) / 16
                                      : kDarkSteps + std::min((x + 128) >> 8, kSteps);
    };
    const auto& r = from.r[qRed(rgb)];
    const auto& g = from.g[qGreen(rgb)];
    const auto& b = from.b[qBlue(rgb)];
    return qRgb(m_red[index(r.r + g.r + b.r)], m_green[index(r.g + g.g + b.g)],
                m_blue[index(r.b + g.b + b.b)]);
}

bool DisplayTransform::convert(const QImage& source, QImage& output, const QRect& area,
                               bool gamma24, const DisplayTransform* display)
{
    const bool alpha = source.format() == QImage::Format_ARGB32_Premultiplied;
    if (source.isNull() || (!alpha && source.format() != QImage::Format_RGB32)
        || output.size() != source.size() || output.format() != source.format()
        || area.isEmpty() || !source.rect().contains(area)) return false;
    auto* dst = output.bits();
    const auto* src = source.constBits();
    if (!dst || !src) return false;
    const auto stride = source.bytesPerLine(), targetStride = output.bytesPerLine();
    const auto& table = sRgbCodes();
    parallelRows(area, [&](int from, int until) {
        for (int y = from; y < until; ++y) {
            auto* out = reinterpret_cast<QRgb*>(dst + targetStride * y);
            const auto* in = reinterpret_cast<const QRgb*>(src + stride * y);
            const auto transformRow = [&](auto mapPixel) {
                if (!alpha) {
                    for (int x = area.left(); x <= area.right(); ++x) out[x] = mapPixel(in[x]);
                    return;
                }
                // Preserve coverage, including the transparent margin where
                // the letterbox must remain exactly as painted by the viewer.
                for (int x = area.left(); x <= area.right(); ++x) {
                    const auto p = in[x];
                    if (qAlpha(p) == 255) out[x] = mapPixel(p);
                    else if (!qAlpha(p)) out[x] = 0;
                    else {
                        const auto rgb = mapPixel(qUnpremultiply(p));
                        out[x] = qPremultiply(qRgba(qRed(rgb), qGreen(rgb), qBlue(rgb), qAlpha(p)));
                    }
                }
            };
            if (display) {
                const auto& input = gamma24 ? display->m_gamma24 : display->m_srgb;
                transformRow([&](QRgb p) { return display->map(p, input); });
            } else if (gamma24) {
                transformRow([&](QRgb p) { return qRgb(table[qRed(p)], table[qGreen(p)], table[qBlue(p)]); });
            } else if (out != in) {
                std::copy_n(in + area.left(), area.width(), out + area.left());
            }
        }
    });
    return true;
}

bool DisplayTransform::convertPrecise(const QImage& source, QImage& output, const QRect& area,
                                      bool gamma24, const DisplayTransform* display, QPoint origin)
{
    const bool twice = output.width() == 2LL * source.width() && output.height() == 2LL * source.height();
    if (source.format() != QImage::Format_RGBX64 || output.format() != QImage::Format_RGB32
        || (!twice && source.size() != output.size()) || area.isEmpty()
        || !output.rect().contains(area)) return false;
    auto* dst = output.bits();
    const auto* src = source.constBits();
    if (!dst || !src) return false;
    const auto stride = source.bytesPerLine(), targetStride = output.bytesPerLine();
    const auto* profile = display ? display->m_precise.get() : nullptr;
    static const InputCurves curves;
    const auto& decode = gamma24 ? curves.gamma : curves.srgb;
    const auto& tile = ditherTile();
    const unsigned ox = unsigned(origin.x()), oy = unsigned(origin.y());
    const auto mapPixel = [&](QRgba64 p) {
        if (profile) return profile->map(p, decode);
        if (!gamma24) return p;
        const auto& table = curves.gammaToSrgb;
        return QRgba64::fromRgba64(table[p.red()], table[p.green()], table[p.blue()], 65535);
    };

    // At exactly 2x, map only once per source pixel, but quantise each of
    // its four output pixels independently. A monitor seam can bisect a pair.
    const QRect input = twice ? QRect(QPoint(area.left() / 2, area.top() / 2),
                                      QPoint(area.right() / 2, area.bottom() / 2)) : area;
    parallelRows(input, [&](int from, int until) {
        for (int y = from; y < until; ++y) {
            const auto* in = reinterpret_cast<const QRgba64*>(src + stride * y);
            const int dy = twice ? y * 2 : y;
            auto* first = reinterpret_cast<QRgb*>(dst + targetStride * dy);
            const auto& a = tile[(oy + dy) % kTile];
            if (!twice) {
                for (int x = input.left(); x <= input.right(); ++x)
                    first[x] = dither(mapPixel(in[x]), a[(ox + x) % kTile]);
                continue;
            }
            auto* second = reinterpret_cast<QRgb*>(dst + targetStride * (dy + 1));
            const auto& b = tile[(oy + dy + 1) % kTile];
            for (int x = input.left(); x <= input.right(); ++x) {
                const auto p = mapPixel(in[x]);
                const int dx = x * 2;
                const auto i = (ox + dx) % kTile, j = (ox + dx + 1) % kTile;
                if (dy >= area.top()) {
                    if (dx >= area.left()) first[dx] = dither(p, a[i]);
                    if (dx < area.right()) first[dx + 1] = dither(p, a[j]);
                }
                if (dy < area.bottom()) {
                    if (dx >= area.left()) second[dx] = dither(p, b[i]);
                    if (dx < area.right()) second[dx + 1] = dither(p, b[j]);
                }
            }
        }
    });
    return true;
}

QImage DisplayTransform::gamma24ToSRgb(const QImage& image)
{
    if (image.isNull()) return {};
    QImage result(image.size(), QImage::Format_RGB32);
    return convert(image, result, image.rect(), true, nullptr) ? result : image;
}

} // namespace atk::ui
