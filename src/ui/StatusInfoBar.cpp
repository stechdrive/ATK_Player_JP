#include "ui/StatusInfoBar.h"

#include "timeline/Timecode.h"
#include "timeline/TimelineModel.h"

#include <QHBoxLayout>
#include <QLabel>

namespace atk::ui {
namespace {

// Reserve one line even while the message is empty. The status font can
// fall back to a taller font for Japanese text. Changing the bar height
// when a message expires would resize the video during playback.
class StatusMessageLabel final : public QLabel {
public:
    using QLabel::QLabel;

    QSize sizeHint() const override
    {
        return {0, fontMetrics().size(Qt::TextSingleLine, QStringLiteral("Ag再生中")).height()};
    }

    QSize minimumSizeHint() const override { return sizeHint(); }
};

} // namespace

StatusInfoBar::StatusInfoBar(QWidget* parent)
    : QWidget(parent)
{
    auto* layout = new QHBoxLayout(this);
    layout->setContentsMargins(10, 4, 10, 4);
    layout->setSpacing(8);

    m_frameValue    = addField(tr("FRAME"),    QStringLiteral("0 / 0"),  70);
    m_frameValue->setObjectName(QStringLiteral("StatusFrameValue"));
    layout->addSpacing(16);
    m_timecodeValue = addField(tr("TIMECODE"), timeline::timecode::placeholder(), 90);
    m_timecodeValue->setObjectName(QStringLiteral("StatusTimecodeValue"));
    layout->addSpacing(16);
    m_fpsValue      = addField(tr("FPS"),      QStringLiteral("--"),     42);
    layout->addSpacing(16);
    m_mediaValue    = addField(tr("MEDIA"),    tr("no media"),           120);
    layout->addSpacing(16);

    // Takes the free width, so a long message is clipped rather than pushing
    // the readout around.
    m_message = new StatusMessageLabel(this);
    m_message->setTextFormat(Qt::PlainText);
    m_message->setObjectName(QStringLiteral("StatusMessage"));
    m_message->setProperty("atkRole", "statusValue");
    m_message->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    layout->addWidget(m_message, 1);

    // The transport is usable in Phase 0 against a placeholder extent. Saying
    // so here is what keeps a moving frame counter from reading as an open file.
    m_placeholderTag = new QLabel(tr("NO MEDIA — placeholder values"), this);
    m_placeholderTag->setProperty("atkRole", "statusCaption");
    layout->addWidget(m_placeholderTag);

    refresh();
}

StatusInfoBar::~StatusInfoBar() = default;

QLabel* StatusInfoBar::addField(const QString& caption,
                                const QString& initialValue,
                                int minimumValueWidth)
{
    auto* boxLayout = qobject_cast<QHBoxLayout*>(layout());
    Q_ASSERT(boxLayout != nullptr);

    auto* captionLabel = new QLabel(caption, this);
    captionLabel->setProperty("atkRole", "statusCaption");
    boxLayout->addWidget(captionLabel);

    auto* valueLabel = new QLabel(initialValue, this);
    valueLabel->setProperty("atkRole", "statusValue");
    // A fixed minimum keeps the row from reflowing every time the frame number
    // gains a digit, which is distracting during playback.
    valueLabel->setMinimumWidth(minimumValueWidth);
    boxLayout->addWidget(valueLabel);

    m_readout << captionLabel << valueLabel;
    return valueLabel;
}

void StatusInfoBar::setModel(timeline::TimelineModel* model)
{
    if (m_model == model) {
        return;
    }

    if (m_model != nullptr) {
        m_model->disconnect(this);
    }

    m_model = model;

    if (m_model != nullptr) {
        connect(m_model, &timeline::TimelineModel::currentFrameChanged,
                this, [this] { refresh(); });
        connect(m_model, &timeline::TimelineModel::frameCountChanged,
                this, [this] { refresh(); });
        connect(m_model, &timeline::TimelineModel::frameRateChanged,
                this, [this] { refresh(); });
        connect(m_model, &timeline::TimelineModel::placeholderChanged,
                this, [this] { refresh(); });
    }

    refresh();
}

void StatusInfoBar::setMediaInfo(const QString& fileName, bool frameCountIsExact)
{
    m_frameCountIsExact = frameCountIsExact;
    m_mediaValue->setText(fileName);
    m_mediaValue->setToolTip(fileName);
    refresh();
}

void StatusInfoBar::clearMediaInfo()
{
    m_frameCountIsExact = true;
    m_mediaValue->setText(tr("no media"));
    m_mediaValue->setToolTip(QString());
    refresh();
}

void StatusInfoBar::setMessage(const QString& message)
{
    m_message->setText(message);
    m_message->setToolTip(message);
}

void StatusInfoBar::setReadoutVisible(bool visible)
{
    m_readoutVisible = visible;
    for (QWidget* widget : std::as_const(m_readout)) widget->setVisible(visible);
    refresh();
}

void StatusInfoBar::refresh()
{
    if (m_model == nullptr) {
        m_frameValue->setText(QStringLiteral("0 / 0"));
        m_timecodeValue->setText(timeline::timecode::placeholder());
        m_fpsValue->setText(QStringLiteral("--"));
        m_placeholderTag->setVisible(false);
        return;
    }

    m_placeholderTag->setVisible(m_readoutVisible && m_model->isPlaceholder());

    // A "~" in front of the total is the quiet signal that the count came from
    // duration x frame rate rather than from the container.
    const QString total = m_frameCountIsExact
        ? QString::number(m_model->frameCount())
        : QStringLiteral("~%1").arg(m_model->frameCount());

    // TimelineModel stores zero-based indices, while animation-facing frame
    // labels are one-based. Timecode below intentionally keeps the zero-based
    // elapsed frame position.
    const qint64 visibleFrame = m_model->frameCount() > 0
        ? m_model->currentFrame() + 1
        : 0;
    m_frameValue->setText(QStringLiteral("%1 / %2")
                              .arg(QString::number(visibleFrame), total));

    m_timecodeValue->setText(
        timeline::timecode::fromFrame(m_model->currentFrame(), m_model->frameRate()));

    const media::FrameRate rate = m_model->frameRate();
    m_fpsValue->setText(rate.isValid()
                            ? QString::number(rate.toDouble(), 'g', 5)
                            : QStringLiteral("--"));
}

} // namespace atk::ui
