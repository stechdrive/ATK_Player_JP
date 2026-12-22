#pragma once

#include <QString>

namespace atk::timeline {

/// Production identifiers are strings: leading zeroes, letter suffixes and
/// joined cuts are significant. The counter's starting number is not a cut ID.
struct CutName {
    QString cut;
    QString take;
    qint64 sourceLength = 0;
    bool filler = false;

    QString markerLabel() const
    {
        return cut.isEmpty() || cut == QLatin1String("EC") ? cut : QStringLiteral("C") + cut;
    }
};

enum class CutNameSource { Edl, Media, Marker };
/// A bare filename or a marker's label, never a path to open.
CutName identifyCut(const QString& name, CutNameSource source);

} // namespace atk::timeline
