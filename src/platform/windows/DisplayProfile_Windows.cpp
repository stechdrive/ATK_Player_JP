#include "platform/DisplayProfile.h"

#include <QFile>
#include <QFileInfo>
#include <QLibrary>
#include <qt_windows.h>
#include <icm.h>

#include <algorithm>
#include <vector>

namespace atk::platform {
namespace {

using Paths = std::vector<DISPLAYCONFIG_PATH_INFO>;

Paths activePaths()
{
    // A hot-plug can change the required sizes between these two calls.
    for (int attempt = 0; attempt < 3; ++attempt) {
        UINT32 n = 0, m = 0;
        if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &n, &m) != ERROR_SUCCESS) return {};
        Paths paths(n);
        std::vector<DISPLAYCONFIG_MODE_INFO> modes(m);
        const LONG status = QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &n, paths.data(),
                                               &m, modes.data(), nullptr);
        if (status == ERROR_INSUFFICIENT_BUFFER) continue;
        if (status != ERROR_SUCCESS) return {};
        paths.resize(n);
        return paths;
    }
    return {};
}

DisplayMode currentMode(const DISPLAYCONFIG_PATH_TARGET_INFO& target)
{
#if defined(NTDDI_WIN11_GA) && NTDDI_VERSION >= NTDDI_WIN11_GA
    DISPLAYCONFIG_GET_ADVANCED_COLOR_INFO_2 mode{};
    mode.header = {DISPLAYCONFIG_DEVICE_INFO_GET_ADVANCED_COLOR_INFO_2, sizeof(mode),
                   target.adapterId, target.id};
    if (DisplayConfigGetDeviceInfo(&mode.header) == ERROR_SUCCESS) {
        if (mode.advancedColorActive)
            return mode.activeColorMode == DISPLAYCONFIG_ADVANCED_COLOR_MODE_HDR
                ? DisplayMode::HDR : DisplayMode::Automatic;
        return mode.activeColorMode == DISPLAYCONFIG_ADVANCED_COLOR_MODE_SDR
            ? DisplayMode::SDR : DisplayMode::Unknown;
    }
#endif
    DISPLAYCONFIG_GET_ADVANCED_COLOR_INFO legacy{};
    legacy.header = {DISPLAYCONFIG_DEVICE_INFO_GET_ADVANCED_COLOR_INFO, sizeof(legacy),
                     target.adapterId, target.id};
    if (DisplayConfigGetDeviceInfo(&legacy.header) != ERROR_SUCCESS) return DisplayMode::Unknown;
    return legacy.advancedColorEnabled || legacy.wideColorEnforced
        ? DisplayMode::Automatic : DisplayMode::SDR;
}

// Registration is useful for the status display, but must never override
// Windows' effective profile or force an additional transform under ACM.
QString registeredName(const DISPLAYCONFIG_PATH_INFO& path, DisplayMode mode)
{
#if defined(NTDDI_WIN10_CO)
    // These entry points are absent on older Windows 10 systems.
    wchar_t directory[MAX_PATH]{};
    const UINT length = GetSystemDirectoryW(directory, MAX_PATH);
    if (!length || length >= MAX_PATH) return {};
    QLibrary library(QString::fromWCharArray(directory) + QStringLiteral("/mscms.dll"));
    const auto getScope = reinterpret_cast<decltype(&ColorProfileGetDisplayUserScope)>(
        library.resolve("ColorProfileGetDisplayUserScope"));
    const auto getDefault = reinterpret_cast<decltype(&ColorProfileGetDisplayDefault)>(
        library.resolve("ColorProfileGetDisplayDefault"));
    const auto adapter = path.targetInfo.adapterId;
    const auto source = path.sourceInfo.id;
    WCS_PROFILE_MANAGEMENT_SCOPE scope{};
    if (!getScope || !getDefault || FAILED(getScope(adapter, source, &scope))) return {};
    LPWSTR file = nullptr;
    const auto type = mode == DisplayMode::HDR ? CPST_EXTENDED_DISPLAY_COLOR_MODE
                                              : CPST_STANDARD_DISPLAY_COLOR_MODE;
    const auto status = getDefault(scope, adapter, source, CPT_ICC, type, &file);
    const auto result = SUCCEEDED(status) && file ? QFileInfo(QString::fromWCharArray(file)).fileName()
                                                : QString();
    if (file) LocalFree(file);
    return result;
#else
    Q_UNUSED(path)
    Q_UNUSED(mode)
    return {};
#endif
}

