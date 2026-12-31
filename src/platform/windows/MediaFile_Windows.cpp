#include "platform/MediaFile.h"

#include <QDir>
#include <QFileInfo>

extern "C" {
#include <libavformat/avio.h>
#include <libavutil/error.h>
#include <libavutil/mem.h>
}

#include <windows.h>

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <iterator>
#include <string>

namespace atk::platform {
namespace {

std::wstring nativePath(const QString& path)
{
    const auto name = QDir::toNativeSeparators(QFileInfo(path).absoluteFilePath());
    if (name.startsWith(QStringLiteral("\\\\?\\"))) return name.toStdWString();
    if (name.startsWith(QStringLiteral("\\\\")))
        return (QStringLiteral("\\\\?\\UNC\\") + name.mid(2)).toStdWString();
    return (QStringLiteral("\\\\?\\") + name).toStdWString();
}

// Bind the check to the open handle, never to a second lookup of its name.
// Include the content revision but not ChangeTime, which changes on rename.
QByteArray fileIdentity(HANDLE handle)
{
    BY_HANDLE_FILE_INFORMATION info{};
    if (!GetFileInformationByHandle(handle, &info)) return {};
    QByteArray key;
    const auto append = [&key](const auto& value) {
        key.append(reinterpret_cast<const char*>(&value), sizeof(value));
    };
    FILE_ID_INFO id{};
    if (GetFileInformationByHandleEx(handle, FileIdInfo, &id, sizeof(id))) {
        const auto& bytes = id.FileId.Identifier;
        if (std::all_of(std::begin(bytes), std::end(bytes), [](auto b) { return b == 0; })) return {};
        append(id.VolumeSerialNumber);
        append(bytes);
    } else {
        // Some providers expose only the older 64-bit file index.
        if (!info.nFileIndexHigh && !info.nFileIndexLow) return {};
        append(info.dwVolumeSerialNumber);
        append(info.nFileIndexHigh);
        append(info.nFileIndexLow);
    }
    // NTFS can inherit the previous occupant's creation time when names
    // are swapped. Neither creation time nor change time identifies a take.
    append(info.ftLastWriteTime);
    append(info.nFileSizeHigh);
    append(info.nFileSizeLow);
    return key;
}

class WindowsFile final : public MediaFile {
public:
    explicit WindowsFile(HANDLE handle) : m_handle(handle), m_identity(fileIdentity(handle)) {}
    ~WindowsFile() override { CloseHandle(m_handle); }

    QByteArray identity() const override { return m_identity; }

    QString currentPath() const override
    {
        FILE_STANDARD_INFO info{};
        if (GetFileInformationByHandleEx(m_handle, FileStandardInfo, &info, sizeof(info))
            && (info.DeletePending || !info.NumberOfLinks)) return {};

        std::wstring buffer(MAX_PATH, L'\0');
        for (;;) {
            const DWORD length = GetFinalPathNameByHandleW(m_handle, buffer.data(), DWORD(buffer.size()),
                                                           FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
            if (length == 0 || length > 32768) return {};
            if (length < buffer.size()) {
                QString path = QDir::fromNativeSeparators(QString::fromWCharArray(buffer.data(), length));
                if (path.startsWith(QStringLiteral("//?/UNC/"), Qt::CaseInsensitive))
                    path = QStringLiteral("//") + path.mid(8);
                else if (path.startsWith(QStringLiteral("//?/")))
                    path.remove(0, 4);
                // Explorer's Delete can be a move into the recycle bin.
                if (path.contains(QStringLiteral("/$Recycle.Bin/"), Qt::CaseInsensitive)) return {};
                return path;
            }
            buffer.resize(length + 1);
        }
    }

private:
    HANDLE m_handle;
    QByteArray m_identity;
};

int readPacket(void* handle, uint8_t* dst, int size)
{
    DWORD count = 0;
    if (!ReadFile(handle, dst, DWORD(size), &count, nullptr))
        return GetLastError() == ERROR_HANDLE_EOF ? AVERROR_EOF : AVERROR(EIO);
    return count ? int(count) : AVERROR_EOF;
}

int64_t seek(void* handle, int64_t offset, int mode)
{
    mode &= ~AVSEEK_FORCE;
    LARGE_INTEGER position{};
    if (mode == AVSEEK_SIZE)
        return GetFileSizeEx(handle, &position) ? position.QuadPart : AVERROR(EIO);
    if ((mode != SEEK_SET && mode != SEEK_CUR && mode != SEEK_END)
        || (mode == SEEK_SET && offset < 0)) return AVERROR(EINVAL);
    const DWORD origin = mode == SEEK_SET ? FILE_BEGIN : mode == SEEK_CUR ? FILE_CURRENT : FILE_END;
    LARGE_INTEGER distance{};
    distance.QuadPart = offset;
    return SetFilePointerEx(handle, distance, &position, origin) ? position.QuadPart : AVERROR(EIO);
}

} // namespace

QByteArray mediaFileIdentity(const QString& path)
{
    const auto name = nativePath(path);
    const HANDLE handle = CreateFileW(name.c_str(), FILE_READ_ATTRIBUTES,
                                     FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                     nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (handle == INVALID_HANDLE_VALUE) return {};
    return WindowsFile(handle).identity();
}

int openMediaFile(const QString& path, std::shared_ptr<const MediaFile>& file, AVIOContext*& io)
{
    // All readers (video, waveform, scrub, export) must allow delete sharing
    // for Explorer to rename a playing file. Keep in-place writers out.
    const auto name = nativePath(path);
    HANDLE handle = CreateFileW(name.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE,
                               nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (handle == INVALID_HANDLE_VALUE) {
        switch (GetLastError()) {
        case ERROR_FILE_NOT_FOUND:
        case ERROR_PATH_NOT_FOUND: return AVERROR(ENOENT);
        case ERROR_SHARING_VIOLATION:
        case ERROR_ACCESS_DENIED: return AVERROR(EACCES);
        default: return AVERROR(EIO);
        }
    }
    auto reader = std::make_shared<WindowsFile>(handle);
    if (reader->identity().isEmpty()) {
        // Some virtual filesystems cannot identify a file reliably. Keep
        // its name protected there instead of following an unverified path.
        handle = ReOpenFile(handle, GENERIC_READ, FILE_SHARE_READ, FILE_ATTRIBUTE_NORMAL);
        if (handle == INVALID_HANDLE_VALUE) return AVERROR(EACCES);
        reader = std::make_shared<WindowsFile>(handle);
    }
    constexpr int bytes = 64 * 1024;
    auto* buffer = static_cast<uint8_t*>(av_malloc(bytes));
    if (!buffer) return AVERROR(ENOMEM);
    io = avio_alloc_context(buffer, bytes, 0, handle, &readPacket, nullptr, &seek);
    if (!io) {
        av_free(buffer);
        return AVERROR(ENOMEM);
    }
    file = std::move(reader);
    return 0;
}

} // namespace atk::platform
