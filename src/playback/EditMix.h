#pragma once

#include "media/EditAudio.h"
#include "timeline/EditReview.h"

namespace atk::playback {

/// Read a bounded block of the selected clock. In whole-source mode gaps and
/// handles are silent. If a frame occurs twice, its first use wins here.
/// In edit mode both occurrences retain their own samples.
QByteArray editMixBlock(const media::EditAudio& audio, const timeline::EditPath& path,
                        bool editOnly, qint64 first, qint64 count);

} // namespace atk::playback
