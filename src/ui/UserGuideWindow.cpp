#include "ui/UserGuideWindow.h"

#include "core/Version.h"
#include "ui/IconProvider.h"
#include "ui/Resources.h"
#include "ui/Theme.h"

#include <QAbstractTextDocumentLayout>
#include <QComboBox>
#include <QFile>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QResizeEvent>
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
#include <utility>

namespace atk::ui {
namespace {

class GuideReader final : public QTextBrowser {
public:
    explicit GuideReader(QWidget* parent) : QTextBrowser(parent)
    {
        setWordWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
        setLineWrapMode(QTextEdit::FixedPixelWidth);
    }

protected:
    void resizeEvent(QResizeEvent* event) override
    {
        const auto anchor = cursorForPosition(QPoint(24, 22));
        const auto previousTop = cursorRect(anchor).top();
        auto* bar = verticalScrollBar();
        const bool atStart = bar->value() == 0;
        QTextBrowser::resizeEvent(event);
        // Some mixed Japanese/Latin lines round up a pixel in QTextDocument.
        // Leave room for rounding without hiding genuine horizontal overflow.
        const int width = std::max(1, viewport()->width() - 2);
        if (width == lineWrapColumnOrWidth()) return;
        setLineWrapColumnOrWidth(width);
        // A fixed scroll offset can be many chapters away after reflow.
        if (!atStart) bar->setValue(bar->value() + cursorRect(anchor).top() - previousTop);
    }
};

// Fold width and kana without changing QTextCursor positions.
QString searchText(QString text)
{
    for (QChar& ch : text) {
        if (ch >= QChar(0xff01) && ch <= QChar(0xff5e))
            ch = QChar(ch.unicode() - 0xfee0);
        else if (ch == QChar(0x3000))
            ch = QLatin1Char(' ');
        else if (ch >= QChar(0x3041) && ch <= QChar(0x3096))
            ch = QChar(ch.unicode() + 0x60);
    }
    return text;
}

// A shortcut search for Ctrl+S should not match Ctrl+Shift+F, or F1 in F11.
bool shortcutQuery(QStringView word)
{
    return ((word.startsWith(u"Ctrl+", Qt::CaseInsensitive) || word.startsWith(u"Shift+", Qt::CaseInsensitive)
             || word.startsWith(u"Alt+", Qt::CaseInsensitive)) && !word.endsWith(u'+'))
        || (word.size() > 1 && word.startsWith(u'F', Qt::CaseInsensitive) && word.at(1).isDigit());
}

qsizetype occurrence(QStringView body, QStringView word, qsizetype from = 0)
{
    const bool shortcut = shortcutQuery(word);
    while ((from = body.indexOf(word, from, Qt::CaseInsensitive)) >= 0) {
        const auto end = from + word.size();
        const auto joinsKey = [](QChar c) { return c == u'+' || (c.unicode() < 128 && c.isLetterOrNumber()); };
        if (!shortcut || ((from == 0 || !joinsKey(body.at(from - 1)))
                          && (end == body.size() || !joinsKey(body.at(end))))) return from;
        from = end;
    }
    return -1;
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
        "p.note { color: %7; }"
        "p.route { background-color: %8; margin-bottom: 12px; }")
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
        b->setStyleSheet(QStringLiteral("QToolButton { min-width: 0; padding: 4px; }"));
        b->setFixedHeight(32);
        tools->addWidget(b);
        return b;
    };
    m_back = button("GuideBack", "chevron-left", tr("Back (Alt+Left)"));
    m_back->setEnabled(false);
    auto* contents = button("GuideToggleContents", "list", tr("Show or hide contents"));
    contents->setCheckable(true);
    contents->setChecked(true);
    contents->setText(tr("Contents"));
    contents->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    contents->setMinimumWidth(contents->sizeHint().width());
    tools->addSpacing(6);
    m_search = new QLineEdit(this);
    m_search->setObjectName(QStringLiteral("GuideSearch"));
    m_search->setMinimumSize(120, 32);
    // Override the app's minimum button width for the icons inside the edit.
    m_search->setStyleSheet(QStringLiteral(
        "QLineEdit QToolButton { min-width: 0; padding: 0; border: 0; background: transparent; }"));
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
    for (auto* icon : {m_back, m_previous, m_next, m_smaller, m_larger}) icon->setFixedWidth(36);

