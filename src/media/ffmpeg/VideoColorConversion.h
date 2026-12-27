#pragma once

#include "media/VideoColor.h"

extern "C" {
#include <libavutil/pixfmt.h>
#include <libswscale/swscale.h>
}

namespace atk::media::ffmpeg {

ReviewSignal reviewSignal(AVColorPrimaries primaries, AVColorTransferCharacteristic transfer,
                          AVColorSpace matrix);

/// Use the decoded picture's metadata first. A container can omit it or
/// disagree with it, and a hardware download can lose the frame properties.
VideoColor resolveVideoColor(VideoColorMode mode, AVPixelFormat format, int width, int height,
                             AVColorSpace frameMatrix, AVColorRange frameRange,
                             AVColorSpace streamMatrix, AVColorRange streamRange);

/// Called on the thread that owns the scaler. Output RGB uses the full range.
bool configureVideoToRgb(SwsContext* scaler, const VideoColor& color);

} // namespace atk::media::ffmpeg
