#include "ui/PreferencesDialog.h"

#include "core/commands/CommandDefinitions.h"
#include "core/Version.h"
#include "media/VideoFrame.h"
#include "platform/VideoDevice.h"
#include "ui/Theme.h"
#include "ui/ApplicationSettings.h"
#include "ui/commands/CommandRegistry.h"

#include <QAction>
#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QHeaderView>
#include <QHBoxLayout>
#include <QKeySequence>
#include <QKeySequenceEdit>
#include <QLineEdit>
#include <QLabel>
#include <QMessageBox>
#include <QPainter>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QTableWidget>
#include <QTabWidget>
#include <QVBoxLayout>
#include <limits>

namespace atk::ui {

// Preview a snapshot without seeking, changing playback, or applying settings.
class FootagePreview final : public QWidget {
public:
    explicit FootagePreview(QWidget* parent) : QWidget(parent)
    {
        setObjectName(QStringLiteral("FootagePreview"));
        setMinimumHeight(104);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    }

    FootageOverlay overlay;
    QImage picture;
    // The labelled example is the 24th picture of a 24 fps clip.
    qint64 index = 23;
    media::FrameRate rate{24, 1};

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter painter(this);
        painter.fillRect(rect(), theme::viewerBackground());
        QRectF area(rect());
        if (picture.isNull()) {
            painter.fillRect(area, theme::controlBackground());
        } else {
            area.setSize(picture.size().scaled(size(), Qt::KeepAspectRatio));
            area.moveCenter(QRectF(rect()).center());
            painter.setRenderHint(QPainter::SmoothPixmapTransform);
            painter.drawImage(area, picture);
        }
        overlay.paint(painter, area, index, rate);
    }
};