    auto* results = new QHBoxLayout();
    results->setContentsMargins(14, 0, 12, 4);
    results->setSpacing(10);
    m_topicLabel = new QLabel(this);
    m_topics = new QComboBox(this);
    m_topics->setObjectName(QStringLiteral("GuideTopics"));
    m_topics->setAccessibleName(tr("Matching sections"));
    m_topics->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    m_topicLabel->setBuddy(m_topics);
    results->addWidget(m_topicLabel);
    results->addWidget(m_topics, 1);
    layout->addLayout(results);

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
        "QListWidget::item { padding: 5px 6px; }"
        "QListWidget::item:selected { color: %1; background-color: %2; }")
        .arg(theme::textOnAccent().name(), theme::accentMuted().name()));
    m_reader = new GuideReader(panes);
    m_reader->setObjectName(QStringLiteral("GuideReader"));
    m_reader->setAccessibleName(tr("User Guide (Japanese)"));
    m_reader->setFrameShape(QFrame::NoFrame);
    m_reader->setReadOnly(true);
    m_reader->setAcceptDrops(false);
    m_reader->setOpenLinks(false);
    m_reader->setOpenExternalLinks(false);
    m_reader->setMinimumSize(320, 250);
    m_reader->document()->setDocumentMargin(20);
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
        if (!url.toString().startsWith(QLatin1Char('#'))) return;
        const auto before = readingPosition();
        m_reader->scrollToAnchor(url.fragment());
        remember(before);
    });
    connect(m_back, &QToolButton::clicked, this, &UserGuideWindow::goBack);
    connect(m_topics, &QComboBox::activated, this, [this](int row) {
        const auto before = readingPosition();
        selectMatch(m_topics->itemData(row).toInt());
        remember(before);
    });
    connect(m_search, &QLineEdit::textChanged, this, &UserGuideWindow::search);
    connect(m_search, &QLineEdit::returnPressed, this, [this] { selectMatch(m_match + 1); });
    connect(m_previous, &QToolButton::clicked, this, [this] { selectMatch(m_match - 1); });
    connect(m_next, &QToolButton::clicked, this, [this] { selectMatch(m_match + 1); });
    connect(m_smaller, &QToolButton::clicked, this, [this] { render(m_zoom - 10); });
    connect(m_larger, &QToolButton::clicked, this, [this] { render(m_zoom + 10); });
    connect(m_scale, &QToolButton::clicked, this, [this] { render(100); });
    new QShortcut(QKeySequence::Find, this, [this] { m_search->setFocus(); m_search->selectAll(); });
    new QShortcut(QKeySequence(Qt::ALT | Qt::Key_Left), this, [this] { goBack(); });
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

UserGuideWindow::Location UserGuideWindow::readingPosition() const
{
    const auto cursor = m_reader->cursorForPosition(QPoint(24, 22));
    return {cursor.position(), m_reader->cursorRect(cursor).top(), m_match, m_search->text()};
}

void UserGuideWindow::remember(Location before)
{
    const auto after = readingPosition();
    if (after.position == before.position && after.top == before.top) return;
    if (m_history.size() >= 50) m_history.removeFirst();
    m_history.append(before);
    m_back->setEnabled(true);
}

void UserGuideWindow::goBack()
{
    if (m_history.isEmpty()) return;
    const auto location = m_history.takeLast();
    if (location.match >= 0 && location.query == m_search->text()) {
        selectMatch(location.match);
    } else {
        m_search->clear();
    }
    QTextCursor cursor(m_reader->document());
    cursor.setPosition(location.position);
    auto* bar = m_reader->verticalScrollBar();
    bar->setValue(bar->value() + m_reader->cursorRect(cursor).top() - location.top);
    m_back->setEnabled(!m_history.isEmpty());
}

