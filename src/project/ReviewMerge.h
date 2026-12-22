#pragma once

#include "project/ProjectSerializer.h"

namespace atk::project {

/// Inputs are immutable snapshots. Their source paths need not be reachable.
struct ReviewInput {
    ProjectDocument document;
    QString anonymousAuthor;
};

enum class ReviewConflict { Ask, KeepDestination, KeepBoth };

struct ReviewMergeOptions {
    bool ignoreExtension = true;
    bool caseSensitive = false;
    bool includeEmpty = false;
    bool protectNewAuthors = true;
    QString postingAuthor;
    static constexpr int kSkip = -1;
    static constexpr int kAdd = -2;
    // Keys refer to input positions before filtering. The value is a destination
    // slot (existing index or base size + first input position), kSkip or kAdd.
    QHash<int, int> choices;
    QHash<int, ReviewConflict> conflicts;
};

struct ReviewMergeRow {
    int input = 0;
    int source = 0;
    int position = 0;
    int destination = -1;
    QVector<int> candidates;
    bool add = false;
    bool offline = false;
    bool skipped = false;
    int drawings = 0;
    int comments = 0;
    int duplicates = 0;
    int conflicts = 0;
    QStringList differences;
    bool needsChoice = false;
};

struct ReviewMergeChange {
    struct Updated {
        QUuid clip;
        annotation::SourceAnnotations before;
        annotation::SourceAnnotations after;
    };
    QVector<Updated> updates;
    QVector<SourceEntry> additions;
    QSet<QString> protect;
    QStringList addedCategories;
    QVector<annotation::BrushTip> tips;

    bool empty() const { return updates.isEmpty() && additions.isEmpty(); }
};

struct ReviewMergePlan {
    QVector<ReviewMergeRow> rows;
    QMap<int, QString> destinations;
    ReviewMergeChange change;
    int pending = 0;
    int merged = 0;
    int offline = 0;
    int duplicates = 0;
    int conflicts = 0;
    QString error;
    bool ready() const { return error.isEmpty() && pending == 0 && !change.empty(); }
};

/// Read JSON and embedded assets only. The second step is optional. It can
/// mark exact local references as available without opening a single movie.
SerializerResult readReviewInputs(QVector<ReviewInput>& result, const QStringList& paths,
                                  const media::ImageSourceOptions& defaults,
                                  const std::function<bool()>& canceled = {});
void checkLocalReviewPaths(QVector<ReviewInput>& inputs, const std::function<bool()>& canceled = {});

QString reviewFileKey(const SourceEntry& entry, const ReviewMergeOptions& options);
/// Pure planning. Does not query paths, decode media, publish brush tips or edit a project.
ReviewMergePlan planReviewMerge(const QVector<SourceEntry>& current, const QSet<QString>& locks,
                                const QStringList& categories, const QVector<ReviewInput>& inputs,
                                const ReviewMergeOptions& options);

} // namespace atk::project
