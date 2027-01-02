#pragma once

#include "ui/ApplicationSettings.h"

#include <QImage>
#include <QTemporaryDir>

namespace atk::test {

/// A real, seekable test clip with an exact length and no video decoder dependency.
struct StillFixture {
    QTemporaryDir dir;
    QString settings = dir.filePath(QStringLiteral("settings.ini"));
    QString path = dir.filePath(QStringLiteral("still.png"));

    bool prepare(int frames)
    {
        if (!dir.isValid()) return false;
        ui::ApplicationSettings(settings).setStillImageHoldFrames(frames);
        QImage image(64, 36, QImage::Format_RGB32);
        image.fill(Qt::darkBlue);
        return image.save(path);
    }
};

} // namespace atk::test
