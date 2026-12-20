#include "ui/FootageOffsetDialog.h"

#include "timeline/Timecode.h"
#include "ui/Theme.h"

#include <QDialogButtonBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QSpinBox>
#include <QVBoxLayout>
#include <limits>

namespace atk::ui {

FootageOffsetDialog::FootageOffsetDialog(FootageOverlay options, qint64 frameIndex,
                                         media::FrameRate rate, QWidget* parent)
    : QDialog(parent)
{
    setObjectName(QStringLiteral("FootageOffsetDialog"));
    setWindowTitle(tr("Footage Counter Offset"));
    setWindowFlag(Qt::WindowContextHelpButtonHint, false);
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(18, 16, 18, 16);
    layout->setSpacing(12);
    layout->setSizeConstraint(QLayout::SetFixedSize);

    auto* row = new QHBoxLayout();
    auto* label = new QLabel(tr("Display offset"), this);
    row->addWidget(label);
    m_offset = new QSpinBox(this);
    m_offset->setObjectName(QStringLiteral("QuickFootageOffset"));
    m_offset->setRange(std::numeric_limits<int>::min(), std::numeric_limits<int>::max());
    m_offset->setSuffix(tr(" frames"));
    m_offset->setValue(options.offset);
    m_offset->setMinimumWidth(166);
    label->setBuddy(m_offset);
    row->addWidget(m_offset, 1);
    layout->addLayout(row);

    // The reference picture stays fixed even if playback continues in the viewer.
    const bool hasFrame = frameIndex >= 0 && rate.isValid();
    auto* preview = new QLabel(this);
    preview->setObjectName(QStringLiteral("QuickFootagePreview"));
    preview->setAlignment(Qt::AlignCenter);
    preview->setStyleSheet(QStringLiteral("background: %1; color: %2; font-size: 17px;"
                                          " font-weight: bold; padding: 9px; border-radius: 4px;")
                               .arg(theme::viewerBackground().name(), theme::currentFrameNumber().name()));
    const auto updatePreview = [this, preview, frameIndex, rate, options] {
        preview->setText(timeline::timecode::footage(frameIndex, rate, options.oneBased, offset()));
    };
    updatePreview();
    preview->setVisible(hasFrame);
    layout->addWidget(preview);

    auto* shortcuts = new QHBoxLayout();
    auto* first = new QPushButton(options.oneBased ? tr("Set this frame to 1") : tr("Set this frame to 0"), this);
    first->setObjectName(QStringLiteral("QuickFootageFirst"));
    first->setAutoDefault(false);
    first->setEnabled(hasFrame && frameIndex <= -qint64(m_offset->minimum()));
    auto* reset = new QPushButton(tr("Reset offset"), this);
    reset->setObjectName(QStringLiteral("QuickFootageReset"));
    reset->setAutoDefault(false);
    shortcuts->addWidget(first);
    shortcuts->addWidget(reset);
    layout->addLayout(shortcuts);
    auto* hint = new QLabel(tr("Applies to all clips. Only the displayed count changes."), this);
    hint->setStyleSheet(QStringLiteral("color: %1;").arg(theme::textSecondary().name()));
    layout->addWidget(hint);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    buttons->button(QDialogButtonBox::Ok)->setDefault(true);
    buttons->button(QDialogButtonBox::Ok)->setProperty("atkRole", QStringLiteral("primary"));
    layout->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(m_offset, &QSpinBox::valueChanged, this, updatePreview);
    connect(m_offset, &QSpinBox::valueChanged, this, &FootageOffsetDialog::offsetChanged);
    const auto replaceOffset = [this](int value) {
        m_offset->setValue(value);
        m_offset->setFocus();
        m_offset->selectAll();
    };
    connect(first, &QPushButton::clicked, this, [replaceOffset, frameIndex] { replaceOffset(int(-frameIndex)); });
    connect(reset, &QPushButton::clicked, this, [replaceOffset] { replaceOffset(0); });
    m_offset->setFocus();
    m_offset->selectAll();
}

int FootageOffsetDialog::offset() const
{
    return m_offset->value();
}

} // namespace atk::ui
