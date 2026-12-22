#pragma once

#include <QStringList>
#include <QUuid>
#include <QVector>

namespace atk::project { struct SourceEntry; }

namespace atk::review {

enum class CutOrigin { Filename, Marker, Unknown, Overlap };

/// One selectable group of instructions. Never retain decoded pictures,
/// project pointers or mutable annotation objects in the copy dialog.
struct RetakeInstruction {
    struct Comment {
        QString text;
        bool resolved;
    };

    QUuid clip;
    int position = 0;
    QString filename;
    qint64 frame = 0;
    QString author;
    QString cut;
    QString take;
    CutOrigin origin = CutOrigin::Unknown;
    QString marker;
    QVector<Comment> comments;
    QStringList drawingText;
    bool artwork = false;

    QStringList directions(bool includeResolved) const;
};

struct RetakeRow {
    QString cut;
    QString take;
    QString body;
    QStringList takes;
    QVector<int> members;
    bool mixedTakes() const { return takes.size() > 1; }
};

QVector<RetakeInstruction> retakeInstructions(const QVector<project::SourceEntry>& playlist);
/// Input indices are in playlist / source frame order. Unknown cuts remain
/// separate until assigned by the user. No matching across different authors.
QVector<RetakeRow> retakeRows(const QVector<RetakeInstruction>& source, const QVector<int>& indices,
                              bool includeResolved);

enum class RetakeColumns { All, Cut, Body };

struct SheetClipboard {
    QString html;
    QString text;
};

/// D, E, F are the only logical values. An optional span for F:H never
/// creates blank placeholders in the other columns or in the text fallback.
SheetClipboard retakeClipboard(const QVector<RetakeRow>& rows, RetakeColumns columns, bool mergeBody);

} // namespace atk::review
