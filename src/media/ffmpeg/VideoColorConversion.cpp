#include "media/ffmpeg/VideoColorConversion.h"

extern "C" {
#include <libavutil/pixdesc.h>
}

namespace atk::media::ffmpeg {
namespace {

VideoMatrix knownMatrix(AVColorSpace matrix)
{
    switch (matrix) {
    case AVCOL_SPC_BT709: return VideoMatrix::Bt709;
    case AVCOL_SPC_BT470BG:
    case AVCOL_SPC_SMPTE170M: return VideoMatrix::Bt601;
    case AVCOL_SPC_FCC: return VideoMatrix::Fcc;
    case AVCOL_SPC_SMPTE240M: return VideoMatrix::Smpte240M;
    case AVCOL_SPC_BT2020_NCL: return VideoMatrix::Bt2020;
    default: return VideoMatrix::None;
    }
}

// Restrict the SD fallback to legacy raster sizes. Small review copies
// (including 960x540, 854x480 and 640x360) usually retain the HD matrix.
bool legacySd(int width, int height)
{
    return ((width == 720 || width == 704 || width == 352)
            && (height == 480 || height == 486 || height == 576))
        || (width == 640 && height == 480)
        || (width == 768 && height == 576)
        || (width == 352 && (height == 240 || height == 288));
}

bool jpegRange(AVPixelFormat format)
{
    return format == AV_PIX_FMT_YUVJ420P || format == AV_PIX_FMT_YUVJ422P
        || format == AV_PIX_FMT_YUVJ444P || format == AV_PIX_FMT_YUVJ440P
        || format == AV_PIX_FMT_YUVJ411P;
}

} // namespace

ReviewSignal reviewSignal(AVColorPrimaries primaries, AVColorTransferCharacteristic transfer,
                          AVColorSpace matrix)
{
    if ((primaries != AVCOL_PRI_UNSPECIFIED && primaries != AVCOL_PRI_BT709)
        || matrix == AVCOL_SPC_BT2020_NCL || matrix == AVCOL_SPC_BT2020_CL
        || matrix == AVCOL_SPC_ICTCP) return ReviewSignal::Unsupported;
    switch (transfer) {
    case AVCOL_TRC_IEC61966_2_1: return ReviewSignal::SRgb;
    case AVCOL_TRC_BT709: return ReviewSignal::Bt709;
    case AVCOL_TRC_UNSPECIFIED:
    case AVCOL_TRC_SMPTE170M:
        return ReviewSignal::Video;
    default: return ReviewSignal::Unsupported;
    }
}

VideoColor resolveVideoColor(VideoColorMode mode, AVPixelFormat format, int width, int height,
                             AVColorSpace frameMatrix, AVColorRange frameRange,
                             AVColorSpace streamMatrix, AVColorRange streamRange)
{
    const auto* desc = av_pix_fmt_desc_get(format);
    if (!desc || desc->nb_components < 3
        || (desc->flags & (AV_PIX_FMT_FLAG_RGB | AV_PIX_FMT_FLAG_PAL | AV_PIX_FMT_FLAG_BAYER)))
        return {};

    VideoColor color;
    const auto range = frameRange != AVCOL_RANGE_UNSPECIFIED ? frameRange : streamRange;
    color.fullRange = range == AVCOL_RANGE_JPEG
        || (range == AVCOL_RANGE_UNSPECIFIED && jpegRange(format));
    if (mode == VideoColorMode::Bt709) color.matrix = VideoMatrix::Bt709;
    else if (mode == VideoColorMode::Bt601) color.matrix = VideoMatrix::Bt601;
    else {
        color.matrix = knownMatrix(frameMatrix);
        if (color.matrix == VideoMatrix::None) color.matrix = knownMatrix(streamMatrix);
        if (color.matrix == VideoMatrix::None) {
            color.matrix = legacySd(width, height) ? VideoMatrix::Bt601 : VideoMatrix::Bt709;
            color.inferred = true;
        }
    }
    return color;
}

bool configureVideoToRgb(SwsContext* scaler, const VideoColor& color)
{
    int table;
    switch (color.matrix) {
    case VideoMatrix::None: return true;
    case VideoMatrix::Bt709: table = SWS_CS_ITU709; break;
    case VideoMatrix::Bt601: table = SWS_CS_ITU601; break;
    case VideoMatrix::Fcc: table = SWS_CS_FCC; break;
    case VideoMatrix::Smpte240M: table = SWS_CS_SMPTE240M; break;
    case VideoMatrix::Bt2020: table = SWS_CS_BT2020; break;
    default: return false;
    }
    const int* coefficients = sws_getCoefficients(table);
    return sws_setColorspaceDetails(scaler, coefficients, color.fullRange, coefficients, 1,
                                    0, 1 << 16, 1 << 16) >= 0;
}

} // namespace atk::media::ffmpeg