QString effectivePath(const wchar_t* device)
{
    HDC dc = CreateDCW(L"DISPLAY", device, nullptr, nullptr);
    if (!dc) return {};
    std::vector<wchar_t> path(32768);
    DWORD capacity = static_cast<DWORD>(path.size());
    const bool found = GetICMProfileW(dc, &capacity, path.data());
    DeleteDC(dc);
    return found ? QString::fromWCharArray(path.data()) : QString();
}

struct Scan {
    Paths paths;
    QList<DisplayProfile> profiles;
};

BOOL CALLBACK collect(HMONITOR monitor, HDC, LPRECT, LPARAM data)
{
    auto& scan = *reinterpret_cast<Scan*>(data);
    MONITORINFOEXW info{};
    info.cbSize = sizeof(info);
    if (!GetMonitorInfoW(monitor, &info)) return TRUE;
    DisplayProfile profile;
    const RECT& r = info.rcMonitor;
    profile.pixels = QRect(r.left, r.top, r.right - r.left, r.bottom - r.top);
    profile.device = QString::fromWCharArray(info.szDevice);
    const DISPLAYCONFIG_PATH_INFO* match = nullptr;
    for (const auto& path : scan.paths) {
        const auto& source = path.sourceInfo;
        DISPLAYCONFIG_SOURCE_DEVICE_NAME request{};
        request.header = {DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME, sizeof(request),
                          source.adapterId, source.id};
        if (DisplayConfigGetDeviceInfo(&request.header) != ERROR_SUCCESS
            || profile.device != QString::fromWCharArray(request.viewGdiDeviceName)) continue;
        if (match) {
            // In clone mode one surface cannot target two distinct profiles.
            match = nullptr;
            break;
        }
        match = &path;
    }
    if (match) {
        const auto& target = match->targetInfo;
        DISPLAYCONFIG_TARGET_DEVICE_NAME label{};
        label.header = {DISPLAYCONFIG_DEVICE_INFO_GET_TARGET_NAME, sizeof(label),
                        target.adapterId, target.id};
        if (DisplayConfigGetDeviceInfo(&label.header) == ERROR_SUCCESS)
            profile.name = QString::fromWCharArray(label.monitorFriendlyDeviceName);
        profile.mode = currentMode(target);
        profile.registeredProfile = registeredName(*match, profile.mode);
        const auto path = effectivePath(info.szDevice);
        profile.effectiveProfile = QFileInfo(path).fileName();
        if (profile.mode == DisplayMode::SDR && !path.isEmpty()) {
            QFile file(path);
            constexpr qint64 limit = 16 * 1024 * 1024;
            if (file.open(QIODevice::ReadOnly) && file.size() >= 132 && file.size() <= limit) {
                const auto bytes = file.read(limit + 1);
                if (bytes.size() == file.size() && bytes.size() <= limit) profile.icc = bytes;
            }
        }
    }
    scan.profiles.push_back(std::move(profile));
    return TRUE;
}

} // namespace

QList<DisplayProfile> displayProfiles()
{
    Scan scan{activePaths(), {}};
    if (!EnumDisplayMonitors(nullptr, nullptr, collect, reinterpret_cast<LPARAM>(&scan))) return {};
    std::sort(scan.profiles.begin(), scan.profiles.end(), [](const auto& a, const auto& b) {
        return a.pixels.top() == b.pixels.top() ? a.pixels.left() < b.pixels.left()
                                                : a.pixels.top() < b.pixels.top();
    });
    return scan.profiles;
}

std::optional<QPoint> displayClientOrigin(quintptr window)
{
    POINT topLeft{};
    if (!window || !ClientToScreen(reinterpret_cast<HWND>(window), &topLeft)) return std::nullopt;
    return QPoint(topLeft.x, topLeft.y);
}

} // namespace atk::platform
