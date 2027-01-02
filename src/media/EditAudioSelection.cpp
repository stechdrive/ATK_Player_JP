#include "media/EditAudio.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QRegularExpression>

namespace atk::media {
namespace {

QString tr(const char* text)
{
    return QCoreApplication::translate("EditAudio", text);
}

struct Sources {
    QStringList waves;
    QStringList aafs;

    void add(const QString& path)
    {
        const auto ext = QFileInfo(path).suffix().toLower();
        if (ext == QLatin1String("aaf")) aafs << path;
        if (EditAudioInfo::isWave(path)) waves << path;
    }

    void scan(const QDir& dir)
    {
        const auto files = dir.entryInfoList({QStringLiteral("*.wav"), QStringLiteral("*.wave"),
                                              QStringLiteral("*.bwf"), QStringLiteral("*.aaf")},
                                             QDir::Files | QDir::NoSymLinks, QDir::Name);
        for (const auto& f : files) add(f.absoluteFilePath());
    }
};

QStringList narrowed(const QStringList& paths, const QRegularExpression& match)
{
    QStringList selected;
    for (const auto& path : paths)
        if (match.match(QFileInfo(path).completeBaseName()).hasMatch()) selected << path;
    return selected.isEmpty() ? paths : selected;
}

} // namespace

bool EditAudioInfo::isWave(const QString& path)
{
    const auto ext = QFileInfo(path).suffix().toLower();
    return ext == QLatin1String("wav") || ext == QLatin1String("wave") || ext == QLatin1String("bwf");
}

EditAudioSelection EditAudioSelection::discover(const QStringList& edls, const QStringList& supplied,
                                               const QString& selected, EditAudioProbe* cache)
{
    EditAudioSelection result;
    if (edls.isEmpty() && selected.isEmpty()) return result;
    Sources picks, nearby;
    for (const auto& path : supplied) picks.add(path);
    QStringList folders;
    for (const auto& path : edls) folders << QFileInfo(path).absolutePath();
    folders.removeDuplicates();
    for (const auto& folder : std::as_const(folders)) {
        const QDir dir(folder);
        nearby.scan(dir);
        // Only look in immediate, named media bins. Never crawl a show
        // tree or silently use a similarly named mix from a newer edit.
        static const QRegularExpression bins(QStringLiteral("^(?:audio|media|mix|wav|wave)$"),
                                             QRegularExpression::CaseInsensitiveOption);
        for (const auto& name : dir.entryList(QDir::Dirs | QDir::NoDotAndDotDot | QDir::NoSymLinks))
            if (bins.match(name).hasMatch()) nearby.scan(QDir(dir.filePath(name)));

        // .../<episode>/mov/<edit>_<date> and its matching
        // .../<episode>/mov/<episode>_<date>_media are a common handoff.
        static const QRegularExpression date(QStringLiteral(R"([_-](\d{4}|\d{6}|\d{8})$)"));
        const auto suffix = date.match(dir.dirName());
        auto parent = dir;
        if (suffix.hasMatch() && parent.cdUp() && parent.dirName().compare(QStringLiteral("mov"), Qt::CaseInsensitive) == 0) {
            auto episode = parent;
            if (episode.cdUp()) {
                const auto name = episode.dirName() + QLatin1Char('_') + suffix.captured(1) + QStringLiteral("_media");
                const QFileInfo bin(parent.filePath(name));
                if (bin.isDir() && !bin.isSymLink()) nearby.scan(QDir(bin.absoluteFilePath()));
            }
        }
    }
    // A separately delivered sound folder is a useful source of other
    // stems. Never let that folder silently take over the edit's AAF.
    Sources extra;
    if (!selected.isEmpty() && !folders.contains(QFileInfo(selected).absolutePath()))
        extra.scan(QFileInfo(selected).dir());
    auto waves = picks.waves.isEmpty() ? nearby.waves : picks.waves;
    auto aafs = picks.aafs.isEmpty() ? nearby.aafs : picks.aafs;
    waves.removeDuplicates();
    aafs.removeDuplicates();
    result.candidates = picks.aafs + nearby.aafs + extra.aafs + picks.waves + nearby.waves + extra.waves;
    if (!selected.isEmpty()) result.candidates << selected;
    result.candidates.removeDuplicates();
    if (aafs.size() > 1 && !edls.isEmpty()) {
        static const QRegularExpression track(QStringLiteral(R"([_. -]V\d+$)"),
                                              QRegularExpression::CaseInsensitiveOption);
        const auto base = QFileInfo(edls.first()).completeBaseName().remove(track);
        aafs = narrowed(aafs, QRegularExpression(QStringLiteral("^%1$").arg(QRegularExpression::escape(base)),
                                               QRegularExpression::CaseInsensitiveOption));
    }
    if (aafs.size() == 1) result.aaf = aafs.first();
    const auto select = [&](const QString& path) {
        result.path = path;
        result.info = EditAudioInfo::probe(path, cache);
    };
    if (!selected.isEmpty()) {
        select(selected);
    } else if (picks.waves.size() == 1 && picks.aafs.isEmpty()) {
        // Explicitly dropping just one WAVE is itself a selection.
        select(waves.first());
    } else {
        if (!result.aaf.isEmpty()) {
            select(result.aaf);
            if (result.info.error.isEmpty()) return result;
            result.aaf.clear();
            if (waves.isEmpty()) return result;
        }
        if (waves.size() == 1) {
            select(waves.first());
        } else if (waves.size() > 1 || aafs.size() > 1) {
            result.path.clear();
            result.info.error = tr("Several sources found. Select one from Audio source.");
        } else {
            result.info.error = tr("No mix found. Select a WAV, an embedded AAF or a guide movie.");
        }
    }
    return result;
}

} // namespace atk::media
