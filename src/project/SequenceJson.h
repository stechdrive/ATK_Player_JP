#pragma once

#include "timeline/ReviewSequence.h"

#include <QJsonObject>

namespace atk::project {

QJsonObject sequenceJson(const timeline::ReviewSequence& sequence, const QString& projectFile);
bool readSequence(const QJsonObject& json, const QString& projectFile, const QSet<QUuid>& sources,
                  timeline::ReviewSequence& sequence);

} // namespace atk::project
