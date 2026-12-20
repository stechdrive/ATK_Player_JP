#include "ui/UserGuideWindow.h"

#include "core/Version.h"
#include "ui/IconProvider.h"
#include "ui/Resources.h"
#include "ui/Theme.h"

#include <QAbstractTextDocumentLayout>
#include <QFile>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QScreen>
#include <QScrollBar>
#include <QShortcut>
#include <QSignalBlocker>
#include <QSplitter>
#include <QTextBlock>
#include <QTextBrowser>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>

namespace atk::ui {
namespace {

// Fold full-width Latin keys and digits without changing QTextCursor positions.
QString searchText(QString text)
{
    for (QChar& ch : text) {
        if (ch >= QChar(0xff01) && ch <= QChar(0xff5e))
            ch = QChar(ch.unicode() - 0xfee0);
        else if (ch == QChar(0x3000))
            ch = QLatin1Char(' ');
    }
    return text;
}

QString readerStyle(int scale)
{
    const auto size = [scale](int px) { return QString::number(qRound(px * scale / 100.0)); };
    return QStringLiteral(
        "body { color: %1; font-size: %2px; }"
        "h2 { font-size: %3px; color: %4; margin-top: 26px; margin-bottom: 12px; }"
        "h3 { font-size: %5px; color: %6; margin-top: 21px; margin-bottom: 7px; }"
        "p { margin: 6px 0 10px 0; line-height: 145%; }"
        "ol, ul { margin-top: 5px; margin-bottom: 8px; }"
        "li { margin-bottom: 7px; line-height: 145%; }"
        "a { color: %6; text-decoration: underline; }"
        "code { font-family: 'Consolas'; font-size: %2px; color: %7; font-weight: bold; }"
        "strong { color: %4; }"
        "table { width: 100%; margin: 6px 0 12px 0; }"
        "th { background-color: %8; color: %4; text-align: left; }"
        "td { background-color: %9; }"
        "td, th { padding: 7px; vertical-align: top; }"
        "p.note { color: %7; }")
        .arg(theme::textPrimary().name(), size(15), size(23), theme::textOnAccent().name(),
             size(17), theme::accent().lighter(121).name(), theme::currentFrameNumber().name(),
             theme::cardSelected().name(), theme::panelBackground().name());
}

} // namespace

UserGuideWindow::UserGuideWindow(QScreen* target)
    : QWidget(nullptr, Qt::Window)
{
    ensureResourcesInitialized();
    setObjectName(QStringLiteral("UserGuideWindow"));
    setWindowTitle(tr("User Guide (Japanese) — %1").arg(QString::fromLatin1(version::kDisplayName)));
    setWindowIcon(icons::applicationIcon());
    setAttribute(Qt::WA_QuitOnClose, false);
    if (target) setScreen(target);
    resize(QSize(990, 736).boundedTo(screen()->availableGeometry().size() - QSize(40, 74)));

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    auto* tools = new QHBoxLayout();
    tools->setContentsMargins(12, 12, 12, 10);
    tools->setSpacing(6);
    layout->addLayout(tools);
    const auto button = [this, tools](const char* name, const char* icon, const QString& label) {
        auto* b = new QToolButton(this);
        b->setObjectName(QString::fromLatin1(name));
        if (*icon) b->setIcon(icons::icon(QString::fromLatin1(icon)));
        b->setAccessibleName(label);
        b->setToolTip(label);
        b->setFixedHeight(32);
        tools->addWidget(b);
        return b;
    };
    auto* contents = button("GuideToggleContents", "list", tr("Show or hide contents"));
    contents->setCheckable(true);
    contents->setChecked(true);
    contents->setText(tr("Contents"));
    contents->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    tools->addSpacing(6);
    m_search = new QLineEdit(this);
    m_search->setObjectName(QStringLiteral("GuideSearch"));
    m_search->setMinimumSize(120, 32);
    m_search->setClearButtonEnabled(true);
    m_search->setTextMargins(6, 0, 0, 0);
    m_search->setAccessibleName(tr("Search the guide"));
    m_search->setPlaceholderText(tr("Search the guide  (Ctrl+F)"));
    m_search->addAction(icons::icon(QStringLiteral("search")), QLineEdit::LeadingPosition);
    tools->addWidget(m_search, 1);
    m_count = new QLabel(this);
    m_count->setObjectName(QStringLiteral("GuideCount"));
    m_count->setAlignment(Qt::AlignCenter);
    m_count->setMinimumWidth(64);
    tools->addWidget(m_count);
    m_previous = button("GuidePrevious", "arrow-up", tr("Previous match (Shift+F3)"));
    m_next = button("GuideNext", "arrow-down", tr("Next match (F3)"));
    tools->addSpacing(10);
    m_smaller = button("GuideSmaller", "zoom-out", tr("Smaller text (Ctrl+-)"));
    m_scale = button("GuideResetZoom", "", tr("Reset text size (Ctrl+0)"));
    m_scale->setFixedWidth(56);
    m_larger = button("GuideLarger", "zoom-in", tr("Larger text (Ctrl++)"));

    auto* panes = new QSplitter(Qt::Horizontal, this);
    panes->setChildrenCollapsible(false);
    layout->addWidget(panes, 1);
    m_contents = new QListWidget(panes);
    m_contents->setObjectName(QStringLiteral("GuideContents"));
    m_contents->setAccessibleName(tr("Contents"));
    m_contents->setMinimumWidth(152);
    m_contents->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_contents->setStyleSheet(QStringLiteral(
        "QListWidget { font-size: 13px; padding: 6px 4px; }"
        "QListWidget::item { padding: 8px 6px; }"
        "QListWidget::item:selected { color: %1; background-color: %2; }")
        .arg(theme::textOnAccent().name(), theme::accentMuted().name()));
    m_reader = new QTextBrowser(panes);
    m_reader->setObjectName(QStringLiteral("GuideReader"));
    m_reader->setAccessibleName(tr("User Guide (Japanese)"));
    m_reader->setFrameShape(QFrame::NoFrame);
    m_reader->setReadOnly(true);
    m_reader->setAcceptDrops(false);
    m_reader->setOpenLinks(false);
    m_reader->setOpenExternalLinks(false);
    m_reader->setMinimumSize(320, 250);
    m_reader->setWordWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
    m_reader->document()->setDocumentMargin(24);
    panes->setSizes({242, 748});
    panes->setStretchFactor(1, 1);

    connect(contents, &QToolButton::toggled, m_contents, &QWidget::setVisible);
    connect(m_contents, &QListWidget::currentRowChanged, this, &UserGuideWindow::jumpToChapter);
    connect(m_contents, &QListWidget::itemClicked, this, [this](QListWidgetItem* item) {
        jumpToChapter(m_contents->row(item));
    });
    connect(m_reader->verticalScrollBar(), &QScrollBar::valueChanged, this, &UserGuideWindow::trackScroll);
    connect(m_reader->verticalScrollBar(), &QScrollBar::rangeChanged, this, &UserGuideWindow::trackScroll);
    connect(m_reader, &QTextBrowser::anchorClicked, this, [this](const QUrl& url) {
        // Only anchors in this embedded document are navigable.
        if (url.toString().startsWith(QLatin1Char('#'))) m_reader->scrollToAnchor(url.fragment());
    });
    connect(m_search, &QLineEdit::textChanged, this, &UserGuideWindow::search);
    connect(m_search, &QLineEdit::returnPressed, this, [this] { selectMatch(m_match + 1); });
    connect(m_previous, &QToolButton::clicked, this, [this] { selectMatch(m_match - 1); });
    connect(m_next, &QToolButton::clicked, this, [this] { selectMatch(m_match + 1); });
    connect(m_smaller, &QToolButton::clicked, this, [this] { render(m_zoom - 10); });
    connect(m_larger, &QToolButton::clicked, this, [this] { render(m_zoom + 10); });
    connect(m_scale, &QToolButton::clicked, this, [this] { render(100); });
    new QShortcut(QKeySequence::Find, this, [this] { m_search->setFocus(); m_search->selectAll(); });
    new QShortcut(QKeySequence::Close, this, [this] { close(); });
    new QShortcut(QKeySequence(Qt::CTRL | Qt::Key_Minus), this, [this] { m_smaller->click(); });
    new QShortcut(QKeySequence(Qt::CTRL | Qt::Key_Equal), this, [this] { m_larger->click(); });
    new QShortcut(QKeySequence(Qt::CTRL | Qt::Key_Plus), this, [this] { m_larger->click(); });
    new QShortcut(QKeySequence(Qt::CTRL | Qt::Key_0), this, [this] { m_scale->click(); });

    QFile file(QStringLiteral(":/help/USER_GUIDE_JA.html"));
    if (file.open(QIODevice::ReadOnly)) {
        // The same file opens standalone. The desktop reader supplies its own
        // navigation and palette, using the main article and its headings.
        const auto html = QString::fromUtf8(file.readAll());
        const auto start = html.indexOf(QStringLiteral("<main>"));
        const auto end = html.indexOf(QStringLiteral("</main>"));
        if (start >= 0 && end > start + 6) m_html = html.mid(start + 6, end - start - 6);
    }
    if (m_html.isEmpty()) m_html = tr("Could not load the embedded guide.").toHtmlEscaped();
    render(100);
    m_reader->setFocus();
}

void UserGuideWindow::present()
{
    if (isMinimized()) setWindowState(windowState() & ~Qt::WindowMinimized);
    show();
    raise();
    activateWindow();
}

void UserGuideWindow::keyPressEvent(QKeyEvent* event)
{
    if (event->key() == Qt::Key_F3) {
        selectMatch(m_match + (event->modifiers().testFlag(Qt::ShiftModifier) ? -1 : 1));
    } else if (event->key() == Qt::Key_Escape) {
        if (m_search->text().isEmpty()) close();
        else m_search->clear();
    } else {
        QWidget::keyPressEvent(event);
    }
}

void UserGuideWindow::render(int zoom)
{
    const bool atStart = m_reader->verticalScrollBar()->value() == 0;
    const int top = m_reader->cursorForPosition(QPoint(24, 22)).position();
    const auto marks = m_reader->extraSelections();
    const bool readingMatch = !marks.isEmpty()
        && m_reader->viewport()->rect().intersects(m_reader->cursorRect(marks.first().cursor));
    m_zoom = std::clamp(zoom, 80, 180);
    m_scale->setText(QStringLiteral("%1%").arg(m_zoom));
    m_smaller->setEnabled(m_zoom > 80);
    m_larger->setEnabled(m_zoom < 180);

    const QSignalBlocker blocker(m_contents);
    m_chapters.clear();
    m_contents->clear();
    auto* doc = m_reader->document();
    doc->setDefaultStyleSheet(readerStyle(m_zoom));
    m_reader->setHtml(QStringLiteral("<html><body>") + m_html + QStringLiteral("</body></html>"));
    for (auto block = doc->begin(); block.isValid(); block = block.next()) {
        if (block.blockFormat().headingLevel() != 2) continue;
        m_chapters.append(block.position());
        auto* item = new QListWidgetItem(
            QStringLiteral("%1   %2").arg(m_chapters.size(), 2, 10, QLatin1Char('0')).arg(block.text()), m_contents);
        item->setToolTip(block.text());
    }
    // Zoom changes layout only. Keep the current mark, but don't jump back
    // to it if the reader has since moved to another part of the guide.
    if (m_match >= 0) selectMatch(m_match);
    else search();
    if (!readingMatch) {
        QTextCursor cursor(doc);
        cursor.setPosition(top);
        auto* bar = m_reader->verticalScrollBar();
        bar->setValue(atStart ? 0 : bar->value() + m_reader->cursorRect(cursor).top() - 16);
    }
    trackScroll();
}

void UserGuideWindow::jumpToChapter(int row)
{
    if (row < 0 || row >= m_chapters.size()) return;
    auto* doc = m_reader->document();
    const auto block = doc->findBlock(m_chapters.at(row));
    const auto y = doc->documentLayout()->blockBoundingRect(block).top();
    m_reader->verticalScrollBar()->setValue(row == 0 ? 0 : qRound(y) - 16);
}

void UserGuideWindow::trackScroll()
{
    if (m_chapters.isEmpty()) return;
    const auto* bar = m_reader->verticalScrollBar();
    const int pos = m_reader->cursorForPosition(QPoint(1, 22)).position();
    const auto next = std::upper_bound(m_chapters.cbegin(), m_chapters.cend(), pos);
    const int row = bar->maximum() > 0 && bar->value() == bar->maximum() ? int(m_chapters.size()) - 1
        : std::max(0, int(next - m_chapters.cbegin()) - 1);
    const QSignalBlocker blocker(m_contents);
    m_contents->setCurrentRow(row);
}

void UserGuideWindow::search()
{
    m_matches.clear();
    m_match = -1;
    const QString term = searchText(m_search->text().trimmed());
    if (!term.isEmpty()) {
        const auto text = searchText(m_reader->toPlainText());
        qsizetype at = 0;
        while ((at = text.indexOf(term, at, Qt::CaseInsensitive)) >= 0) {
            m_matches.append(int(at));
            at += term.size();
        }
    }
    m_count->setVisible(!term.isEmpty());
    m_previous->setEnabled(m_matches.size() > 1);
    m_next->setEnabled(m_matches.size() > 1);
    if (m_matches.isEmpty()) {
        m_reader->setExtraSelections({});
        m_count->setText(term.isEmpty() ? QString() : tr("No matches"));
    } else {
        selectMatch(0);
    }
}

void UserGuideWindow::selectMatch(int index)
{
    if (m_matches.isEmpty()) return;
    const int count = int(m_matches.size());
    m_match = (index + count) % count;
    m_count->setText(QStringLiteral("%1 / %2").arg(m_match + 1).arg(count));
    QTextEdit::ExtraSelection mark;
    mark.cursor = QTextCursor(m_reader->document());
    mark.cursor.setPosition(m_matches.at(m_match));
    mark.cursor.setPosition(mark.cursor.position() + int(m_search->text().trimmed().size()),
                            QTextCursor::KeepAnchor);
    mark.format.setBackground(theme::currentFrameNumber());
    mark.format.setForeground(theme::timelineTrack());
    m_reader->setExtraSelections({mark});
    const auto rect = m_reader->cursorRect(mark.cursor);
    auto* bar = m_reader->verticalScrollBar();
    bar->setValue(bar->value() + rect.center().y() - m_reader->viewport()->height() / 3);
}

} // namespace atk::ui
