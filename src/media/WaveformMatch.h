#pragma once

#include "media/AudioSourceReader.h"

#include <optional>

namespace atk::media {

/// Local, bounded comparison on a 48 kHz mono sample grid. All times are
/// relative to the first sample of the corresponding reader.
struct WaveformMatch {
    qint64 delta = 0; // Reference sample minus source sample.
    bool conflict = false;

    static std::optional<WaveformMatch> compare(AudioSourceReader& wave, AudioSourceReader& reference,
                                               qint64 predicted, int& remaining,
                                               const AudioSourceReader::CancelPredicate& cancelled,
                                               bool recorded = false);
    // With no predicted position, search only the first twelve seconds.
    static qint64 syncPop(AudioSourceReader& reader, qint64 expected,
                          const AudioSourceReader::CancelPredicate& cancelled);
};

} // namespace atk::media