void UserGuideWindow::render(int zoom)
{
    const bool atStart = m_reader->verticalScrollBar()->value() == 0;
    const int top = m_reader->cursorForPosition(QPoint(24, 22)).position();
    const auto marks = m_reader->extraSelections();
    const bool readingMatch = std::any_of(marks.cbegin(), marks.cend(), [this](const auto& mark) {
        return m_reader->viewport()->rect().intersects(m_reader->cursorRect(mark.cursor));
    });
    m_zoom = std::clamp(zoom, 80, 180);
    m_scale->setText(QStringLiteral("%1%").arg(m_zoom));
    m_smaller->setEnabled(m_zoom > 80);
    m_larger->setEnabled(m_zoom < 180);

    const QSignalBlocker blocker(m_contents);
    m_chapters.clear();
    m_sections.clear();
    m_contents->clear();
    auto* doc = m_reader->document();
    doc->setDefaultStyleSheet(readerStyle(m_zoom));
    m_reader->setHtml(QStringLiteral("<html><body>") + m_html + QStringLiteral("</body></html>"));
    m_text = searchText(m_reader->toPlainText());
    QString chapter;
    for (auto block = doc->begin(); block.isValid(); block = block.next()) {
        const int level = block.blockFormat().headingLevel();
        if (level == 2) {
            m_chapters.append(block.position());
            chapter = QStringLiteral("%1   %2").arg(m_chapters.size(), 2, 10, QLatin1Char('0')).arg(block.text());
            auto* item = new QListWidgetItem(chapter, m_contents);
            item->setToolTip(block.text());
        }
        if (level == 2 || level == 3) {
            const auto lead = block.next();
            const int titleEnd = block.position() + block.length();
            const int end = level == 2 && lead.isValid() ? lead.position() + lead.length() : titleEnd;
            m_sections.append({block.position(), titleEnd, end,
                               level == 2 ? chapter : chapter + QStringLiteral("  /  ") + block.text()});
        }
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
    const auto before = readingPosition();
    auto* doc = m_reader->document();
    const auto block = doc->findBlock(m_chapters.at(row));
    const auto y = doc->documentLayout()->blockBoundingRect(block).top();
    m_reader->verticalScrollBar()->setValue(row == 0 ? 0 : qRound(y) - 16);
    remember(before);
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
    const bool firstSearch = !m_topicLabel->isVisibleTo(this);
    const auto before = readingPosition();
    m_topics->clear();
    m_matches.clear();
    m_match = -1;
    QString term = searchText(m_search->text().trimmed());
    // Also find the procedure under the old production term, which is
    // explained only once in the Japanese guide's opening index.
    term.replace(QStringLiteral("頭ボールド"), QStringLiteral("スレート"));
    term.replace(QStringLiteral("ボールド"), QStringLiteral("スレート"));
    if (!term.isEmpty()) {
        // Preserve exact phrases (including timecodes). Otherwise allow
        // space-separated words in either order within one procedure.
        const auto words = m_text.contains(term, Qt::CaseInsensitive)
            ? QStringList{term} : term.simplified().split(QLatin1Char(' '), Qt::SkipEmptyParts);
        enum class Rank { ExactKey, MainTopic, Heading, PartialHeading, Control, Body, Index };
        struct Result {
            Rank rank;
            int heading;
            QString path;
            QList<QList<Hit>> matches;
        };
        QList<Result> results;
        for (int i = 0; i < m_sections.size(); ++i) {
            const auto& section = m_sections.at(i);
            const int end = i + 1 < m_sections.size() ? m_sections.at(i + 1).position : int(m_text.size());
            const auto body = QStringView(m_text).sliced(section.position, end - section.position);
            QList<Hit> hits;
            int titleMatches = 0;
            for (const auto& word : words) {
                const auto at = occurrence(body, word);
                if (at < 0) break;
                hits.append({section.position + int(at), int(word.size())});
                if (hits.last().position < section.titleEnd) ++titleMatches;
            }
            if (hits.isEmpty() || hits.size() != words.size()) continue;
            // Prefer headings and the menu path at the start of a chapter
            // to incidental mentions and the links in the opening index.
            const bool inControl = std::any_of(hits.cbegin(), hits.cend(), [this](const Hit& hit) {
                return hit.position > 0 && m_text.at(hit.position - 1) == u'[';
            });
            const bool inLead = std::all_of(hits.cbegin(), hits.cend(), [&section](const Hit& hit) {
                return hit.position < section.leadEnd;
            });
            const bool chapter = section.leadEnd > section.titleEnd;
            Rank rank = inControl ? Rank::Control : Rank::Body;
            if (i == 0 && !titleMatches) rank = Rank::Index;
            else if (titleMatches == words.size() && (words.size() > 1 || chapter)) rank = Rank::MainTopic;
            else if (inLead || titleMatches == words.size()) rank = Rank::Heading;
            else if (titleMatches) rank = Rank::PartialHeading;
            if (words.size() == 1 && shortcutQuery(term)) {
                // Standalone keys in the reference tables link to the procedure.
                const auto block = m_reader->document()->findBlock(hits.first().position);
                if (searchText(block.text()).compare(term, Qt::CaseInsensitive) == 0) rank = Rank::ExactKey;
            }
            Result result{rank, section.position, section.path, {hits}};
            if (words.size() == 1) {
                auto next = hits.first().position - section.position + term.size();
                while ((next = occurrence(body, term, next)) >= 0) {
                    result.matches.append(QList<Hit>{{section.position + int(next), int(term.size())}});
                    next += term.size();
                }
            }
            results.append(std::move(result));
        }
        std::stable_sort(results.begin(), results.end(), [](const Result& a, const Result& b) {
            return a.rank < b.rank;
        });
        for (const auto& result : std::as_const(results)) {
            const int topic = m_topics->count();
            m_topics->addItem(result.path, int(m_matches.size()));
            for (const auto& hits : result.matches) m_matches.append({topic, result.heading, hits});
        }
    }
    m_topics->setVisible(!m_matches.isEmpty());
    m_topicLabel->setVisible(!term.isEmpty());
    m_topicLabel->setText(m_matches.isEmpty() ? tr("Try fewer words or a menu item name.")
                                              : tr("Matching sections"));
    m_count->setVisible(!term.isEmpty());
    m_previous->setEnabled(m_matches.size() > 1);
    m_next->setEnabled(m_matches.size() > 1);
    if (m_matches.isEmpty()) {
        m_reader->setExtraSelections({});
        m_count->setText(term.isEmpty() ? QString() : tr("No matches"));
    } else {
        selectMatch(0);
        if (firstSearch) remember(before);
    }
}

void UserGuideWindow::selectMatch(int index)
{
    if (m_matches.isEmpty()) return;
    const int count = int(m_matches.size());
    m_match = (index + count) % count;
    m_count->setText(QStringLiteral("%1 / %2").arg(m_match + 1).arg(count));
    const auto& match = m_matches.at(m_match);
    m_topics->setCurrentIndex(match.topic);
    QList<QTextEdit::ExtraSelection> marks;
    for (const auto& hit : match.hits) {
        QTextEdit::ExtraSelection mark;
        mark.cursor = QTextCursor(m_reader->document());
        mark.cursor.setPosition(hit.position);
        mark.cursor.setPosition(hit.position + hit.length, QTextCursor::KeepAnchor);
        mark.format.setBackground(theme::currentFrameNumber());
        mark.format.setForeground(theme::timelineTrack());
        marks.append(mark);
    }
    m_reader->setExtraSelections(marks);
    const auto closest = std::min_element(match.hits.cbegin(), match.hits.cend(),
        [](const Hit& a, const Hit& b) { return a.position < b.position; });
    QTextCursor cursor(m_reader->document());
    cursor.setPosition(closest->position);
    auto* bar = m_reader->verticalScrollBar();
    const auto hit = bar->value() + m_reader->cursorRect(cursor).center().y();
    const auto heading = m_reader->document()->findBlock(match.heading);
    const auto top = qRound(m_reader->document()->documentLayout()->blockBoundingRect(heading).top()) - 16;
    // Include the heading and entry point whenever the match fits below them.
    const int height = m_reader->viewport()->height();
    bar->setValue(hit - top < height * 2 / 3 ? top : hit - height / 3);
}

} // namespace atk::ui