PreferencesDialog::PreferencesDialog(const ApplicationSettings& settings,
                                     const CommandRegistry& registry,
                                     QWidget* parent)
    : QDialog(parent)
{
    setObjectName(QStringLiteral("PreferencesDialog"));
    setWindowTitle(tr("Preferences"));
    setModal(true);
    resize(620, 500);

    auto* root = new QVBoxLayout(this);
    auto* tabs = new QTabWidget(this);

    auto* general = new QWidget(tabs);
    auto* generalLayout = new QVBoxLayout(general);
    auto* languageForm = new QFormLayout;
    m_language = new QComboBox(general);
    m_language->setObjectName(QStringLiteral("InterfaceLanguage"));
    m_language->addItem(QStringLiteral("日本語"), QStringLiteral("ja"));
    m_language->addItem(QStringLiteral("English"), QStringLiteral("en"));
    m_language->setCurrentIndex(m_language->findData(settings.language()));
    languageForm->addRow(tr("Language (restart to apply)"), m_language);
    generalLayout->addLayout(languageForm);
    m_hardware = new QCheckBox(tr("Use hardware decoding for playback (next time a clip opens)"), general);
    m_hardware->setObjectName(QStringLiteral("HardwareDecoding"));
    m_hardware->setChecked(settings.hardwareDecodingEnabled());
    m_hardware->setVisible(platform::hasVideoDeviceBackend);
    m_hardware->setToolTip(tr("Uses D3D11VA on supported Windows systems. Unsupported formats use the CPU. "
                              "Applies to the main viewer only. Check Media Information for the active decoder."));
    generalLayout->addWidget(m_hardware);
    m_restoreLayout = new QCheckBox(tr("Restore window size, position and dock layout on startup"), general);
    m_restoreLayout->setObjectName(QStringLiteral("RestoreWindowLayout"));
    m_restoreLayout->setChecked(settings.restoreWindowLayout());
    generalLayout->addWidget(m_restoreLayout);
    m_reopenLast = new QCheckBox(tr("Reopen last project on startup"), general);
    m_reopenLast->setObjectName(QStringLiteral("ReopenLastProject"));
    m_reopenLast->setChecked(settings.reopenLastProject());
    generalLayout->addWidget(m_reopenLast);
    m_showLibrary = new QCheckBox(tr("Show the Review Library when the player starts without a file"), general);
    m_showLibrary->setObjectName(QStringLiteral("ShowLibraryAtStartup"));
    m_showLibrary->setToolTip(tr("Files opened by double-click, or sent from Maya or Harmony, always open "
                                 "straight in the player."));
    m_showLibrary->setChecked(settings.showLibraryAtStartup());
    generalLayout->addWidget(m_showLibrary);

    auto* updates = new QGroupBox(tr("Updates"), general);
    auto* updatesLayout = new QVBoxLayout(updates);
    m_updateChecks = new QCheckBox(tr("Check GitHub for updates at startup every 7 days"), updates);
    m_updateChecks->setObjectName(QStringLiteral("AutomaticUpdateChecks"));
    m_updateChecks->setChecked(settings.automaticUpdatesEnabled());
    updatesLayout->addWidget(m_updateChecks);
    auto* note = new QLabel(tr("Only release information is requested from api.github.com. No media, file names "
                               "or project data are sent. Download updates yourself in your browser."), updates);
    note->setWordWrap(true);
    updatesLayout->addWidget(note);
    auto* row = new QHBoxLayout;
    m_updateStatus = new QLabel(updates);
    m_updateStatus->setObjectName(QStringLiteral("UpdateStatus"));
    setLastUpdateAttempt(settings.lastUpdateAttempt());
    auto* check = new QPushButton(tr("Check now"), updates);
    check->setObjectName(QStringLiteral("CheckUpdatesNow"));
    check->setAutoDefault(false);
    connect(check, &QPushButton::clicked, this, &PreferencesDialog::checkForUpdatesRequested);
    row->addWidget(m_updateStatus, 1);
    row->addWidget(check);
    updatesLayout->addLayout(row);
    generalLayout->addWidget(updates);
    auto* resetPreferences = new QPushButton(tr("Reset Preferences to Defaults"), general);
    resetPreferences->setObjectName(QStringLiteral("ResetPreferences"));
    generalLayout->addWidget(resetPreferences, 0, Qt::AlignLeft);
    generalLayout->addStretch();
    tabs->addTab(general, tr("General"));

    auto* review = new QWidget(tabs);
    auto* reviewLayout = new QVBoxLayout(review);
    m_audioScrub = new QCheckBox(tr("Audio Scrub"), review);
    m_audioScrub->setObjectName(QStringLiteral("PreferenceAudioScrub"));
    m_audioScrub->setChecked(settings.audioScrubEnabled());
    m_frameStepAudio = new QCheckBox(tr("Frame-Step Audio"), review);
    m_frameStepAudio->setObjectName(QStringLiteral("PreferenceFrameStepAudio"));
    m_frameStepAudio->setChecked(settings.frameStepAudioEnabled());
    m_bookmarkSnap = new QCheckBox(tr("Snap to Bookmarks"), review);
    m_bookmarkSnap->setObjectName(QStringLiteral("PreferenceBookmarkSnap"));
    m_bookmarkSnap->setChecked(settings.bookmarkSnapEnabled());
    reviewLayout->addWidget(m_audioScrub);
    reviewLayout->addWidget(m_frameStepAudio);
    m_reverseStepSound = new QCheckBox(tr("Reverse sound when stepping backward"), review);
    m_reverseStepSound->setObjectName(QStringLiteral("ReverseStepSound"));
    m_reverseStepSound->setChecked(settings.reverseStepSound());
    reviewLayout->addWidget(m_reverseStepSound);
    m_reverseStepSound->setEnabled(m_frameStepAudio->isChecked());
    connect(m_frameStepAudio, &QCheckBox::toggled, m_reverseStepSound, &QWidget::setEnabled);
    reviewLayout->addWidget(m_bookmarkSnap);

    auto* stillForm = new QFormLayout;
    m_stillHoldFrames = new QSpinBox(review);
    m_stillHoldFrames->setObjectName(QStringLiteral("PreferenceStillHoldFrames"));
    m_stillHoldFrames->setRange(ApplicationSettings::minimumStillImageHoldFrames(),
                                ApplicationSettings::maximumStillImageHoldFrames());
    m_stillHoldFrames->setSuffix(tr(" frames"));
    m_stillHoldFrames->setValue(settings.stillImageHoldFrames());
    stillForm->addRow(tr("Still image duration"), m_stillHoldFrames);
    m_sequenceFrameRate = new QComboBox(review);
    m_sequenceFrameRate->setObjectName(QStringLiteral("PreferenceSequenceFrameRate"));
    for (const media::FrameRate& rate : media::imageFrameRatePresets())
        m_sequenceFrameRate->addItem(media::frameRateLabel(rate));
    const auto selectRate = [this](const media::FrameRate& rate) {
        const int index = static_cast<int>(media::imageFrameRatePresets().indexOf(rate));
        m_sequenceFrameRate->setCurrentIndex(index >= 0 ? index : 1);
    };
    selectRate(settings.imageSequenceFrameRate());
    stillForm->addRow(tr("Image sequence and still rate"), m_sequenceFrameRate);
    reviewLayout->addLayout(stillForm);
    auto* stillNote = new QLabel(
        tr("Apply to images added from now on. Existing sources keep their own duration "
           "and rate (Sources panel → Frame Rate...), so saved bookmarks stay valid."),
        review);
    stillNote->setWordWrap(true);
    reviewLayout->addWidget(stillNote);
    reviewLayout->addStretch();
    tabs->addTab(review, tr("Review"));

    auto* counter = new QWidget(tabs);
    auto* counterForm = new QFormLayout(counter);
    m_footageVisible = new QCheckBox(tr("Show frame number / seconds + frames"), counter);
    m_footageVisible->setObjectName(QStringLiteral("FootageVisible"));
    m_footageBase = new QComboBox(counter);
    m_footageBase->setObjectName(QStringLiteral("FootageBase"));
    m_footageBase->addItems({tr("Start at 1"), tr("Start at 0")});
    m_footageOffset = new QSpinBox(counter);
    m_footageOffset->setObjectName(QStringLiteral("FootageOffset"));
    m_footageOffset->setRange(std::numeric_limits<int>::min(), std::numeric_limits<int>::max());
    m_footageOffset->setSuffix(tr(" frames"));
    m_footageCorner = new QComboBox(counter);
    m_footageCorner->addItems({tr("Bottom right"), tr("Bottom left")});
    m_footageSize = new QSpinBox(counter);
    m_footageSize->setRange(10, 72);
    m_footageSize->setSuffix(tr(" px at 1920 × 1080"));
    loadFootage(settings.footageOverlay());
    counterForm->addRow(m_footageVisible);
    counterForm->addRow(tr("First frame"), m_footageBase);
    counterForm->addRow(tr("Display offset"), m_footageOffset);
    counterForm->addRow(tr("Position"), m_footageCorner);
    counterForm->addRow(tr("Text size"), m_footageSize);
    auto* hint = new QLabel(tr("At 24 fps, frame 24 reads 024 / 01+00. The display offset applies before the first "
                               "footage marker or when there are no markers. F starts a new cut at 1 or 0."), counter);
    hint->setWordWrap(true);
    counterForm->addRow(hint);
    m_previewTitle = new QLabel(counter);
    m_previewTitle->setObjectName(QStringLiteral("FootagePreviewTitle"));
    m_footagePreview = new FootagePreview(counter);
    counterForm->addRow(m_previewTitle);
    counterForm->addRow(m_footagePreview);
    const auto preview = &PreferencesDialog::updateFootagePreview;
    updateFootagePreview();
    connect(m_footageVisible, &QCheckBox::toggled, this, preview);
    connect(m_footageBase, &QComboBox::currentIndexChanged, this, preview);
    connect(m_footageOffset, &QSpinBox::valueChanged, this, preview);
    connect(m_footageCorner, &QComboBox::currentIndexChanged, this, preview);
    connect(m_footageSize, &QSpinBox::valueChanged, this, preview);
    tabs->addTab(counter, tr("Footage Counter"));

    auto* integrations = new QWidget(tabs);
    auto* integrationsLayout = new QFormLayout(integrations);
    m_apiEnabled = new QCheckBox(tr("Enable local API"), integrations);
    m_apiEnabled->setObjectName(QStringLiteral("PreferenceApiEnabled"));
    m_apiEnabled->setChecked(settings.apiEnabled());
    m_apiPort = new QSpinBox(integrations);
    m_apiPort->setObjectName(QStringLiteral("PreferenceApiPort"));
    m_apiPort->setRange(1024, 65535);
    m_apiPort->setValue(settings.apiPort());
    integrationsLayout->addRow(tr("External Control API"), m_apiEnabled);
    integrationsLayout->addRow(tr("Loopback port"), m_apiPort);
    m_apiStatus = new QLabel(integrations);
    m_apiStatus->setObjectName(QStringLiteral("ApiRuntimeStatus"));
    integrationsLayout->addRow(tr("Status"), m_apiStatus);
    integrationsLayout->addRow(new QLabel(tr("Localhost only — never exposed to the LAN."), integrations));
    tabs->addTab(integrations, tr("Integrations"));

    for (const commands::CommandDefinition& definition : commands::allCommands()) {
        const QAction* action = registry.action(definition.id);
        m_shortcuts.insert(QString::fromLatin1(definition.key),
                           action ? action->shortcut().toString(QKeySequence::PortableText) : QString());
    }

    auto* shortcuts = new QWidget(tabs);
    auto* shortcutLayout = new QVBoxLayout(shortcuts);
    m_shortcutSearch = new QLineEdit(shortcuts);
    m_shortcutSearch->setObjectName(QStringLiteral("ShortcutSearch"));
    m_shortcutSearch->setClearButtonEnabled(true);
    m_shortcutSearch->setPlaceholderText(tr("Find a command, current shortcut or default"));
    m_shortcutSearch->setAccessibleName(m_shortcutSearch->placeholderText());
    shortcutLayout->addWidget(m_shortcutSearch);
    m_shortcutTable = new QTableWidget(0, 3, shortcuts);
    m_shortcutTable->setObjectName(QStringLiteral("ShortcutTable"));
    m_shortcutTable->setHorizontalHeaderLabels({tr("Command"), tr("Current Shortcut"), tr("Default")});
    m_shortcutTable->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    m_shortcutTable->horizontalHeader()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    m_shortcutTable->horizontalHeader()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
    m_shortcutTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_shortcutTable->setSelectionMode(QAbstractItemView::SingleSelection);
    m_shortcutTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    shortcutLayout->addWidget(m_shortcutTable, 1);
    auto* editorForm = new QFormLayout;
    m_shortcutEdit = new QKeySequenceEdit(shortcuts);
    m_shortcutEdit->setObjectName(QStringLiteral("ShortcutEditor"));
    editorForm->addRow(tr("Selected command"), m_shortcutEdit);
    shortcutLayout->addLayout(editorForm);
    auto* shortcutButtons = new QHBoxLayout;
    m_clearShortcut = new QPushButton(tr("Clear"), shortcuts);
    m_clearShortcut->setObjectName(QStringLiteral("ClearShortcut"));
    m_resetSelected = new QPushButton(tr("Reset Selected"), shortcuts);
    m_resetSelected->setObjectName(QStringLiteral("ResetSelectedShortcut"));
    auto* resetAll = new QPushButton(tr("Reset All Shortcuts"), shortcuts);
    resetAll->setObjectName(QStringLiteral("ResetAllShortcuts"));
    shortcutButtons->addWidget(m_clearShortcut);
    shortcutButtons->addWidget(m_resetSelected);
    shortcutButtons->addWidget(resetAll);
    shortcutButtons->addStretch();
    shortcutLayout->addLayout(shortcutButtons);
    tabs->addTab(shortcuts, tr("Shortcuts"));

    root->addWidget(tabs);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    root->addWidget(buttons);

    populateShortcutTable();
    connect(m_shortcutSearch, &QLineEdit::textChanged, this, &PreferencesDialog::filterShortcuts);
    connect(m_shortcutTable, &QTableWidget::currentCellChanged,
            this, [this] { loadSelectedShortcut(); });
    connect(m_shortcutEdit, &QKeySequenceEdit::keySequenceChanged,
            this, &PreferencesDialog::assignSelectedShortcut);
    connect(m_clearShortcut, &QPushButton::clicked, this,
            [this] { assignSelectedShortcut(QKeySequence()); });
    connect(m_resetSelected, &QPushButton::clicked, this, &PreferencesDialog::resetSelectedShortcut);
    connect(resetAll, &QPushButton::clicked, this, &PreferencesDialog::resetAllShortcuts);
    connect(resetPreferences, &QPushButton::clicked, this, &PreferencesDialog::resetPreferencesDraft);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    if (m_shortcutTable->rowCount() > 0) m_shortcutTable->setCurrentCell(0, 0);
}

