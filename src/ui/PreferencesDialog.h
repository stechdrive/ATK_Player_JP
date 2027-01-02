#pragma once

#include "media/MediaMetadata.h"
#include "ui/FootageOverlay.h"

#include <QDialog>
#include <QHash>

class QCheckBox;
class QComboBox;
class QKeySequence;
class QKeySequenceEdit;
class QLineEdit;
class QPushButton;
class QTableWidget;
class QSpinBox;
class QLabel;

namespace atk::media { struct VideoFrame; }

namespace atk::ui {

class FootagePreview;

class ApplicationSettings;
class CommandRegistry;

/// Edits an isolated draft. Nothing reaches QSettings or live QActions until
/// MainWindow accepts the dialog.
class PreferencesDialog : public QDialog {
    Q_OBJECT
public:
    PreferencesDialog(const ApplicationSettings& settings,
                      const CommandRegistry& commands,
                      QWidget* parent = nullptr);

    QString language() const;
    bool hardwareDecodingEnabled() const;
    FootageOverlay footageOverlay() const;
    void setFootagePreview(const media::VideoFrame& frame, media::FrameRate rate);
    bool reverseStepSound() const;
    bool restoreWindowLayout() const;
    bool audioScrubEnabled() const;
    bool frameStepAudioEnabled() const;
    bool bookmarkSnapEnabled() const;
    bool reopenLastProject() const;
    bool showLibraryAtStartup() const;
    bool updateChecksEnabled() const;
    void setLastUpdateAttempt(const QDateTime& time);
    bool apiEnabled() const;
    int apiPort() const;
    int stillImageHoldFrames() const;
    media::FrameRate imageSequenceFrameRate() const;
    void setApiRuntimeStatus(const QString& status);
    bool resetAllRequested() const { return m_resetAllRequested; }
    const QHash<QString, QString>& shortcuts() const { return m_shortcuts; }

    /// Returns the stable key of another command using `sequence`, or empty.
    static QString conflictingCommand(const QHash<QString, QString>& shortcuts,
                                      const QString& commandKey,
                                      const QKeySequence& sequence);

signals:
    void checkForUpdatesRequested();

private:
    void populateShortcutTable();
    void filterShortcuts();
    void loadSelectedShortcut();
    void assignSelectedShortcut(const QKeySequence& sequence);
    void resetSelectedShortcut();
    void resetAllShortcuts();
    void resetPreferencesDraft();
    void updateShortcutRow(const QString& commandKey);

    void loadFootage(const FootageOverlay& settings);
    void updateFootagePreview();
    QComboBox* m_language = nullptr;
    QCheckBox* m_hardware = nullptr;
    QCheckBox* m_footageVisible = nullptr;
    QComboBox* m_footageBase = nullptr;
    QSpinBox* m_footageOffset = nullptr;
    QComboBox* m_footageCorner = nullptr;
    QSpinBox* m_footageSize = nullptr;
    FootagePreview* m_footagePreview = nullptr;
    QLabel* m_previewTitle = nullptr;
    QCheckBox* m_reverseStepSound = nullptr;
    QCheckBox* m_restoreLayout = nullptr;
    QCheckBox* m_reopenLast = nullptr;
    QCheckBox* m_showLibrary = nullptr;
    QCheckBox* m_updateChecks = nullptr;
    QLabel* m_updateStatus = nullptr;
    QCheckBox* m_audioScrub = nullptr;
    QCheckBox* m_frameStepAudio = nullptr;
    QCheckBox* m_bookmarkSnap = nullptr;
    QCheckBox* m_apiEnabled = nullptr;
    QSpinBox* m_apiPort = nullptr;
    QSpinBox* m_stillHoldFrames = nullptr;
    QComboBox* m_sequenceFrameRate = nullptr;
    QLabel* m_apiStatus = nullptr;
    QLineEdit* m_shortcutSearch = nullptr;
    QTableWidget* m_shortcutTable = nullptr;
    QKeySequenceEdit* m_shortcutEdit = nullptr;
    QPushButton* m_clearShortcut = nullptr;
    QPushButton* m_resetSelected = nullptr;
    QHash<QString, QString> m_shortcuts;
    bool m_loadingShortcut = false;
    bool m_resetAllRequested = false;
};

} // namespace atk::ui
