#pragma once

#include "annotation/BrushTip.h"
#include "project/Project.h"

#include <QString>

#include <functional>
#include <utility>

namespace atk::project {

/// Data only. A worker can prepare this without using the live GUI project
/// or publishing any brush tips from a canceled open.
struct ProjectDocument {
    QString name;
    QString filePath;
    QVector<SourceEntry> entries;
    QUuid currentId;
    QString exportFolder;
    std::optional<exporter::ExportBurnIns> burnIns;
    QStringList categories;
    QVector<annotation::BrushTip> tips;
    QSet<QString> lockedAuthors;
    std::optional<timeline::ReviewSequence> sequence;

    void applyTo(Project& project) &&;
};

/// Result of a load or save attempt.
struct SerializerResult {
    bool ok = false;
    QString errorMessage;

    static SerializerResult success() { return { true, {} }; }
    static SerializerResult failure(QString message) { return { false, std::move(message) }; }
};

/// Reads and writes the ATK Player project format.
///
/// PLANNED FORMAT -- ".atkproj", UTF-8 JSON, one object per file:
///
///     {
///       "formatVersion": 1,
///       "application": "ATK Player",
///       "name": "Shot 040 review",
///       "sources": [
///         {
///           "id": "src-0",
///           "path": "shots/sh040_v012.mov",   // relative to the project file
///           "frameOffset": 0,
///           "playbackRange": { "start": 12, "end": 96, "enabled": true },
///           "bookmarks": [
///             { "frame": 24, "name": "contact", "note": "foot slides", "color": 3 }
///           ]
///         }
///       ],
///       "playlist": [ "src-0" ],
///       "compare": { "a": "src-0", "b": null, "layout": "horizontal", "bOffset": 0 }
///     }
///
/// Design rules the implementation must follow:
///   - Media paths are stored relative to the project file when the media sits
///     at or below it, absolute otherwise, so a review folder stays portable
///     between machines.
///   - "formatVersion" is checked on load; a newer version is refused with a
///     clear message rather than partially parsed.
///   - Unknown keys are preserved on round-trip where practical, so an older
///     build does not silently strip a newer build's data.
class ProjectSerializer {
public:
    /// Canonical file extension, without the dot.
    static QString fileExtension();
    /// Filter string for QFileDialog.
    static QString fileDialogFilter();

    /// Writes `project` to `filePath`.
    static SerializerResult save(const Project& project, const QString& filePath);

    /// Writes a Save As snapshot whose serialized name is derived from the
    /// destination filename. The live project is never mutated.
    static SerializerResult saveAs(const Project& project, const QString& filePath);

    /// Replaces the contents of `project` with the file at `filePath`.
    ///
    /// Still-image sources carry their hold in an optional "still" object.
    /// `defaultStill` is used only for a still-image source saved without one;
    /// a present but malformed object rejects the project.
    static SerializerResult load(Project& project, const QString& filePath,
                                 const media::ImageSourceOptions& defaultStill = {});
    enum class MediaAccess { CheckReferences, ProjectOnly };
    static SerializerResult read(ProjectDocument& document, const QString& filePath,
                                 const media::ImageSourceOptions& defaultStill,
                                 const std::function<bool()>& canceled = {},
                                 MediaAccess access = MediaAccess::CheckReferences);
};

} // namespace atk::project
