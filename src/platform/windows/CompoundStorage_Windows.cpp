#include "platform/CompoundStorage.h"

#include <QDir>
#include <qt_windows.h>
#include <objbase.h>
#include <wrl/client.h>

namespace atk::platform {
namespace {
using Microsoft::WRL::ComPtr;
constexpr DWORD readChild = STGM_READ | STGM_SHARE_EXCLUSIVE;

class Stream final : public CompoundStream {
public:
    Stream(ComPtr<IStream> stream, qint64 length) : m_stream(std::move(stream)), m_size(length) {}
    qint64 size() const override { return m_size; }
    QByteArray read(qint64 offset, int bytes) override
    {
        if (offset < 0 || bytes < 1 || offset > m_size - bytes) return {};
        LARGE_INTEGER pos{};
        pos.QuadPart = offset;
        if (FAILED(m_stream->Seek(pos, STREAM_SEEK_SET, nullptr))) return {};
        QByteArray data(bytes, Qt::Uninitialized);
        ULONG actual = 0;
        if (FAILED(m_stream->Read(data.data(), ULONG(bytes), &actual)) || actual != ULONG(bytes)) return {};
        return data;
    }
private:
    ComPtr<IStream> m_stream;
    qint64 m_size;
};

class Storage final : public CompoundStorage {
public:
    explicit Storage(ComPtr<IStorage> storage) : m_storage(std::move(storage)) {}
    QVector<Folder> folders() const override
    {
        ComPtr<IEnumSTATSTG> iterator;
        if (FAILED(m_storage->EnumElements(0, nullptr, 0, &iterator))) return {};
        QVector<Folder> result;
        for (int i = 0; i < 65536; ++i) {
            STATSTG item{};
            const auto hr = iterator->Next(1, &item, nullptr);
            if (hr == S_FALSE) return result;
            if (hr != S_OK) return {};
            if (item.type == STGTY_STORAGE)
                result.append({QString::fromWCharArray(item.pwcsName), QUuid(item.clsid)});
            CoTaskMemFree(item.pwcsName);
        }
        return {};
    }
    std::unique_ptr<CompoundStorage> folder(const QString& name) const override
    {
        ComPtr<IStorage> child;
        if (FAILED(m_storage->OpenStorage(name.toStdWString().c_str(), nullptr, readChild,
                                          nullptr, 0, &child))) return {};
        return std::make_unique<Storage>(std::move(child));
    }
    std::unique_ptr<CompoundStream> stream(const QString& name) const override
    {
        ComPtr<IStream> child;
        if (FAILED(m_storage->OpenStream(name.toStdWString().c_str(), nullptr, readChild, 0, &child))) return {};
        STATSTG info{};
        if (FAILED(child->Stat(&info, STATFLAG_NONAME)) || info.cbSize.HighPart) return {};
        return std::make_unique<Stream>(std::move(child), info.cbSize.LowPart);
    }
private:
    ComPtr<IStorage> m_storage;
};
} // namespace

std::unique_ptr<CompoundStorage> CompoundStorage::open(const QString& file)
{
    ComPtr<IStorage> root;
    const auto path = QDir::toNativeSeparators(file).toStdWString();
    if (FAILED(StgOpenStorageEx(path.c_str(), STGM_READ | STGM_SHARE_DENY_WRITE, STGFMT_STORAGE,
                                0, nullptr, nullptr, IID_PPV_ARGS(&root)))) return {};
    return std::make_unique<Storage>(std::move(root));
}

} // namespace atk::platform
