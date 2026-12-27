#pragma once

#include <QMetaType>

namespace atk::media {

/// Overrides the Y'CbCr matrix for one video clip. Range is independent.
enum class VideoColorMode { Auto, Bt709, Bt601 };

/// Display interpretation only. Default follows the viewer's SDR preference.
/// Both explicit choices use sRGB / Rec.709 primaries and a D65 white point.
enum class ReviewCurve { Default, SRgb, Gamma24 };

/// Viewer preference. Auto selects a display curve from an explicit transfer
/// tag, never from the Y'CbCr matrix or the dimensions of the picture.
enum class VideoCurvePolicy { Auto, SRgb, Gamma24 };

/// Keep the signal metadata independent of any matrix override. The viewer
/// must not silently apply an SDR transform to PQ, HLG or other gamuts.
enum class ReviewSignal { Video, Bt709, SRgb, Unsupported };

/// The matrix actually used to produce a decoded RGB picture. None for
/// still images, numbered sequences and video already supplied as RGB.
enum class VideoMatrix { None, Bt709, Bt601, Bt2020, Fcc, Smpte240M };

struct VideoColor {
    VideoMatrix matrix = VideoMatrix::None;
    bool fullRange = false;
    bool inferred = false;
    friend bool operator==(const VideoColor&, const VideoColor&) = default;
};

} // namespace atk::media

Q_DECLARE_METATYPE(atk::media::VideoColorMode)
