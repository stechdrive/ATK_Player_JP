#pragma once

struct AVCodec;
struct AVCodecContext;

namespace atk::platform {

/// Called on the owning decoder thread, before avcodec_open2. The codec
/// context owns any device reference on return.
#ifdef _WIN32
inline constexpr bool hasVideoDeviceBackend = true;
bool attachVideoDevice(AVCodecContext* context, const AVCodec* codec);
#else
inline constexpr bool hasVideoDeviceBackend = false;
inline bool attachVideoDevice(AVCodecContext*, const AVCodec*) { return false; }
#endif

} // namespace atk::platform
