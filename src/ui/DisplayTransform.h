#pragma once

#include <QImage>
#include <array>
#include <memory>

class QColorSpace;

namespace atk::ui {

/// Immutable after construction on the display-profile worker. Supports
/// SDR pictures and three-component RGB matrix profiles.
class DisplayTransform final {
public:
    static std::shared_ptr<const DisplayTransform> fromIcc(const QByteArray& icc);

    /// Source and output may be the same scratch image. A null display
    /// targets sRGB (e.g. Windows ACM). Never pass a decoder image as output.
    static bool convert(const QImage& source, QImage& output, const QRect& area,
                        bool gamma24, const DisplayTransform* display);
    /// Opaque RGBX64 to RGB32, 1:1 or exactly 2:1 enlargement. Apply the
    /// spatial dither in destination pixels after the monitor transform.
    /// area is output-local, origin is the output buffer's device-pixel offset.
    static bool convertPrecise(const QImage& source, QImage& output, const QRect& area,
                               bool gamma24, const DisplayTransform* display, QPoint origin = {});
    static QImage gamma24ToSRgb(const QImage& image);

private:
    struct Contribution { int r, g, b; };
    struct Primaries { std::array<Contribution, 256> r, g, b; };
    static constexpr int kSteps = 65535;
    static constexpr int kDarkSteps = 2048;
    using OutputTable = std::array<uchar, kSteps + 1 + kDarkSteps>;
    Primaries m_srgb{}, m_gamma24{};
    OutputTable m_red{}, m_green{}, m_blue{};
    struct Precise;
    std::shared_ptr<const Precise> m_precise; // null for an sRGB target

    bool build(const QColorSpace& target);
    QRgb map(QRgb rgb, const Primaries& from) const;
};

} // namespace atk::ui
