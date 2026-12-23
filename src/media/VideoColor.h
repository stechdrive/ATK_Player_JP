#pragma once

#include <QMetaType>

namespace atk::media {

/// Overrides the Y'CbCr matrix for one video clip. Range is independent.
enum class VideoColorMode { Auto, Bt709, Bt601 };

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
