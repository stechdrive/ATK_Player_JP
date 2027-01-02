#include "ui/commands/CommandRegistry.h"

#include "core/Logging.h"

#include <QAction>
#include <QActionGroup>
#include <QAbstractSpinBox>
#include <QAbstractItemView>
#include <QAbstractSlider>
#include <QComboBox>
#include <QApplication>
#include <QKeyEvent>
#include <QKeySequence>
#include <QKeySequenceEdit>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QTextEdit>

namespace atk::ui {

CommandRegistry::CommandRegistry(QObject* parent)
    : QObject(parent)
{
    if (qApp) qApp->installEventFilter(this);
    for (const commands::CommandDefinition& definition : commands::allCommands()) {
        auto* action = new QAction(definition.title(), this);

        action->setObjectName(QString::fromLatin1(definition.key));
        action->setCheckable(definition.checkable);

        if (definition.defaultShortcut != nullptr) {
            action->setShortcut(QKeySequence(QString::fromLatin1(definition.defaultShortcut)));
            // The shortcut must work wherever focus sits inside the window --
            // the viewer, the timeline or the sources list.
            action->setShortcutContext(Qt::WindowShortcut);
        }

        const commands::CommandId id = definition.id;
        connect(action, &QAction::triggered, this, [this, id](bool checked) {
            emit commandTriggered(id, checked);
        });

        m_actions.insert(static_cast<int>(id), action);
        m_order.push_back(id);
    }
    // Holding Space must not flicker between play and pause.
    if (QAction* play = action(commands::CommandId::PlayPause)) play->setAutoRepeat(false);
    // Holding F during playback must create just one boundary.
    action(commands::CommandId::AddFootageMarker)->setAutoRepeat(false);
    action(commands::CommandId::AdjustFootageOffset)->setAutoRepeat(false);
    action(commands::CommandId::TogglePrecisionDither)->setAutoRepeat(false);
    action(commands::CommandId::ToggleReviewCurve)->setAutoRepeat(false);
    action(commands::CommandId::ResetReviewCurve)->setAutoRepeat(false);
    applyShortcutContexts();

    qCDebug(log::ui) << "Command registry built with" << m_actions.size() << "commands";
}

bool CommandRegistry::availableInLibrary(commands::CommandId id)
{
    using commands::CommandId;
    switch (id) {
    case CommandId::ShowReviewLibrary:
    case CommandId::NewReview:
    case CommandId::NewProject:
    case CommandId::OpenProject:
    case CommandId::OpenMedia:
    case CommandId::SaveProject:
    case CommandId::SaveProjectAs:
    case CommandId::ConfigureReviewSequence:
    case CommandId::ConfigureEditReview:
    case CommandId::Preferences:
    case CommandId::Quit:
    case CommandId::ShowWelcome:
    case CommandId::About:
    case CommandId::UserGuide:
    case CommandId::CheckForUpdates:
    case CommandId::OpenReleases:
        return true;
    default:
        return false;
    }
}

void CommandRegistry::setLibraryActive(bool active)
{
    if (m_libraryActive == active) return;
    m_libraryActive = active;
    // Qt remembers each action's explicitly disabled state while its group
    // is disabled. Keep existing exclusive groups (loop and hold modes).
    if (m_playerGroups.isEmpty()) {
        auto* player = new QActionGroup(this);
        player->setExclusive(false);
        m_playerGroups.push_back(player);
        for (const auto id : m_order) {
            if (availableInLibrary(id)) continue;
            QAction* a = action(id);
            if (auto* group = a->actionGroup()) {
                if (!m_playerGroups.contains(group)) m_playerGroups.push_back(group);
            } else {
                player->addAction(a);
            }
        }
    }
    for (auto* group : std::as_const(m_playerGroups)) group->setEnabled(!active);
}

bool CommandRegistry::eventFilter(QObject* watched, QEvent* event)
{
    if (m_libraryActive) return false;
    // WidgetShortcut normally keeps the inactive binding out of the lookup.
    // A main window can itself have focus, though, and owns these actions.
    // Ignore that final shortcut event without blocking menu or API triggers.
    if (event->type() == QEvent::Shortcut && watched->parent() == this) {
        const auto* command = qobject_cast<QAction*>(watched);
        return command && command->shortcutContext() == Qt::WidgetShortcut;
    }
    if (event->type() != QEvent::ShortcutOverride) return false;
    QWidget* focus = QApplication::focusWidget();
    auto* key = static_cast<QKeyEvent*>(event);
    const Qt::KeyboardModifiers modifiers = key->modifiers()
        & ~(Qt::KeypadModifier | Qt::GroupSwitchModifier);
    const QKeySequence sequence(key->keyCombination());

    // Play / Pause on a plain key (Space by default) must work wherever focus
    // sits in the player window. A frame-number box or read-only text keeps
    // focus after a click and would otherwise swallow it as typing; neither
    // has any use for a space. Returning true without accepting keeps the
    // widget from claiming the key, so the window shortcut runs.
    if (focus && modifiers == Qt::NoModifier) {
        QAction* play = action(commands::CommandId::PlayPause);
        const bool playKey = play && !play->shortcut().isEmpty()
            && sequence.matches(play->shortcut()) == QKeySequence::ExactMatch;
        const auto* line = qobject_cast<QLineEdit*>(focus);
        const auto* text = qobject_cast<QTextEdit*>(focus);
        const auto* plain = qobject_cast<QPlainTextEdit*>(focus);
        const bool noTyping = qobject_cast<QAbstractSpinBox*>(focus)
            || (line && line->isReadOnly()) || (text && text->isReadOnly()) || (plain && plain->isReadOnly());
        if (playKey && noTyping && play->associatedObjects().contains(focus->window())) return true;
    }

    // The list, slider or combo box being operated owns its arrow keys.
    if (focus && modifiers == Qt::NoModifier && (key->key() == Qt::Key_Up || key->key() == Qt::Key_Down)
        && (qobject_cast<QAbstractItemView*>(focus) || qobject_cast<QAbstractSlider*>(focus)
            || qobject_cast<QComboBox*>(focus))) {
        event->accept();
        return false;
    }
    const bool editing = qobject_cast<QLineEdit*>(focus)
        || qobject_cast<QTextEdit*>(focus)
        || qobject_cast<QPlainTextEdit*>(focus)
        || qobject_cast<QAbstractSpinBox*>(focus)
        || qobject_cast<QKeySequenceEdit*>(focus);
    if (!editing) return false;

    // Allow function keys for these commands in search, notes and frame fields.
    // Text shortcuts and the shortcut editor stay under widget control.
    if (key->key() >= Qt::Key_F1 && key->key() <= Qt::Key_F35) {
        for (const auto id : {commands::CommandId::UserGuide, commands::CommandId::AdjustFootageOffset,
                              commands::CommandId::TogglePrecisionDither, commands::CommandId::ToggleReviewCurve,
                              commands::CommandId::ResetReviewCurve}) {
            const auto* command = action(id);
            if (command && command->associatedObjects().contains(focus->window())
                && sequence.matches(command->shortcut()) == QKeySequence::ExactMatch) return true;
        }
    }
    const bool typing = modifiers == Qt::NoModifier || modifiers == Qt::ShiftModifier;
    const bool standardEdit = sequence.matches(QKeySequence::Copy) == QKeySequence::ExactMatch
        || sequence.matches(QKeySequence::Paste) == QKeySequence::ExactMatch
        || sequence.matches(QKeySequence::Cut) == QKeySequence::ExactMatch
        || sequence.matches(QKeySequence::SelectAll) == QKeySequence::ExactMatch
        || sequence.matches(QKeySequence::Undo) == QKeySequence::ExactMatch
        || sequence.matches(QKeySequence::Redo) == QKeySequence::ExactMatch;
    if (typing || standardEdit) event->accept();
    return false;
}

QAction* CommandRegistry::action(commands::CommandId id) const
{
    return m_actions.value(static_cast<int>(id), nullptr);
}

QList<QAction*> CommandRegistry::actionsFor(commands::CommandCategory category) const
{
    QList<QAction*> result;
    for (const commands::CommandDefinition& definition : commands::allCommands()) {
        if (definition.category == category) {
            if (QAction* a = action(definition.id)) {
                result.push_back(a);
            }
        }
    }
    return result;
}

QList<QAction*> CommandRegistry::allActions() const
{
    QList<QAction*> result;
    result.reserve(m_order.size());
    for (const commands::CommandId id : m_order) {
        if (QAction* a = action(id)) {
            result.push_back(a);
        }
    }
    return result;
}

void CommandRegistry::setShortcut(commands::CommandId id, const QKeySequence& shortcut)
{
    if (QAction* a = action(id)) {
        a->setShortcut(shortcut);
        a->setShortcutContext(Qt::WindowShortcut);
    }
    applyShortcutContexts();
}

void CommandRegistry::resetShortcutsToDefaults()
{
    for (const commands::CommandDefinition& definition : commands::allCommands()) {
        QAction* a = action(definition.id);
        if (a == nullptr) {
            continue;
        }
        a->setShortcut(definition.defaultShortcut != nullptr
                           ? QKeySequence(QString::fromLatin1(definition.defaultShortcut))
                           : QKeySequence());
    }
    applyShortcutContexts();
}

void CommandRegistry::applyShortcutOverrides(const QHash<QString, QString>& overrides)
{
    for (auto it = overrides.cbegin(); it != overrides.cend(); ++it) {
        const commands::CommandDefinition* definition = commands::find(it.key());
        if (definition == nullptr) {
            qCWarning(log::ui) << "Ignoring shortcut override for unknown command" << it.key();
            continue;
        }
        const auto shortcut = QKeySequence::fromString(it.value(), QKeySequence::PortableText);
        // An older profile may already use a newly assigned default (e.g. I or O).
        // Keep explicit assignments and clears. Never leave two active actions
        // competing for the same key or change the user's stored preferences.
        if (!shortcut.isEmpty()) {
            for (const auto& other : commands::allCommands()) {
                if (!other.defaultShortcut || overrides.contains(QString::fromLatin1(other.key))
                    || commands::isDrawingShortcut(other.id) != commands::isDrawingShortcut(definition->id))
                    continue;
                if (auto* current = action(other.id); current && current->shortcut() == shortcut)
                    current->setShortcut(QKeySequence());
            }
        }
        setShortcut(definition->id, shortcut);
    }
}

void CommandRegistry::setDrawing(bool drawing)
{
    if (m_drawing == drawing) return;
    m_drawing = drawing;
    applyShortcutContexts();
}

void CommandRegistry::applyShortcutContexts()
{
    QList<QKeySequence> drawingKeys;
    for (const commands::CommandId id : m_order) {
        if (!commands::isDrawingShortcut(id)) continue;
        if (QAction* a = action(id); a && !a->shortcut().isEmpty()) drawingKeys.push_back(a->shortcut());
    }
    // Keep inactive bindings visible in the menu and shortcut editor.
    for (const commands::CommandId id : m_order) {
        QAction* a = action(id);
        if (!a || a->shortcut().isEmpty()) continue;
        const bool off = commands::isDrawingShortcut(id) ? !m_drawing
                                                         : m_drawing && drawingKeys.contains(a->shortcut());
        a->setShortcutContext(off ? Qt::WidgetShortcut : Qt::WindowShortcut);
    }
}

} // namespace atk::ui
