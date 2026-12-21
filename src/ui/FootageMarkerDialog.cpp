#include "ui/FootageMarkerDialog.h"

#include "timeline/Timecode.h"
#include "ui/Theme.h"

#include <QCheckBox>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QVBoxLayout>

namespace atk::ui {

FootageMarkerDialog::FootageMarkerDialog(const FootageOverlay& options, qint64 frameIndex,
                                         media::FrameRate rate, QWidget* parent)
    : QDialog(parent), m_frame(frameIndex)
{
    const auto* existing = options.markers.at(frameIndex);
    if (existing) m_original = *existing;
    setObjectName(QStringLiteral("FootageMarkerDialog"));
    setWindowTitle(existing ? tr("Edit Footage Marker") : tr("Add Footage Marker"));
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
    // The media position plus the legacy signed offset may exceed a 32-bit int.
    m_frameNumber = new QDoubleSpinBox(this);
    m_frameNumber->setObjectName(QStringLiteral("QuickFootageNumber"));
    m_frameNumber->setDecimals(0);
    constexpr double limit = static_cast<double>(timeline::FootageMarker::kMaxNumber);
    m_frameNumber->setRange(-limit, limit);
    m_frameNumber->setValue(static_cast<double>(options.numberAt(m_frame)));
    m_frameNumber->setAlignment(Qt::AlignCenter);
    label->setBuddy(m_frameNumber);
    row->addWidget(m_frameNumber, 1);
    if (!prompt.value(1).isEmpty()) row->addWidget(new QLabel(prompt.value(1).trimmed(), this));
    layout->addLayout(row);

    auto* nameRow = new QHBoxLayout();
    auto* name = new QLabel(tr("Cut number (optional)"), this);
    m_label = new QLineEdit(this);
    m_label->setObjectName(QStringLiteral("FootageMarkerLabel"));
    m_label->setPlaceholderText(QStringLiteral("C101"));
    m_label->setMaxLength(timeline::FootageMarker::kMaxLabelLength);
    if (existing) m_label->setText(existing->label);
    name->setBuddy(m_label);
    nameRow->addWidget(name);
    nameRow->addWidget(m_label, 1);
    layout->addLayout(nameRow);

    m_silent = new QCheckBox(tr("Hide the counter until the next marker"), this);
    m_silent->setChecked(existing && existing->silent);
    layout->addWidget(m_silent);
    if (existing && existing->outgoing) {
        m_keepOverlap = new QCheckBox(tr("Keep %1 for the first %2 frames")
            .arg(existing->outgoing->label).arg(existing->outgoing->frames), this);
        m_keepOverlap->setChecked(true);
        layout->addWidget(m_keepOverlap);
        connect(m_keepOverlap, &QCheckBox::toggled, this, &FootageMarkerDialog::previewChanged);
    }

    auto* preview = new QLabel(this);
    preview->setObjectName(QStringLiteral("QuickFootagePreview"));
    preview->setAlignment(Qt::AlignCenter);
    preview->setTextFormat(Qt::PlainText);
    preview->setStyleSheet(QStringLiteral("background: %1; color: %2; font-size: 17px;"
                                          " font-weight: bold; padding: 9px; border-radius: 4px;")
                               .arg(theme::viewerBackground().name(), theme::currentFrameNumber().name()));
    const auto updatePreview = [this, preview, rate] {
        const bool hidden = m_silent->isChecked();
        m_frameNumber->setEnabled(!hidden);
        m_label->setEnabled(!hidden);
        if (m_keepOverlap) m_keepOverlap->setEnabled(!hidden);
        preview->setText(hidden ? QStringLiteral("—") : timeline::timecode::footageCount(marker().number, rate));
        emit previewChanged();
    };
    updatePreview();
    layout->addWidget(preview);
    auto* hint = new QLabel(tr("From video frame %1 to the next marker.").arg(frameIndex + 1), this);
    hint->setStyleSheet(QStringLiteral("color: %1;").arg(theme::textSecondary().name()));
    layout->addWidget(hint);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    buttons->button(QDialogButtonBox::Ok)->setDefault(true);
    buttons->button(QDialogButtonBox::Ok)->setProperty("atkRole", QStringLiteral("primary"));
    if (existing) {
        auto* remove = buttons->addButton(tr("Delete Marker"), QDialogButtonBox::DestructiveRole);
        remove->setObjectName(QStringLiteral("DeleteFootageMarker"));
        remove->setAutoDefault(false);
        connect(remove, &QPushButton::clicked, this, [this] { done(DeleteMarker); });
    }
    layout->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(m_frameNumber, &QDoubleSpinBox::valueChanged, this, updatePreview);
    connect(m_silent, &QCheckBox::toggled, this, updatePreview);
    connect(m_label, &QLineEdit::textChanged, this, &FootageMarkerDialog::previewChanged);
    m_frameNumber->setFocus();
    m_frameNumber->selectAll();
}

timeline::FootageMarker FootageMarkerDialog::marker() const
{
    timeline::FootageMarker result{m_frame, static_cast<qint64>(m_frameNumber->value()), m_label->text().trimmed()};
    result.silent = m_silent->isChecked();
    if (m_original) {
        if (!result.silent && m_keepOverlap && m_keepOverlap->isChecked()) result.outgoing = m_original->outgoing;
        result.movedFrom = m_original->movedFrom;
        result.imported = m_original->imported;
        if (result != *m_original && result.imported) {
            result.imported = false;
            result.movedFrom = m_original->frame;
        }
    }
    return result;
}

} // namespace atk::ui
