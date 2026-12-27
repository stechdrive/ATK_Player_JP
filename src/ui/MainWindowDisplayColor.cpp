#include "ui/MainWindow.h"

#include "media/MediaSource.h"
#include "playback/CompareSession.h"
#include "playback/CompareVideoLane.h"
#include "project/Project.h"
#include "ui/ApplicationSettings.h"
#include "ui/ComparisonCompositeWidget.h"
#include "ui/DisplayColor.h"
#include "ui/Theme.h"
#include "ui/ViewerWidget.h"

#include <QActionGroup>
#include <QDialog>
#include <QDialogButtonBox>
#include <QLabel>
#include <QMenu>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QTextBlock>
#include <QTextCursor>
#include <QTimer>
#include <QVBoxLayout>

namespace atk::ui {
namespace {
using media::ReviewCurve;
using media::VideoCurvePolicy;

QString curveName(ReviewCurve value)
{
    return value == ReviewCurve::Gamma24
        ? MainWindow::tr("Rec.709 (gamma 2.4)") : QStringLiteral("sRGB");
}

QString outputName(const platform::DisplayProfile& profile)
{
    const auto device = profile.device.section(QLatin1Char('\\'), -1);
    return profile.name.isEmpty() ? device : device + QStringLiteral("  /  ") + profile.name;
}

QString outputMode(const DisplayColor::Output& output, bool enabled)
{
    if (!enabled) return MainWindow::tr("ATK correction off");
    switch (output.profile.mode) {
    case platform::DisplayMode::Automatic: return MainWindow::tr("Windows auto colour management");
    case platform::DisplayMode::HDR: return MainWindow::tr("Windows HDR (SDR preview)");
    case platform::DisplayMode::Unknown: return MainWindow::tr("Unknown output or cloned display — no ICC correction");
    case platform::DisplayMode::SDR:
        if (output.transform) return MainWindow::tr("ATK display ICC");
        return output.profile.icc.isEmpty()
            ? MainWindow::tr("No readable profile — no ICC correction")
            : MainWindow::tr("Unsupported profile — no ICC correction");
    }
    return {};
}

QAction* choice(QMenu* menu, QActionGroup* group, const QString& name, const QString& text)
{
    auto* action = menu->addAction(text);
    action->setObjectName(name);
    action->setCheckable(true);
    group->addAction(action);
    return action;
}

} // namespace

void MainWindow::syncDisplayInputs()
{
    if (!m_displayColor) return;
    const auto curve = [this](int index) {
        if (index < 0 || index >= m_project->entries().size()) return ReviewCurve::Default;
        const auto& item = m_project->entries().at(index);
        return item.source ? item.source->reviewCurve() : ReviewCurve::Default;
    };
    const int b = isComparisonActive() ? m_project->indexForId(m_compare->sourceBId()) : -1;
    m_displayColor->setSourceCurves(curve(m_project->activeIndex()), curve(b));
}

// Resolve the target at the instant of the shortcut. The last open menu may
// describe another playlist entry or the other side of a comparison.
struct MainWindow::ReviewTarget {
    const project::SourceEntry* entry = nullptr;
    ReviewCurve fallback = ReviewCurve::Default;
    bool paneB = false;
    bool composite = false;
    bool unsupported = false;
};

MainWindow::ReviewTarget MainWindow::reviewTarget() const
{
    ReviewTarget target;
    target.paneB = m_compareLane && activeViewer() == m_viewerB;
    target.composite = isComparisonActive() && m_compareComposite->isVisible();
    const auto& frame = target.paneB ? m_compareLane->presentedFrame() : m_playback->currentVideoFrame();
    target.unsupported = frame.reviewSignal == media::ReviewSignal::Unsupported
        || (target.composite && !m_compareComposite->supportsDisplayCorrection());
    if (!m_displayColor || !m_displayColor->enabled() || target.unsupported || !frame.isValid()
        || !m_reviewOfflineId.isNull() || isShowingReviewLibrary() || !m_playback->hasMedia()
        || (target.paneB && !m_compareLane->isReady())) return target;

    const int index = target.paneB ? m_project->indexForId(m_compareLane->sourceId()) : m_project->activeIndex();
    if (index < 0 || index >= m_project->entries().size()) return target;
    const auto& entry = m_project->entries().at(index);
    if (!entry.source) return target;
    target.entry = &entry;
    target.fallback = m_displayColor->defaultFor(frame.reviewSignal);
    return target;
}

void MainWindow::changeReviewCurve(bool reset)
{
    if (!m_displayColor || isShowingReviewLibrary()) return;
    const auto target = reviewTarget();
    QWidget* surface = target.composite ? static_cast<QWidget*>(m_compareComposite) : activeViewer();
    QString text;
    if (!m_displayColor->enabled()) {
        text = tr("ATK correction off");
    } else if (target.unsupported) {
        text = tr("Outside the supported SDR range — correction bypassed");
    } else if (target.entry) {
        auto& source = *target.entry->source;
        const auto current = source.reviewCurve() == ReviewCurve::Default
            ? target.fallback : source.reviewCurve();
        const auto opposite = current == ReviewCurve::Gamma24 ? ReviewCurve::SRgb : ReviewCurve::Gamma24;
        const bool follow = reset || opposite == target.fallback;
        source.setReviewCurve(follow ? ReviewCurve::Default : opposite);
        syncDisplayInputs();
        text = follow ? tr("%1 (default)").arg(curveName(target.fallback)) : curveName(opposite);
        if (isComparisonActive())
            text.prepend(target.paneB ? QStringLiteral("B  ·  ") : QStringLiteral("A  ·  "));
    } else {
        return;
    }

    // A child overlay follows the viewer into video-only full screen. It
    // never becomes part of a frame, the comparison buffer or an export.
    const auto name = QStringLiteral("ReviewCurveNotice");
    delete surface->findChild<QLabel*>(name, Qt::FindDirectChildrenOnly);
    auto* notice = new QLabel(surface);
    notice->setObjectName(name);
    notice->setAttribute(Qt::WA_TransparentForMouseEvents);
    notice->setTextFormat(Qt::PlainText);
    notice->setStyleSheet(QStringLiteral("background: %1; color: %2; border: none; padding: 6px 12px;")
                          .arg(theme::panelBackground().name(), theme::textPrimary().name()));
    notice->setText(notice->fontMetrics().elidedText(text, Qt::ElideRight, qMax(1, surface->width() - 40)));
    notice->adjustSize();
    notice->move((surface->width() - notice->width()) / 2, 16);
    notice->show();
    connect(m_project.get(), &project::Project::activeIndexChanged, notice, &QWidget::hide);
    connect(m_displayColor, &DisplayColor::inputsChanged, notice, &QWidget::hide);
    QTimer::singleShot(1100, notice, &QObject::deleteLater);
}

void MainWindow::buildDisplayColorMenu(QMenu* viewMenu)
{
    auto* menu = viewMenu->addMenu(tr("Display colour management"));
    menu->setObjectName(QStringLiteral("DisplayColorMenu"));
    auto* modes = new QActionGroup(menu);
    auto* automatic = choice(menu, modes, QStringLiteral("DisplayColorAuto"), tr("Follow Windows display settings"));
    auto* off = choice(menu, modes, QStringLiteral("DisplayColorOff"), tr("Turn off ATK correction"));
    (m_displayColor->enabled() ? automatic : off)->setChecked(true);
    connect(modes, &QActionGroup::triggered, menu, [this, automatic](QAction* action) {
        m_displayColor->setEnabled(action == automatic);
        m_settings->setDisplayColorEnabled(action == automatic);
    });

    menu->addSeparator();
    auto* defaults = menu->addMenu(tr("Default video colour space"));
    defaults->setObjectName(QStringLiteral("DefaultVideoCurve"));
    auto* group = new QActionGroup(defaults);
    const auto addPolicy = [this, defaults, group](VideoCurvePolicy policy, const QString& id, const QString& name) {
        auto* action = choice(defaults, group, id, name);
        action->setChecked(m_displayColor->defaultCurve() == policy);
        connect(action, &QAction::triggered, this, [this, policy] {
            m_displayColor->setDefaultCurve(policy);
            m_settings->setDefaultVideoCurve(policy);
        });
    };
    addPolicy(VideoCurvePolicy::Auto, QStringLiteral("DefaultVideoAuto"),
              tr("Automatic (BT.709 transfer tag: gamma 2.4)"));
    addPolicy(VideoCurvePolicy::SRgb, QStringLiteral("DefaultVideoSRgb"), curveName(ReviewCurve::SRgb));
    addPolicy(VideoCurvePolicy::Gamma24, QStringLiteral("DefaultVideoGamma24"), curveName(ReviewCurve::Gamma24));

    auto* clip = menu->addMenu(tr("Colour space for this clip"));
    clip->setObjectName(QStringLiteral("ClipReviewCurve"));
    auto* overrides = new QActionGroup(clip);
    auto* follow = choice(clip, overrides, QStringLiteral("ClipCurveDefault"), tr("Use default"));
    auto* clipSrgb = choice(clip, overrides, QStringLiteral("ClipCurveSRgb"), curveName(ReviewCurve::SRgb));
    auto* clipGamma = choice(clip, overrides, QStringLiteral("ClipCurveGamma24"), curveName(ReviewCurve::Gamma24));
    for (auto* action : overrides->actions())
        action->setStatusTip(tr("Preview only, until this playlist is closed. Exports are unchanged."));

    menu->addSeparator();
    auto* summary = menu->addAction(QString());
    summary->setObjectName(QStringLiteral("DisplayColorSummary"));
    summary->setEnabled(false);
    auto* status = menu->addAction(tr("Monitor profiles and status..."));
    status->setObjectName(QStringLiteral("DisplayProfileStatus"));
    connect(status, &QAction::triggered, this, &MainWindow::showDisplayProfiles);
    connect(menu, &QMenu::aboutToShow, this, [=, this] {
        const auto target = reviewTarget();
        const bool enabled = m_displayColor->enabled();
        defaults->setEnabled(enabled);
        clip->setTitle(isComparisonActive()
            ? tr("Colour space for clip %1").arg(target.paneB ? QStringLiteral("B") : QStringLiteral("A"))
            : tr("Colour space for this clip"));
        clip->setEnabled(target.entry != nullptr);
        if (target.entry) {
            clip->setProperty("sourceId", target.entry->id);
            follow->setText(tr("Use default (%1)").arg(curveName(target.fallback)));
            switch (target.entry->source->reviewCurve()) {
            case ReviewCurve::Default: follow->setChecked(true); break;
            case ReviewCurve::SRgb: clipSrgb->setChecked(true); break;
            case ReviewCurve::Gamma24: clipGamma->setChecked(true); break;
            }
        }
        const auto* viewer = target.composite
            ? static_cast<QWidget*>(m_compareComposite) : static_cast<QWidget*>(activeViewer());
        const auto viewport = DisplayColor::nativeViewport(viewer);
        QStringList modesHere;
        for (const auto& output : m_displayColor->outputs()) {
            if (viewport.intersects(output.profile.pixels)) modesHere << outputMode(output, enabled);
        }
        modesHere.removeDuplicates();
        if (!enabled) summary->setText(tr("ATK correction off"));
        else if (target.unsupported) summary->setText(tr("Outside the supported SDR range — correction bypassed"));
        else if (modesHere.isEmpty()) summary->setText(tr("No display information"));
        else summary->setText(modesHere.join(QStringLiteral("  /  ")));
    });
    connect(overrides, &QActionGroup::triggered, menu, [=, this](QAction* action) {
        const auto target = reviewTarget();
        if (!target.entry || !clip->isEnabled() || target.entry->id != clip->property("sourceId").toUuid()) return;
        target.entry->source->setReviewCurve(action == follow ? ReviewCurve::Default
                                           : action == clipGamma ? ReviewCurve::Gamma24 : ReviewCurve::SRgb);
        syncDisplayInputs();
    });
}

void MainWindow::showDisplayProfiles()
{
    const auto name = QStringLiteral("DisplayProfileDialog");
    if (auto* open = findChild<QDialog*>(name)) {
        open->raise();
        open->activateWindow();
        return;
    }
    auto* dialog = new QDialog(this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setObjectName(name);
    dialog->setWindowTitle(tr("Monitor profiles and status"));
    dialog->resize(630, 362);
    auto* layout = new QVBoxLayout(dialog);
    auto* intro = new QLabel(tr("Windows may report sRGB to apps even when a measured ICC profile is assigned. "
                                "ATK does not apply the display profile twice. Turning off ATK correction "
                                "leaves Windows colour management in effect."), dialog);
    intro->setWordWrap(true);
    layout->addWidget(intro);
    auto* text = new QPlainTextEdit(dialog);
    text->setObjectName(QStringLiteral("DisplayProfileDetails"));
    text->setReadOnly(true);
    layout->addWidget(text, 1);
    const auto update = [this, text] {
        // Friendly names are not unique. Follow the actual viewer surface(s)
        // as they move across monitors, even when playback is paused.
        QList<QRect> views;
        for (const QWidget* view : QList<QWidget*>{m_viewer, m_viewerB, m_compareComposite})
            if (view->isVisible()) views << DisplayColor::nativeViewport(view);
        QStringList lines;
        QList<int> headings;
        for (const auto& output : m_displayColor->outputs()) {
            const auto& profile = output.profile;
            const auto shown = [](const QString& value) {
                return value.isEmpty() ? tr("Not reported") : value;
            };
            auto header = outputName(profile) + QStringLiteral("    (%1, %2)")
                .arg(profile.pixels.x()).arg(profile.pixels.y());
            for (const auto& view : views) {
                if (profile.pixels.intersects(view)) {
                    header += QStringLiteral("    ") + tr("[Viewer]");
                    break;
                }
            }
            if (!lines.isEmpty()) lines << QString();
            headings << int(lines.size());
            lines << header << outputMode(output, m_displayColor->enabled())
                  << tr("Assigned ICC   %1").arg(shown(profile.registeredProfile))
                  << tr("Reported to apps   %1").arg(shown(profile.effectiveProfile));
        }
        const auto details = lines.isEmpty() ? tr("No display information") : lines.join(QLatin1Char('\n'));
        if (text->toPlainText() == details) return;
        text->setPlainText(details);
        QTextCharFormat bold;
        bold.setFontWeight(QFont::Bold);
        for (int line : headings) {
            QTextCursor cursor(text->document()->findBlockByNumber(line));
            cursor.movePosition(QTextCursor::EndOfBlock, QTextCursor::KeepAnchor);
            cursor.mergeCharFormat(bold);
        }
    };
    connect(m_displayColor, &DisplayColor::outputsChanged, dialog, update);
    connect(m_displayColor, &DisplayColor::inputsChanged, dialog, update);
    connect(m_displayColor, &DisplayColor::placementChanged, dialog, update, Qt::QueuedConnection);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close, dialog);
    auto* refresh = buttons->addButton(tr("Re-read profiles"), QDialogButtonBox::ActionRole);
    connect(refresh, &QPushButton::clicked, m_displayColor, &DisplayColor::refresh);
    connect(buttons, &QDialogButtonBox::rejected, dialog, &QDialog::close);
    layout->addWidget(buttons);
    update();
    m_displayColor->refresh();
    dialog->show();
}

} // namespace atk::ui
