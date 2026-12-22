#include "ui/WelcomeDialog.h"

#include "core/Version.h"
#include "media/MediaLibraryInfo.h"
#include "ui/Resources.h"
#include "ui/Theme.h"
#include "ui/commands/CommandRegistry.h"

#include <QAction>
#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFile>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QPixmap>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QVBoxLayout>

namespace atk::ui {

WelcomeDialog::WelcomeDialog(const CommandRegistry& registry, bool offerUpdateChecks, QWidget* parent)
    : QDialog(parent)
{
    ensureResourcesInitialized();
    setObjectName(QStringLiteral("WelcomeDialog"));
    setWindowTitle(tr("Welcome to %1").arg(QString::fromLatin1(version::kDisplayName)));
    setModal(true);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(28, 24, 28, 20);
    layout->setSpacing(offerUpdateChecks ? 12 : 18);

    auto* header = new QHBoxLayout();
    header->setSpacing(18);
    auto* logo = new QLabel(this);
    logo->setObjectName(QStringLiteral("WelcomeLogo"));
    const QPixmap icon(QStringLiteral(":/icons/ATK_Player_Icon.png"));
    const qreal ratio = devicePixelRatioF();
    QPixmap scaled = icon.scaled(QSize(80, 80) * ratio, Qt::KeepAspectRatio,
                                 Qt::SmoothTransformation);
    scaled.setDevicePixelRatio(ratio);
    logo->setPixmap(scaled);
    header->addWidget(logo);

    auto* titleBlock = new QVBoxLayout();
    titleBlock->setSpacing(4);
    auto* title = new QLabel(QString::fromLatin1(version::kDisplayName), this);
    title->setStyleSheet(QStringLiteral("font-size: 20pt; font-weight: 600;"));
    auto* subtitle = new QLabel(tr("Unofficial Japanese edition"), this);
    subtitle->setStyleSheet(QStringLiteral("color: %1; font-size: 11pt;")
                                .arg(theme::accent().name()));
    titleBlock->addWidget(title);
    titleBlock->addWidget(subtitle);
    header->addLayout(titleBlock, 1);
    auto* versionLabel = new QLabel(QString::fromLatin1(version::kString), this);
    versionLabel->setStyleSheet(QStringLiteral("color: %1;").arg(theme::textSecondary().name()));
    header->addWidget(versionLabel, 0, Qt::AlignTop);
    layout->addLayout(header);

    auto* message = new QLabel(tr("Open a clip to check the picture and sound one frame at a time."), this);
    message->setObjectName(QStringLiteral("WelcomeMessage"));
    message->setTextFormat(Qt::PlainText);
    message->setWordWrap(true);
    message->setMinimumWidth(430);
    layout->addWidget(message);

    using commands::CommandId;
    const auto shortcut = [&registry](CommandId command) {
        const auto sequence = registry.action(command)->shortcut();
        if (sequence.isEmpty()) return QStringLiteral("—");
        if (sequence == QKeySequence(Qt::Key_Up)) return QStringLiteral("↑");
        if (sequence == QKeySequence(Qt::Key_Down)) return QStringLiteral("↓");
        if (sequence == QKeySequence(Qt::Key_Left)) return QStringLiteral("←");
        if (sequence == QKeySequence(Qt::Key_Right)) return QStringLiteral("→");
        if (sequence == QKeySequence(Qt::ShiftModifier | Qt::Key_Left)) return QStringLiteral("Shift+←");
        if (sequence == QKeySequence(Qt::ShiftModifier | Qt::Key_Right)) return QStringLiteral("Shift+→");
        return sequence.toString(QKeySequence::NativeText);
    };
    auto* shortcuts = new QGridLayout();
    shortcuts->setHorizontalSpacing(16);
    shortcuts->setVerticalSpacing(6);
    const auto addHint = [&](const QString& key, const QString& text) {
        const int row = shortcuts->count() / 2;
        auto* keyLabel = new QLabel(key, this);
        keyLabel->setAlignment(Qt::AlignCenter);
        keyLabel->setStyleSheet(QStringLiteral("background: %1; border-radius: 4px; padding: 3px 10px;")
                                    .arg(theme::controlBackground().name()));
        shortcuts->addWidget(keyLabel, row, 0);
        shortcuts->addWidget(new QLabel(text, this), row, 1);
    };
    addHint(shortcut(CommandId::OpenMedia), tr("Open media"));
    addHint(shortcut(CommandId::PreviousFrame) + QStringLiteral("  /  ") + shortcut(CommandId::NextFrame),
            tr("Step back or forward with one frame of audio"));
    addHint(shortcut(CommandId::StepBackFiveFrames) + QStringLiteral("  /  ") + shortcut(CommandId::StepForwardFiveFrames),
            tr("Step back or forward 5 frames"));
    addHint(shortcut(CommandId::ToggleFootageCounter), tr("Show or hide the footage counter"));
    addHint(shortcut(CommandId::AddFootageMarker) + QStringLiteral("  /  ") + shortcut(CommandId::AdjustFootageOffset),
            tr("Add a footage marker / specify the frame number"));
    addHint(shortcut(CommandId::PreviousFootageMarker) + QStringLiteral("  /  ") + shortcut(CommandId::NextFootageMarker),
            tr("Go to the previous or next footage marker"));
    addHint(shortcut(CommandId::Preferences), tr("Change language, audio and counter settings"));
    shortcuts->setColumnStretch(1, 1);
    layout->addLayout(shortcuts);

    if (offerUpdateChecks) {
        auto* choice = new QVBoxLayout;
        choice->setSpacing(4);
        m_updates = new QCheckBox(tr("Notify me of new versions (check GitHub every 7 days)"), this);
        m_updates->setObjectName(QStringLiteral("WelcomeUpdateChecks"));
        m_updates->setStyleSheet(QStringLiteral(
            "QCheckBox::indicator:unchecked { border: 1px solid %1; border-radius: 2px; }"
            "QCheckBox::indicator:unchecked:hover { border-color: %2; }")
            .arg(theme::textSecondary().name(), theme::accent().name()));
        choice->addWidget(m_updates);
        auto* detail = new QLabel(tr("At startup, check release information only. No media, file names or project data "
                                     "are sent. Downloads are manual. Change this in Preferences → General."), this);
        detail->setWordWrap(true);
        detail->setIndent(22);
        detail->setStyleSheet(QStringLiteral("color: %1;").arg(theme::textSecondary().name()));
        choice->addWidget(detail);
        layout->addLayout(choice);
    }

    auto* credits = new QLabel(tr("Original ATK Player © 2026 David Shepstone  ·  MIT\n"
                                  "JP modifications © 2026 stechdrive  ·  MIT"), this);
    credits->setObjectName(QStringLiteral("WelcomeCredits"));
    credits->setTextInteractionFlags(Qt::TextSelectableByMouse);
    credits->setStyleSheet(QStringLiteral("color: %1;").arg(theme::textSecondary().name()));
    layout->addWidget(credits);

    auto* buttons = new QHBoxLayout();
    auto* licenses = new QPushButton(tr("Licenses"), this);
    licenses->setObjectName(QStringLiteral("WelcomeLicenses"));
    licenses->setAutoDefault(false);
    connect(licenses, &QPushButton::clicked, this, [this] { AboutDialog::showFor(this); });
    auto* guideAction = registry.action(CommandId::UserGuide);
    auto* guide = new QPushButton(guideAction->text(), this);
    guide->setObjectName(QStringLiteral("WelcomeUserGuide"));
    guide->setAutoDefault(false);
    guide->setShortcut(guideAction->shortcut());
    // Dismiss the modal welcome before showing the independent reader.
    connect(guide, &QPushButton::clicked, this, &QDialog::accept);
    connect(guide, &QPushButton::clicked, guideAction, &QAction::trigger);
    auto* start = new QPushButton(tr("Get Started"), this);
    start->setObjectName(QStringLiteral("WelcomeGetStarted"));
    start->setProperty("atkRole", QStringLiteral("primary"));
    start->setDefault(true);
    connect(start, &QPushButton::clicked, this, &QDialog::accept);
    buttons->addWidget(licenses);
    buttons->addWidget(guide);
    buttons->addStretch();
    buttons->addWidget(start);
    layout->addLayout(buttons);
}

bool WelcomeDialog::updateChecksSelected() const
{
    return m_updates && m_updates->isChecked();
}

void AboutDialog::showFor(QWidget* parent)
{
    auto* dialog = new AboutDialog(parent);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->open();
}

AboutDialog::AboutDialog(QWidget* parent)
    : QDialog(parent)
{
    ensureResourcesInitialized();
    setObjectName(QStringLiteral("AboutDialog"));
    const auto name = QString::fromLatin1(version::kDisplayName);
    setWindowTitle(tr("About %1").arg(name));
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(22, 20, 22, 16);
    layout->setSpacing(12);
    auto* title = new QLabel(QStringLiteral("%1   %2").arg(name, QString::fromLatin1(version::kString)), this);
    title->setObjectName(QStringLiteral("AboutVersion"));
    title->setStyleSheet(QStringLiteral("font-size: 15pt; font-weight: 600;"));
    layout->addWidget(title);
    auto* info = new QLabel(tr("Unofficial Japanese edition by stechdrive, based on ATK Player by David Shepstone.\n"
                               "Uses Qt %1 (LGPL v3) and FFmpeg %2 (LGPL v2.1 or later).")
                                .arg(QString::fromLatin1(qVersion()), media::ffmpegVersion()), this);
    info->setObjectName(QStringLiteral("AboutCredits"));
    info->setTextFormat(Qt::PlainText);
    info->setWordWrap(true);
    info->setTextInteractionFlags(Qt::TextSelectableByMouse);
    layout->addWidget(info);

    auto* list = new QComboBox(this);
    list->setObjectName(QStringLiteral("LicenseSelector"));
    list->setAccessibleName(tr("Licenses"));
    list->addItem(name + QStringLiteral("  ·  MIT"), QStringLiteral("ATK-Player-MIT.txt"));
    list->addItem(tr("Third-party notices"), QStringLiteral("THIRD_PARTY_NOTICES.txt"));
    list->addItem(QStringLiteral("Qt  ·  LGPL v3"), QStringLiteral("Qt-LGPL-3.0.txt"));
    list->addItem(QStringLiteral("GNU GPL v3"), QStringLiteral("GPL-3.0.txt"));
    list->addItem(tr("Qt entry point and Japanese translations  ·  BSD-3-Clause"), QStringLiteral("Qt-BSD-3-Clause.txt"));
    list->addItem(QStringLiteral("FFmpeg  ·  LGPL v2.1+"), QStringLiteral("FFmpeg-LGPL-2.1.txt"));
    list->addItem(QStringLiteral("zlib"), QStringLiteral("zlib.txt"));
    list->addItem(QStringLiteral("Lucide  ·  ISC"), QStringLiteral("Lucide-ISC.txt"));
    layout->addWidget(list);

    auto* text = new QPlainTextEdit(this);
    text->setObjectName(QStringLiteral("LicenseText"));
    text->setReadOnly(true);
    const auto showText = [list, text] {
        QFile file(QStringLiteral(":/licenses/") + list->currentData().toString());
        text->setAccessibleName(list->currentText());
        text->setPlainText(file.open(QIODevice::ReadOnly | QIODevice::Text)
                               ? QString::fromUtf8(file.readAll())
                               : tr("Could not load the license text."));
    };
    connect(list, &QComboBox::currentIndexChanged, text, showText);
    showText();
    layout->addWidget(text, 1);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    layout->addWidget(buttons);
    resize(680, 550);
}

} // namespace atk::ui