bool PreferencesDialog::hardwareDecodingEnabled() const { return m_hardware->isChecked(); }
QString PreferencesDialog::language() const { return m_language->currentData().toString(); }
bool PreferencesDialog::reverseStepSound() const { return m_reverseStepSound->isChecked(); }

FootageOverlay PreferencesDialog::footageOverlay() const
{
    return {m_footageVisible->isChecked(), m_footageBase->currentIndex() == 0, m_footageOffset->value(),
            m_footageCorner->currentIndex() == 1, m_footageSize->value()};
}

void PreferencesDialog::setFootagePreview(const media::VideoFrame& frame, media::FrameRate rate)
{
    if (!frame.isValid() || !rate.isValid()) return;
    m_footagePreview->picture = frame.image;
    m_footagePreview->index = frame.frameIndex;
    m_footagePreview->rate = rate;
    updateFootagePreview();
}

void PreferencesDialog::updateFootagePreview()
{
    auto& preview = *m_footagePreview;
    preview.overlay = footageOverlay();
    // The thumbnail shows relative size and placement. Also show the
    // number at UI text size so the starting count is easy to check.
    auto label = preview.picture.isNull() ? tr("Preview (frame 24 at 24 fps)")
        : tr("Preview of the current frame (%1 fps)").arg(QString::number(preview.rate.toDouble(), 'g', 6));
    if (preview.overlay.visible)
        label += QStringLiteral("    ") + preview.overlay.textAt(preview.index, preview.rate);
    m_previewTitle->setText(label);
    preview.update();
}

