#include "timeline/CutName.h"

#include <QFileInfo>
#include <QRegularExpression>

namespace atk::timeline {

CutName identifyCut(const QString& name, CutNameSource source)
{
    // Avid can put the name in the reel field, Premiere in a clip comment.
    // No existence, directory or metadata checks are needed for offline clips.
    const QString file = name.section(QLatin1Char('/'), -1).section(QLatin1Char('\\'), -1).trimmed();
    const QString stem = (source == CutNameSource::Marker ? file : QFileInfo(file).completeBaseName()).toUpper();
    static const QRegularExpression filler(QStringLiteral(
        R"(^(?:BL|BLACK|WHITE|黒味?|白味?|OP|ED|CM|TEIKYO|YOKOKU|提供|予告|CB|カラーバー|\d*COUNT)(?:[\d_ .(-].*)?$)"));
    static const QRegularExpression named(QStringLiteral(
        R"((?:^|[_. -])(?:C(?:UT)?[_. -]?(\d{1,5}[A-Z]?(?:_\d{3,5}[A-Z]?)?)|(EC))(?=[_. -]|$))"));
    static const QRegularExpression composite(QStringLiteral(
        R"((?:^|[_. -])(?:ALL|ROLL|REEL|PART|SEQ)[_. -]*\d*(?=[_. -]|$))"));
    static const QRegularExpression episode(QStringLiteral(
        R"((?:^|[_. -])(?:EP(?:ISODE)?[_. -]*\d+|第\d+話)(?=[_. -]|$))"));
    static const QRegularExpression afterEpisode(QStringLiteral(
        R"((?:^|[_. -])\d{1,2}[_. -](\d{3,5}[A-Z]?)$)"));
    static const QRegularExpression beforeSuffix(QStringLiteral(
        R"((?:^|[_. -])((?:\d{3,5}[A-Z]?_)?\d{2,5}[A-Z]?)(?=[_. -](?:T(?:AKE)?\d+[A-Z]?|[SF]\d+)(?:[_. -]|$)))"));
    static const QRegularExpression bare(QStringLiteral(R"(^(\d{3,5}[A-Z]?(?:_\d{3,5}[A-Z]?)?)$)"));
    static const QRegularExpression marker(QStringLiteral(R"(^(\d{1,5}[A-Z]?(?:_\d{3,5}[A-Z]?)?)$)"));
    static const QRegularExpression joined(QStringLiteral(R"((?:^|[_. -])(\d{3,5}[A-Z]?_\d{3,5}[A-Z]?)$)"));
    static const QRegularExpression take(QStringLiteral(R"((?:^|[_. -])(T(?:AKE)?\d+[A-Z]?)(?=[_. -]|$))"));
    static const QRegularExpression length(QStringLiteral(R"((?:^|[_. -])F(\d+)(?:[_. -]|$))"));
    CutName result;
    result.filler = filler.match(stem).hasMatch();
    if (result.filler) return result;
    result.sourceLength = length.match(stem).captured(1).toLongLong();
    auto names = named.globalMatch(stem);
    if (names.hasNext()) {
        const auto explicitCut = names.next();
        if (names.hasNext() && source != CutNameSource::Edl) return result;
        result.cut = explicitCut.captured(2).isEmpty() ? explicitCut.captured(1) : explicitCut.captured(2);
    } else if (!composite.match(stem).hasMatch()) {
        // Remove only explicitly identified episode tokens. A cut may
        // follow one, but the episode itself must never become the cut.
        const auto candidate = QString(stem).remove(episode);
        auto id = beforeSuffix.match(candidate);
        // Keep the EDL reader's original shorthand. A short unprefixed
        // number on a standalone file can just as easily be an episode.
        if (source == CutNameSource::Media && id.captured(1).size() < 3) id = {};
        if (!id.hasMatch()) id = joined.match(candidate);
        if (!id.hasMatch() && source == CutNameSource::Media) id = afterEpisode.match(candidate);
        if (!id.hasMatch()) id = (source == CutNameSource::Marker ? marker : bare).match(stem);
        result.cut = id.captured(1);
    }
    if (!result.cut.isEmpty()) result.take = take.match(stem).captured(1);
    return result;
}

} // namespace atk::timeline
