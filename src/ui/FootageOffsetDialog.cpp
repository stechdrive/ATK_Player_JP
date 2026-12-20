#include "ui/FootageOffsetDialog.h"

#include "timeline/Timecode.h"
#include "ui/Theme.h"

#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QVBoxLayout>
#include <limits>

namespace atk::ui {

FootageOffsetDialog::FootageOffsetDialog(FootageOverlay options, qint64 frameIndex,
                                         media::FrameRate rate, QWidget* parent)
    : QDialog(parent)
    , m_baseNumber(static_cast<double>(frameIndex) + (options.oneBased ? 1 : 0))
{
    setObjectName(QStringLiteral("FootageOffsetDialog"));
    setWindowTitle(tr("Set Frame Number for Counter"));
    setWindowFlag(Qt::WindowContextHelpButtonHint, false);
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(18, 16, 18, 16);
    layout->setSpacing(12);
    layout->setSizeConstraint(QLayout::SetFixedSize);

    auto* row = new QHBoxLayout();
    //: %1 is the editable frame number.
    const auto prompt = tr("Set this frame to %1").split(QStringLiteral("%1"));
    auto* label = new QLabel(prompt.value(0).trimmed(), this);
    row->addWidget(label);
    // An integer frame plus an existing signed offset can exceed QSpinBox's int range.
    m_frameNumber = new QDoubleSpinBox(this);
    m_frameNumber->setObjectName(QStringLiteral("QuickFootageNumber"));
    m_frameNumber->setDecimals(0);
    m_frameNumber->setRange(m_baseNumber + std::numeric_limits<int>::min(),
                            m_baseNumber + std::numeric_limits<int>::max());
    m_frameNumber->setValue(m_baseNumber + options.offset);
    m_frameNumber->setAlignment(Qt::AlignCenter);
    label->setBuddy(m_frameNumber);
    row->addWidget(m_frameNumber, 1);
    if (!prompt.value(1).isEmpty()) row->addWidget(new QLabel(prompt.value(1).trimmed(), this));
    layout->addLayout(row);

    // The reference picture stays fixed even if playback continues in the viewer.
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
    layout->addWidget(preview);

    auto* reset = new QPushButton(tr("Restore original numbering"), this);
    reset->setObjectName(QStringLiteral("QuickFootageReset"));
    reset->setAutoDefault(false);
    layout->addWidget(reset);
    auto* hint = new QLabel(tr("Applies to all clips. Only the displayed count changes."), this);
    hint->setStyleSheet(QStringLiteral("color: %1;").arg(theme::textSecondary().name()));
    layout->addWidget(hint);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    buttons->button(QDialogButtonBox::Ok)->setDefault(true);
    buttons->button(QDialogButtonBox::Ok)->setProperty("atkRole", QStringLiteral("primary"));
    layout->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(m_frameNumber, &QDoubleSpinBox::valueChanged, this, updatePreview);
    connect(m_frameNumber, &QDoubleSpinBox::valueChanged, this, &FootageOffsetDialog::offsetChanged);
    connect(reset, &QPushButton::clicked, this, [this] {
        m_frameNumber->setValue(m_baseNumber);
        m_frameNumber->setFocus();
        m_frameNumber->selectAll();
    });
    m_frameNumber->setFocus();
    m_frameNumber->selectAll();
}

int FootageOffsetDialog::offset() const
{
    return static_cast<int>(m_frameNumber->value() - m_baseNumber);
}

} // namespace atk::ui