void PreferencesDialog::loadFootage(const FootageOverlay& settings)
{
    m_footageVisible->setChecked(settings.visible);
    m_footageBase->setCurrentIndex(settings.oneBased ? 0 : 1);
    m_footageOffset->setValue(settings.offset);
    m_footageCorner->setCurrentIndex(settings.left ? 1 : 0);
    m_footageSize->setValue(settings.fontSize);
}

bool PreferencesDialog::restoreWindowLayout() const { return m_restoreLayout->isChecked(); }
bool PreferencesDialog::audioScrubEnabled() const { return m_audioScrub->isChecked(); }
bool PreferencesDialog::frameStepAudioEnabled() const { return m_frameStepAudio->isChecked(); }
bool PreferencesDialog::bookmarkSnapEnabled() const { return m_bookmarkSnap->isChecked(); }
bool PreferencesDialog::reopenLastProject() const { return m_reopenLast->isChecked(); }
bool PreferencesDialog::showLibraryAtStartup() const { return m_showLibrary->isChecked(); }
bool PreferencesDialog::updateChecksEnabled() const { return m_updateChecks->isChecked(); }
void PreferencesDialog::setLastUpdateAttempt(const QDateTime& time)
{
    m_updateStatus->setText(tr("Current version: %1\nLast check attempted: %2")
        .arg(QString::fromLatin1(version::kString),
             time.isValid() ? time.toLocalTime().toString(QStringLiteral("yyyy/MM/dd HH:mm")) : tr("Never")));
}
bool PreferencesDialog::apiEnabled() const { return m_apiEnabled->isChecked(); }
int PreferencesDialog::apiPort() const { return m_apiPort->value(); }
int PreferencesDialog::stillImageHoldFrames() const { return m_stillHoldFrames->value(); }
media::FrameRate PreferencesDialog::imageSequenceFrameRate() const
{
    const int index = m_sequenceFrameRate->currentIndex();
    const auto& presets = media::imageFrameRatePresets();
    return index >= 0 && index < presets.size() ? presets.at(index)
                                                : media::ImageSourceOptions::kDefaultFrameRate;
}
void PreferencesDialog::setApiRuntimeStatus(const QString& status) { m_apiStatus->setText(status); }

