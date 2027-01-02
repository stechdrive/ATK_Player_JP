#include "media/PlaylistProbeWorker.h"

#include <QCoreApplication>

#include "media/MediaDecoder.h"

#include <QFileInfo>

namespace atk::media {

PlaylistProbeWorker::PlaylistProbeWorker(QObject* parent) : QObject(parent) {}

void PlaylistProbeWorker::probe(const QUuid& sourceId, const QString& path, quint64 token,
                                const ImageSourceOptions& still, bool verifyTake)
{
    if (!imageSourceExists(path, still)) {
        emit probeFinished(sourceId, path, token, {}, QCoreApplication::translate("PlaylistProbeWorker", "Media file is missing."), true);
        return;
    }
    MediaDecoder decoder;
    QString error;
    if (!decoder.open(path, &error, still)) {
        emit probeFinished(sourceId, path, token, {}, error, false);
        return;
    }
    auto metadata = decoder.metadata();
    if (verifyTake) metadata.movieStamp = MovieStamp::read(QFileInfo(path), true);
    emit probeFinished(sourceId, path, token, metadata, {}, false);
}

} // namespace atk::media
