#pragma once

#include "media/EditAudio.h"

namespace atk::timeline { class EditReview; }

namespace atk::media {

/// The file starts at startFrame minus offset48k samples on the record
/// clock. An unset frame asks for manual input. No audio is rewritten.
struct EditAudioSync {
    enum class Origin { Unknown, Broadcast, Edl, Waveform };
    enum class Check { Unchecked, Confirmed, Inconclusive, Conflict };
    qint64 startFrame = -1;
    int offset48k = 0;
    Origin origin = Origin::Unknown;
    Check check = Check::Unchecked;
    bool syncPop = false;
    QString reference;

    static EditAudioSync align(const EditAudioSelection& wave, const timeline::EditReview& edit,
                               const QString& movie = {}, qint64 movieStart = -1,
                               const std::function<bool()>& cancelled = {}, EditAudioProbe* cache = nullptr);
};

} // namespace atk::media
