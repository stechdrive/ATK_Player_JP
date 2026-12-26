#include "media/FrameAudioRange.h"

#include "media/MediaMetadata.h"
#include "media/VideoFrame.h"
#include "media/ffmpeg/FFmpegUtil.h"

extern "C" {
#include <libavutil/avutil.h>
#include <libavutil/common.h>
#include <libavutil/mathematics.h>
}

namespace atk::media {

int64_t primaryAudioOffsetUs(const MediaMetadata& metadata)
{
    const auto base = metadata.videoTimeBase;
    return av_sat_sub64(ffmpeg::ptsToMicroseconds(metadata.videoStartTime,
        {base.numerator, base.denominator}), metadata.audioStartTimeUs);
}

FrameAudioRange frameAudioRange(const VideoFrame& frame, const MediaMetadata& metadata,
                                int sampleRate, int64_t originOffsetUs)
{
    if (sampleRate <= 0 || frame.frameIndex < 0 || frame.frameIndex == INT64_MAX) return {};
    const AVRational samples{1, sampleRate};
    const AVRational ticks{metadata.videoTimeBase.numerator, metadata.videoTimeBase.denominator};
    const AVRational period{metadata.frameRate.denominator, metadata.frameRate.numerator};
    const int64_t offset = ffmpeg::microsecondsToPts(originOffsetUs, samples);
    const bool timed = metadata.videoTimeBase.isValid() && frame.ptsTicks != AV_NOPTS_VALUE;
    const bool rated = metadata.frameRate.isValid();
    const auto index = frame.frameIndex;
    const auto start = timed ? av_sat_sub64(frame.ptsTicks, metadata.videoStartTime) : 0;
    const auto duration = frame.durationTicks;

    // A millisecond container clock rounds a 24 fps picture to 41 or 42 ticks.
    // Recover the exact period only when the decoded timestamps agree with
    // that grid. Real differences in duration (VFR) remain timestamp-based.
    // An indexed variable-rate clip must use the same clock on both sides
    // of a boundary, even when one picture happens to match the CFR grid.
    const bool onGrid = rated && (!timed || (!metadata.variableTimingHint
        && start == av_rescale_q(index, period, ticks)));
    if (onGrid && (!timed || duration <= 0
        || av_sat_add64(start, duration) == av_rescale_q(index + 1, period, ticks)
        || (!frame.hasNextTimestamp
            && duration >= av_rescale_q_rnd(1, period, ticks, AV_ROUND_DOWN)
            && duration <= av_rescale_q_rnd(1, period, ticks, AV_ROUND_UP)))) {
        return {av_sat_add64(offset, av_rescale_q(index, period, samples)),
                av_sat_add64(offset, av_rescale_q(index + 1, period, samples))};
    }
    const auto first = av_sat_add64(offset, timed ? av_rescale_q(start, ticks, samples)
                                                : ffmpeg::microsecondsToPts(frame.ptsUs, samples));
    if (timed && duration > 0)
        return {first, av_sat_add64(offset, av_rescale_q(av_sat_add64(start, duration), ticks, samples))};
    if (rated) {
        const auto length = av_sat_sub64(av_rescale_q(index + 1, period, samples),
                                         av_rescale_q(index, period, samples));
        return {first, av_sat_add64(first, length)};
    }
    return {};
}

} // namespace atk::media