QString PreferencesDialog::conflictingCommand(const QHash<QString, QString>& shortcuts,
                                              const QString& commandKey,
                                              const QKeySequence& sequence)
{
    if (sequence.isEmpty()) return {};
    const QString portable = sequence.toString(QKeySequence::PortableText);
    // Users may share a brush-size shortcut with a non-drawing command.
    const auto drawingOnly = [](const QString& key) {
        const commands::CommandDefinition* definition = commands::find(key);
        return definition && commands::isDrawingShortcut(definition->id);
    };
    for (auto it = shortcuts.cbegin(); it != shortcuts.cend(); ++it)
        if (it.key() != commandKey && it.value() == portable && drawingOnly(it.key()) == drawingOnly(commandKey))
            return it.key();
    return {};
}

void PreferencesDialog::populateShortcutTable()
{
    for (const commands::CommandDefinition& definition : commands::allCommands()) {
        const int row = m_shortcutTable->rowCount();
        m_shortcutTable->insertRow(row);
        auto* name = new QTableWidgetItem(definition.shortcutTitle());
        name->setData(Qt::UserRole, QString::fromLatin1(definition.key));
        m_shortcutTable->setItem(row, 0, name);
        m_shortcutTable->setItem(row, 1, new QTableWidgetItem);
        m_shortcutTable->setItem(row, 2, new QTableWidgetItem(
            definition.defaultShortcut ? QKeySequence(QString::fromLatin1(definition.defaultShortcut)).toString(QKeySequence::NativeText)
                                       : tr("Unassigned")));
        updateShortcutRow(QString::fromLatin1(definition.key));
    }
}

