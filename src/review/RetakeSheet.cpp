#include "review/RetakeSheet.h"

#include "project/Project.h"
#include "timeline/CutName.h"

#include <QCoreApplication>
#include <QHash>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>

#include <algorithm>
#include <utility>

namespace atk::review {
namespace {

QString normalized(QString text)
{
    return text.replace(QStringLiteral("\r\n"), QStringLiteral("\n")).replace(QLatin1Char('\r'), QLatin1Char('\n'));
}

void assignCut(RetakeInstruction& group, const timeline::CutName& file, const timeline::FootageMarkers& markers,
               bool hasCutList)
{
    const auto* active = markers.active(group.frame);
    if (active) {
        if (active->silent) return;
        group.marker = active->label.trimmed();
        // Both pictures are on screen. The artist may be referring to
        // either of them, even when the incoming cut has a clear label.
        if (active->outgoing && group.frame - active->frame < active->outgoing->frames
            && active->outgoing->label != active->label) {
            group.origin = CutOrigin::Overlap;
            group.marker = active->outgoing->label + QStringLiteral(" ↔ ") + active->label;
            return;
        }
        if (!group.marker.isEmpty()) {
            const auto name = timeline::identifyCut(group.marker, timeline::CutNameSource::Marker);
            if (!name.cut.isEmpty()) {
                group.cut = name.cut;
                group.take = name.take.isEmpty() && name.cut == file.cut ? file.take : name.take;
                group.origin = CutOrigin::Marker;
            }
            return;
        }
    }
    // A manually set counter offset with no cut label is common on a
    // single clip. Never carry the filename through a gap in a cut list.
    if (!hasCutList && !file.cut.isEmpty()) {
        group.cut = file.cut;
        group.take = file.take;
        group.origin = CutOrigin::Filename;
    }
}

QString bullet(qsizetype n)
{
    if (n <= 20) return QChar(ushort(0x2460 + n - 1));
    if (n <= 35) return QChar(ushort(0x3251 + n - 21));
    if (n <= 50) return QChar(ushort(0x32b1 + n - 36));
    return QStringLiteral("（%1）").arg(n);
}

struct AuthorBlock {
    QString author;
    QStringList lines;
};

struct CutBlock {
    RetakeRow row;
    QHash<QString, int> authorIndices;
    QVector<AuthorBlock> authors;
};

QString tsvCell(QString value)
{
    // An edited field may start with a formula character. The HTML is
    // explicitly typed as text. Protect plain spreadsheet readers as well.
    const auto trimmed = QStringView(value).trimmed();
    if (!trimmed.isEmpty() && QStringLiteral("=+-@").contains(trimmed.front())) value.prepend(QLatin1Char('\''));
    if (value.contains(QLatin1Char('\n')) || value.contains(QLatin1Char('\t')) || value.contains(QLatin1Char('"'))) {
        value.replace(QStringLiteral("\""), QStringLiteral("\"\""));
        return QLatin1Char('"') + value + QLatin1Char('"');
    }
    return value;
}

QString htmlCell(const QString& value, bool merge)
{
    // Advertise an explicit string value even for 001 or 001A. Supply
    // real HTML cells and same-cell breaks for ordinary table readers.
    const QJsonObject stringValue{{QStringLiteral("1"), 2}, {QStringLiteral("2"), value}};
    const auto metadata = QString::fromUtf8(QJsonDocument(stringValue).toJson(QJsonDocument::Compact)).toHtmlEscaped();
    QString content = value.toHtmlEscaped();
    content.replace(QLatin1Char('\t'), QStringLiteral("&#9;"));
    content.replace(QLatin1Char('\n'), QStringLiteral("<br style=\"mso-data-placement:same-cell\"/>"));
    return QStringLiteral("<td") + (merge ? QStringLiteral(" colspan=\"3\"") : QString())
        + QStringLiteral(" style=\"white-space:pre-wrap;mso-number-format:'\\@'\" data-sheets-value=\"")
        + metadata + QStringLiteral("\">") + content + QStringLiteral("</td>");
}

} // namespace

QStringList RetakeInstruction::directions(bool includeResolved) const
{
    QStringList lines;
    QSet<QString> seen;
    const auto append = [&](const QString& value) {
        const auto text = normalized(value);
        const auto key = text.trimmed();
        if (key.isEmpty() || seen.contains(key)) return;
        seen.insert(key);
        lines.append(text);
    };
    for (const auto& note : comments)
        if (includeResolved || !note.resolved) append(note.text);
    for (const auto& text : drawingText) append(text);
    if (lines.isEmpty() && artwork)
        lines.append(QCoreApplication::translate("RetakeSheet", "See on-screen directions (%1, source frame %2)")
                         .arg(filename, QString::number(frame + 1)));
    return lines;
}

QVector<RetakeInstruction> retakeInstructions(const QVector<project::SourceEntry>& playlist)
{
    QVector<RetakeInstruction> result;
    for (int i = 0; i < playlist.size(); ++i) {
        const auto& entry = playlist.at(i);
        if (entry.annotations.isEmpty()) continue;
        const QString path = entry.source ? entry.source->filePath() : entry.storedPath;
        const auto filename = path.section(QLatin1Char('/'), -1).section(QLatin1Char('\\'), -1);
        const auto file = timeline::identifyCut(filename, timeline::CutNameSource::Media);
        const auto& markers = entry.footageMarkers.items();
        const bool cutList = std::any_of(markers.cbegin(), markers.cend(), [](const auto& m) {
            return m.imported || m.silent || m.outgoing || !m.label.trimmed().isEmpty();
        });
        for (const auto& frame : entry.annotations.frames()) {
            RetakeInstruction base;
            base.clip = entry.id;
            base.position = i + 1;
            base.filename = filename;
            base.frame = frame.frame;
            assignCut(base, file, entry.footageMarkers, cutList);
            QHash<QString, qsizetype> indices;
            const auto group = [&](const QString& author) -> RetakeInstruction& {
                const auto it = indices.constFind(author);
                if (it != indices.cend()) return result[*it];
                indices.insert(author, result.size());
                result.append(base);
                result.last().author = author;
                return result.last();
            };
            for (const auto& note : frame.notes) group(note.author).comments.append({note.text, note.resolved});
            for (const auto& item : frame.items) {
                auto& author = group(item.author);
                if (item.tool == annotation::AnnotationTool::Text && !item.text.trimmed().isEmpty())
                    author.drawingText.append(item.text);
                else
                    author.artwork = true;
            }
        }
    }
    return result;
}

QVector<RetakeRow> retakeRows(const QVector<RetakeInstruction>& source, const QVector<int>& indices,
                              bool includeResolved)
{
    QHash<QString, int> byCut;
    QVector<CutBlock> cuts;
    for (int index : indices) {
        const auto& group = source.at(index);
        const auto lines = group.directions(includeResolved);
        if (lines.isEmpty()) continue;
        const auto number = group.cut.trimmed();
        const auto id = number.toCaseFolded();
        int cutIndex = byCut.value(id, -1);
        if (cutIndex < 0) {
            cutIndex = int(cuts.size());
            if (!id.isEmpty()) byCut.insert(id, cutIndex);
            cuts.emplaceBack().row.cut = number;
        }
        auto& block = cuts[cutIndex];
        block.row.members.append(index);
        const auto take = group.take.trimmed();
        if (!take.isEmpty() && !block.row.takes.contains(take, Qt::CaseInsensitive)) block.row.takes.append(take);
        int person = block.authorIndices.value(group.author, -1);
        if (person < 0) {
            person = int(block.authors.size());
            block.authorIndices.insert(group.author, person);
            block.authors.emplaceBack().author = group.author;
        }
        block.authors[person].lines += lines;
    }

    QVector<RetakeRow> result;
    for (auto& block : cuts) {
        QStringList sections;
        if (block.row.takes.size() == 1) block.row.take = block.row.takes.first();
        for (const auto& author : std::as_const(block.authors)) {
            const QString heading = author.author.isEmpty() ? QCoreApplication::translate("RetakeSheet", "Anonymous")
                                                            : author.author;
            QStringList lines{QStringLiteral("【%1】").arg(heading)};
            for (qsizetype i = 0; i < author.lines.size(); ++i) lines.append(bullet(i + 1) + author.lines.at(i));
            sections.append(lines.join(QLatin1Char('\n')));
        }
        block.row.body = sections.join(QStringLiteral("\n\n"));
        result.append(std::move(block.row));
    }
    return result;
}

SheetClipboard retakeClipboard(const QVector<RetakeRow>& rows, RetakeColumns columns, bool mergeBody)
{
    SheetClipboard data;
    if (rows.isEmpty()) return data;
    data.html = QStringLiteral("<html><head><meta charset=\"utf-8\"/></head><body><table data-sheets-root=\"1\"><tbody>");
    for (const auto& row : rows) {
        data.html += QStringLiteral("<tr>");
        QStringList fields;
        const auto add = [&](const QString& value, bool merge = false) {
            const auto text = normalized(value);
            data.html += htmlCell(text, merge);
            fields.append(tsvCell(text));
        };
        if (columns != RetakeColumns::Body) add(row.cut);
        if (columns == RetakeColumns::All) add(row.take);
        if (columns != RetakeColumns::Cut) add(row.body, mergeBody);
        data.html += QStringLiteral("</tr>");
        if (!data.text.isEmpty()) data.text += QLatin1Char('\n');
        data.text += fields.join(QLatin1Char('\t'));
    }
    data.html += QStringLiteral("</tbody></table></body></html>");
    return data;
}

} // namespace atk::review
