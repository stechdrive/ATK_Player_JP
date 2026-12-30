#pragma once

#include <QByteArray>
#include <QString>
#include <QUuid>
#include <QVector>
#include <memory>

namespace atk::platform {

// Read-only, thread-confined access to the storages and streams of a
// compound document. Opening a document never activates any embedded object.
class CompoundStream {
public:
    virtual ~CompoundStream() = default;
    virtual qint64 size() const = 0;
    virtual QByteArray read(qint64 offset, int bytes) = 0;
};

class CompoundStorage {
public:
    struct Folder { QString name; QUuid classId; };
    virtual ~CompoundStorage() = default;
#ifdef _WIN32
    static std::unique_ptr<CompoundStorage> open(const QString& file);
#else
    static std::unique_ptr<CompoundStorage> open(const QString&) { return {}; }
#endif
    virtual QVector<Folder> folders() const = 0;
    virtual std::unique_ptr<CompoundStorage> folder(const QString& name) const = 0;
    virtual std::unique_ptr<CompoundStream> stream(const QString& name) const = 0;
};

} // namespace atk::platform