void PreferencesDialog::updateShortcutRow(const QString& commandKey)
{
    for (int row = 0; row < m_shortcutTable->rowCount(); ++row) {
        if (m_shortcutTable->item(row, 0)->data(Qt::UserRole).toString() != commandKey) continue;
        const QKeySequence sequence = QKeySequence::fromString(m_shortcuts.value(commandKey), QKeySequence::PortableText);
        m_shortcutTable->item(row, 1)->setText(sequence.isEmpty() ? tr("Unassigned")
                                                                  : sequence.toString(QKeySequence::NativeText));
        return;
    }
}

void PreferencesDialog::filterShortcuts()
{
    const QString query = m_shortcutSearch->text().trimmed().normalized(QString::NormalizationForm_KC);
    m_shortcutTable->verticalHeader()->setVisible(query.isEmpty());
    int first = -1;
    const int selected = m_shortcutTable->currentRow();
    for (int row = 0; row < m_shortcutTable->rowCount(); ++row) {
        bool match = query.isEmpty();
        for (int col = 0; !match && col < m_shortcutTable->columnCount(); ++col)
            match = m_shortcutTable->item(row, col)->text().normalized(QString::NormalizationForm_KC)
                        .contains(query, Qt::CaseInsensitive);
        m_shortcutTable->setRowHidden(row, !match);
        if (match && first < 0) first = row;
    }
    const int next = selected >= 0 && !m_shortcutTable->isRowHidden(selected) ? selected : first;
    m_shortcutTable->setCurrentCell(next, next < 0 ? -1 : 0);
    loadSelectedShortcut();
    if (next >= 0) m_shortcutTable->scrollToItem(m_shortcutTable->item(next, 0));
}

void PreferencesDialog::loadSelectedShortcut()
{
    const int row = m_shortcutTable->currentRow();
    const bool enabled = row >= 0;
    m_shortcutEdit->setEnabled(enabled);
    m_clearShortcut->setEnabled(enabled);
    m_resetSelected->setEnabled(enabled);
    m_loadingShortcut = true;
    if (!enabled) {
        m_shortcutEdit->clear();
        m_loadingShortcut = false;
        return;
    }
    const QString key = m_shortcutTable->item(row, 0)->data(Qt::UserRole).toString();
    m_shortcutEdit->setKeySequence(QKeySequence::fromString(m_shortcuts.value(key), QKeySequence::PortableText));
    m_loadingShortcut = false;
}

