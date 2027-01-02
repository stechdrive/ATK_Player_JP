#pragma once

#include <QByteArray>
#include <QFileInfo>

namespace atk::media {

/// The file identity used by an open decoder is session-only. These values
/// also survive saving a take, closing the player and opening it another day.
struct MovieStamp {
    qint64 bytes = -1;
    qint64 modified = -1;
    QByteArray fingerprint;

    /// Read on an I/O thread. Only imports and explicit relinks sample data.
    static MovieStamp read(const QFileInfo& file, bool sample = false);
    bool matches(const MovieStamp& file) const
    {
        return (bytes < 0 || bytes == file.bytes) && (modified < 0 || modified == file.modified);
    }
};

} // namespace atk::media
