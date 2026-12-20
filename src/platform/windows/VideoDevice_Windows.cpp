#include "platform/VideoDevice.h"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/hwcontext.h>
}

namespace atk::platform {

bool attachVideoDevice(AVCodecContext* context, const AVCodec* codec)
{
    for (int i = 0; const auto* config = avcodec_get_hw_config(codec, i); ++i) {
        if (config->device_type != AV_HWDEVICE_TYPE_D3D11VA
            || !(config->methods & AV_CODEC_HW_CONFIG_METHOD_HW_DEVICE_CTX))
            continue;
        // FFmpeg's default get_format negotiates the matching device format
        // and falls back to software if that profile isn't supported.
        return av_hwdevice_ctx_create(&context->hw_device_ctx, config->device_type,
                                      nullptr, nullptr, 0) >= 0;
    }
    return false;
}

} // namespace atk::platform
