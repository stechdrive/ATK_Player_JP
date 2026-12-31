#pragma once

#include <QByteArray>
#include <QString>

#include <memory>

struct AVIOContext;

namespace atk::platform {

/// Read-only observations of the actual open file. These operations never
/// touch the decoder's stream position and may run on a monitoring thread.
class MediaFile {
public:
    virtual ~MediaFile() = default;
    virtual QByteArray identity() const = 0;
    virtual QString currentPath() const = 0;
};

#ifdef _WIN32
/// Empty if the file is missing or the filesystem cannot identify it.
QByteArray mediaFileIdentity(const QString& path);

/// On success the caller owns the custom AVIO and must free it before
/// releasing the underlying file. Returns a negative FFmpeg error on failure.
int openMediaFile(const QString& path, std::shared_ptr<const MediaFile>& file, AVIOContext*& io);
#else
inline QByteArray mediaFileIdentity(const QString&) { return {}; }
// Other platforms keep FFmpeg's built-in input protocol.
inline int openMediaFile(const QString&, std::shared_ptr<const MediaFile>&, AVIOContext*&) { return 0; }
#endif

} // namespace atk::platform
