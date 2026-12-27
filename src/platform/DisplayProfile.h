#pragma once

#include <QByteArray>
#include <QList>
#include <QRect>
#include <QString>
#include <optional>

namespace atk::platform {

enum class DisplayMode { Unknown, SDR, Automatic, HDR };

/// One snapshot in native desktop pixels. A registered profile can differ
/// from the profile exposed to an ordinary SDR application under Windows ACM.
struct DisplayProfile {
    QString device;
    QString name;
    QRect pixels;
    DisplayMode mode = DisplayMode::Unknown;
    QString registeredProfile;
    QString effectiveProfile;
    QByteArray icc;
    friend bool operator==(const DisplayProfile&, const DisplayProfile&) = default;
};

#ifdef Q_OS_WIN
inline constexpr bool hasDisplayProfiles = true;
/// Profile discovery and disk access run on a worker.
QList<DisplayProfile> displayProfiles();
/// Client origin of the top-level window. Called by the UI thread.
std::optional<QPoint> displayClientOrigin(quintptr window);
#else
inline constexpr bool hasDisplayProfiles = false;
inline QList<DisplayProfile> displayProfiles() { return {}; }
inline std::optional<QPoint> displayClientOrigin(quintptr) { return std::nullopt; }
#endif

} // namespace atk::platform