void PreferencesDialog::assignSelectedShortcut(const QKeySequence& sequence)
{
    if (m_loadingShortcut || m_shortcutTable->currentRow() < 0) return;
    const QString key = m_shortcutTable->item(m_shortcutTable->currentRow(), 0)->data(Qt::UserRole).toString();
    const QString conflict = conflictingCommand(m_shortcuts, key, sequence);
    if (!conflict.isEmpty()) {
        const commands::CommandDefinition* definition = commands::find(conflict);
        const QString name = definition ? definition->shortcutTitle() : conflict;
        const auto answer = QMessageBox::question(this, tr("Shortcut Conflict"),
            tr("%1 is already assigned to %2. Replace the existing assignment?")
                .arg(sequence.toString(QKeySequence::NativeText), name),
            QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel);
        if (answer != QMessageBox::Yes) { loadSelectedShortcut(); return; }
        m_shortcuts[conflict].clear();
        updateShortcutRow(conflict);
    }
    m_shortcuts[key] = sequence.toString(QKeySequence::PortableText);
    updateShortcutRow(key);
    if (m_shortcutEdit->keySequence() != sequence) {
        m_loadingShortcut = true;
        m_shortcutEdit->setKeySequence(sequence);
        m_loadingShortcut = false;
    }
}

void PreferencesDialog::resetSelectedShortcut()
{
    const int row = m_shortcutTable->currentRow();
    if (row < 0) return;
    const QString key = m_shortcutTable->item(row, 0)->data(Qt::UserRole).toString();
    const commands::CommandDefinition* definition = commands::find(key);
    // A newly introduced default may already be in use in an older profile.
    assignSelectedShortcut(definition && definition->defaultShortcut
        ? QKeySequence::fromString(QString::fromLatin1(definition->defaultShortcut), QKeySequence::PortableText)
        : QKeySequence());
}

void PreferencesDialog::resetAllShortcuts()
{
    for (const commands::CommandDefinition& definition : commands::allCommands()) {
        const QString key = QString::fromLatin1(definition.key);
        m_shortcuts[key] = definition.defaultShortcut ? QString::fromLatin1(definition.defaultShortcut) : QString();
        updateShortcutRow(key);
    }
    filterShortcuts();
}

void PreferencesDialog::resetPreferencesDraft()
{
    if (QMessageBox::question(this, tr("Reset Preferences"),
            tr("Restore all application preferences and shortcuts to their defaults?"),
            QMessageBox::Reset | QMessageBox::Cancel, QMessageBox::Cancel) != QMessageBox::Reset) return;
    m_language->setCurrentIndex(0);
    m_hardware->setChecked(false);
    loadFootage({});
    m_reverseStepSound->setChecked(false);
    m_restoreLayout->setChecked(ApplicationSettings::defaultRestoreWindowLayout());
    m_reopenLast->setChecked(ApplicationSettings::defaultReopenLastProject());
    m_showLibrary->setChecked(ApplicationSettings::defaultShowLibraryAtStartup());
    m_updateChecks->setChecked(ApplicationSettings::defaultAutomaticUpdatesEnabled());
    setLastUpdateAttempt({});
    m_audioScrub->setChecked(ApplicationSettings::defaultAudioScrubEnabled());
    m_frameStepAudio->setChecked(ApplicationSettings::defaultFrameStepAudioEnabled());
    m_bookmarkSnap->setChecked(ApplicationSettings::defaultBookmarkSnapEnabled());
    m_apiEnabled->setChecked(ApplicationSettings::defaultApiEnabled());
    m_apiPort->setValue(ApplicationSettings::defaultApiPort());
    m_stillHoldFrames->setValue(ApplicationSettings::defaultStillImageHoldFrames());
    m_sequenceFrameRate->setCurrentIndex(static_cast<int>(
        media::imageFrameRatePresets().indexOf(media::ImageSourceOptions::kDefaultFrameRate)));
    resetAllShortcuts();
    m_resetAllRequested = true;
}

} // namespace atk::ui
