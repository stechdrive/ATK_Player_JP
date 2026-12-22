#pragma once

#include "annotation/AnnotationTypes.h"

#include <QSet>

#include <optional>

namespace atk::annotation {

// An empty name is a real layer (anonymous). An empty inclusive set means
// nobody, an empty exclusion set means everyone.
struct AuthorFilter {
    QSet<QString> names;
    bool includeOnly = false;

    bool accepts(const QString& name) const { return names.contains(name) == includeOnly; }
    bool all() const { return !includeOnly && names.isEmpty(); }
    static AuthorFilter only(const QString& name) { return {{name}, true}; }
    friend bool operator==(const AuthorFilter&, const AuthorFilter&) = default;
};

struct ReviewLayers {
    QSet<QString> hidden;
    QSet<QString> locked;
    std::optional<QString> solo;

    AuthorFilter visible() const { return solo ? AuthorFilter::only(*solo) : AuthorFilter{hidden}; }
    bool editable(const QString& author) const
    {
        return !locked.contains(author) && (solo ? *solo == author : !hidden.contains(author));
    }
};

struct AuthorCount {
    int notes = 0;
    int drawings = 0;

    friend bool operator==(const AuthorCount&, const AuthorCount&) = default;
};
using AuthorCounts = QMap<QString, AuthorCount>;

void countAuthors(AuthorCounts& counts, const SourceAnnotations& source);
SourceAnnotations filterAuthors(const SourceAnnotations& source, const AuthorFilter& filter);

/// A display frame may contain several held drawings from different source frames.
struct DisplayAnnotations {
    FrameAnnotation frame;
    QMap<QString, int64_t> origins;
    int64_t originOf(quint64 itemId) const;
};

/// The visible subset, indexed on edit or visibility change, not during playback.
/// Each author's drawing holds up to their own next drawing. Notes never hold.
class AnnotationView {
public:
    void reset(const SourceAnnotations& source, const AuthorFilter& filter);
    const SourceAnnotations& visible() const { return m_visible; }
    DisplayAnnotations at(int64_t frame, bool hold) const;

private:
    SourceAnnotations m_visible;
    QMap<QString, QVector<int64_t>> m_drawings;
};

} // namespace atk::annotation
