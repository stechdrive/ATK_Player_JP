#pragma once

#include <QDir>
#include <QFileInfo>
#include <QString>

namespace atk::portable {

/// A portable tree is opt-in. No lookup relative to the process working directory.
inline bool enabled(const QString& root)
{
    return !root.isEmpty() && QFileInfo(QDir(root).filePath(QStringLiteral("portable.flag"))).isFile();
}

inline QString rootForDataFile(const QString& file)
{
    QDir data = QFileInfo(file).absoluteDir();
    if (data.dirName() != QStringLiteral("data") || !data.cdUp()) return {};
    return enabled(data.absolutePath()) ? data.absolutePath() : QString();
}

/// Only paths inside this copy can travel with it. Leave external locations intact.
inline QString store(const QString& root, const QString& path)
{
    if (root.isEmpty() || path.isEmpty() || QDir::isRelativePath(path)) return path;
    const auto relative = QDir::cleanPath(QDir(root).relativeFilePath(path));
    if (relative == QStringLiteral("..") || relative.startsWith(QStringLiteral("../"))
        || QDir::isAbsolutePath(relative)) return path;
    return QStringLiteral("./") + relative;
}

inline QString resolve(const QString& root, const QString& path)
{
    if (root.isEmpty() || !path.startsWith(QStringLiteral("./"))) return path;
    const auto relative = QDir::cleanPath(path.mid(2));
    if (relative == QStringLiteral("..") || relative.startsWith(QStringLiteral("../"))
        || QDir::isAbsolutePath(relative)) return {};
    return QDir::cleanPath(QDir(root).absoluteFilePath(relative));
}

} // namespace atk::portable
