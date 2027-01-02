#include "media/MovieStamp.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QFile>
#include <algorithm>

namespace atk::media {
namespace {

// A small change detector for files overwritten in place. Never treat a
// sample as proof that two distinct files have identical contents.
QByteArray sample(const QFileInfo& info)
{
    QFile file(info.filePath());
    if (info.size() <= 0 || !file.open(QIODevice::ReadOnly)) return {};
    const auto block = std::min<qint64>(info.size(), 16384);
    QCryptographicHash hash(QCryptographicHash::Sha256);
    const auto end = info.size() - block;
    for (const auto offset : {qint64(0), end / 2, end}) {
        if (!file.seek(offset)) return {};
        const auto bytes = file.read(block);
        if (bytes.size() != block) return {};
        hash.addData(bytes);
        if (end == 0) break;
    }
    return hash.result();
}

} // namespace

MovieStamp MovieStamp::read(const QFileInfo& file, bool sampleData)
{
    return {file.size(), file.lastModified().toMSecsSinceEpoch(), sampleData ? sample(file) : QByteArray{}};
}

} // namespace atk::media
