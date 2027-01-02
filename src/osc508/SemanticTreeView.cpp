/*
    SPDX-FileCopyrightText: 2026 Henry Catalini Smith <henry@catalinismith.se>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "SemanticTreeView.h"

#include <KLocalizedString>

#include <QLibraryInfo>
#include <QLocale>
#include <QVersionNumber>
#include <QWindow>

#include <algorithm>
#include <cmath>

#include "../Screen.h"
#include "../ScreenWindow.h"
#include "../terminalDisplay/TerminalDisplay.h"
#include "../terminalDisplay/TerminalFonts.h"
#include "SemanticTree.h"
#include "config-konsole.h"

#if HAVE_DBUS
#include "ScreenReader.h"
#endif

using namespace Konsole;
using namespace Qt::Literals::StringLiterals;
using Osc508::Live;
using Osc508::Node;

namespace
{
QString string(const std::optional<std::string> &text)
{
    return text ? QString::fromStdString(*text) : QString();
}

// How much text a name or description made from other nodes can have, and how
// many nodes it can be made from
constexpr int MaxRelatedText = 4096;
constexpr int MaxRelatedNodes = 1000;

// Adds a part to such a text, as far as it fits, unless the part is empty
bool append(QString &text, QString part, const QString &separator)
{
    const auto left = MaxRelatedText - text.size();
    if (part.isEmpty() || left <= 0) {
        return false;
    }
    if (part.size() > left) {
        part.truncate(part.at(left - 1).isHighSurrogate() ? left - 1 : left);
    }
    if (!text.isEmpty()) {
        text += separator;
    }
    text += part;
    return true;
}

// The protocol counts code points, and Qt counts UTF-16 units.
int toUnits(const QString &text, quint32 codePoints)
{
    int i = 0;
    for (; codePoints > 0 && i < text.size(); --codePoints) {
        i += text.at(i).isHighSurrogate() && i + 1 < text.size() ? 2 : 1;
    }
    return i;
}

quint32 toCodePoints(const QString &text, int units)
{
    return quint32(text.left(std::max(units, 0)).toUcs4().size());
}

QAccessible::Role roleOf(const Node &node)
{
    static const QHash<QString, QAccessible::Role> roles{
        {u"alert"_s, QAccessible::AlertMessage},
        {u"alertdialog"_s, QAccessible::Dialog},
        {u"button"_s, QAccessible::Button},
        {u"cell"_s, QAccessible::Cell},
        {u"checkbox"_s, QAccessible::CheckBox},
        {u"code"_s, QAccessible::Paragraph},
        {u"columnheader"_s, QAccessible::ColumnHeader},
        {u"combobox"_s, QAccessible::ComboBox},
        {u"dialog"_s, QAccessible::Dialog},
        {u"document"_s, QAccessible::Document},
        {u"figure"_s, QAccessible::Graphic},
        {u"grid"_s, QAccessible::Table},
        {u"gridcell"_s, QAccessible::Cell},
        {u"heading"_s, QAccessible::Heading},
        {u"image"_s, QAccessible::Graphic},
        {u"link"_s, QAccessible::Link},
        {u"list"_s, QAccessible::List},
        {u"listbox"_s, QAccessible::List},
        {u"listitem"_s, QAccessible::ListItem},
        {u"menu"_s, QAccessible::PopupMenu},
        {u"menubar"_s, QAccessible::MenuBar},
        {u"menuitem"_s, QAccessible::MenuItem},
        {u"menuitemcheckbox"_s, QAccessible::MenuItem},
        {u"menuitemradio"_s, QAccessible::MenuItem},
        // Qt has no role for a meter. A screen reader reads out every change of
        // a progress bar, wherever the focus is, which nobody wants of a meter.
        {u"meter"_s, QAccessible::Indicator},
        {u"note"_s, QAccessible::Note},
        {u"option"_s, QAccessible::ListItem},
        {u"paragraph"_s, QAccessible::Paragraph},
        {u"progressbar"_s, QAccessible::ProgressBar},
        {u"radio"_s, QAccessible::RadioButton},
        {u"region"_s, QAccessible::Section},
        {u"row"_s, QAccessible::Row},
        {u"rowheader"_s, QAccessible::RowHeader},
        {u"scrollbar"_s, QAccessible::ScrollBar},
        {u"searchbox"_s, QAccessible::EditableText},
        {u"separator"_s, QAccessible::Separator},
        {u"slider"_s, QAccessible::Slider},
        {u"spinbutton"_s, QAccessible::SpinBox},
        {u"status"_s, QAccessible::StatusBar},
#if QT_VERSION >= QT_VERSION_CHECK(6, 11, 0)
        {u"switch"_s, QAccessible::Switch},
#else
        {u"switch"_s, QAccessible::CheckBox},
#endif
        {u"tab"_s, QAccessible::PageTab},
        {u"table"_s, QAccessible::Table},
        {u"tablist"_s, QAccessible::PageTabList},
        {u"terminal"_s, QAccessible::Terminal},
        {u"text"_s, QAccessible::StaticText},
        {u"textbox"_s, QAccessible::EditableText},
        {u"timer"_s, QAccessible::StatusBar},
        {u"toolbar"_s, QAccessible::ToolBar},
        {u"tooltip"_s, QAccessible::ToolTip},
        {u"tree"_s, QAccessible::Tree},
        {u"treeitem"_s, QAccessible::TreeItem},
    };
    return roles.value(QString::fromStdString(node.role), QAccessible::Grouping);
}

bool hasRole(const Node &node, std::initializer_list<std::string_view> roles)
{
    return std::ranges::find(roles, std::string_view(node.role)) != roles.end();
}

// Whether a node's children are items that can be selected
bool holdsItems(const Node &node)
{
    return hasRole(node, {"list", "listbox", "menu", "menubar", "tablist", "tree", "grid", "radiogroup"});
}

bool isFocusable(const Node &node)
{
    return !node.disabled
        && (!node.actions.empty() || node.is_text_field()
            || hasRole(node,
                       {"button",
                        "link",
                        "checkbox",
                        "switch",
                        "radio",
                        "option",
                        "menuitem",
                        "tab",
                        "menuitemcheckbox",
                        "menuitemradio",
                        "treeitem",
                        "slider",
                        "spinbutton",
                        "gridcell"}));
}

// Whether the value is text one can move through
bool hasText(const Node &node)
{
    return node.is_text_field() || node.role == "document" || (node.sel && hasRole(node, {"code", "log"}));
}

std::u32string codePoints(const std::optional<std::string> &text)
{
    return string(text).toStdU32String();
}

// The most letters two texts have in common, in the same order, as Python's
// difflib counts them
size_t matching(std::u32string_view a, std::u32string_view b)
{
    size_t best = 0, atA = 0, atB = 0;
    std::vector<size_t> lengths(b.size() + 1);
    for (size_t i = 0; i < a.size(); ++i) {
        for (auto j = b.size(); j-- > 0;) {
            lengths[j + 1] = a[i] == b[j] ? lengths[j] + 1 : 0;
            if (lengths[j + 1] > best) {
                best = lengths[j + 1];
                atA = i + 1 - best;
                atB = j + 1 - best;
            }
        }
    }
    if (best == 0) {
        return 0;
    }
    return best + matching(a.substr(0, atA), b.substr(0, atB)) + matching(a.substr(atA + best), b.substr(atB + best));
}

// Whether Orca would take a new name for the old one and say nothing. It skips
// names that are 85% the same, such as those of numbered rows.
bool orcaSkips(const QString &before, const QString &after)
{
    const auto a = before.toLower().toStdU32String();
    const auto b = after.toLower().toStdU32String();
    if (a.empty() || b.empty()) {
        return a == b;
    }
    if (a.size() > 500 || b.size() > 500) {
        return true;
    }
    // A little under Orca's limit: hearing a name twice beats not at all.
    return 2. * double(matching(a, b)) / double(a.size() + b.size()) >= .84;
}

// Actions Qt has a name for, and what assistive technologies can call the rest
struct ActionName {
    std::string_view action;
    QString name;
};

const std::vector<ActionName> &actionNames()
{
    static const std::vector<ActionName> names{
        // The first is what an assistive technology does to activate a node.
        {"click", QAccessibleActionInterface::pressAction()},
        {"focus", QAccessibleActionInterface::setFocusAction()},
        {"increment", QAccessibleActionInterface::increaseAction()},
        {"decrement", QAccessibleActionInterface::decreaseAction()},
        {"show_context_menu", QAccessibleActionInterface::showMenuAction()},
        {"scroll_up", QAccessibleActionInterface::scrollUpAction()},
        {"scroll_down", QAccessibleActionInterface::scrollDownAction()},
        {"expand", u"Expand"_s},
        {"collapse", u"Collapse"_s},
        {"scroll_into_view", u"Scroll Into View"_s},
        {"dismiss", u"Dismiss"_s},
    };
    return names;
}
}

/* The accessible object of a node. It has no QObject, so Qt's cache owns it
 * once it's registered. */
class Konsole::SemanticNode : public QAccessibleInterface,
                              public QAccessibleTextInterface,
                              public QAccessibleEditableTextInterface,
                              public QAccessibleValueInterface,
                              public QAccessibleActionInterface,
                              public QAccessibleTableInterface,
                              public QAccessibleTableCellInterface,
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
                              public QAccessibleAttributesInterface,
#endif
                              public QAccessibleSelectionInterface
{
public:
    // What assistive technologies were last told
    struct Told {
        QString name, description, text;
        int caret = 0, selectionStart = 0, selectionEnd = 0;
        bool selected = false, checked = false, mixed = false, disabled = false, expanded = false;
        std::optional<double> num;
    };

    SemanticNode(SemanticTreeView *view, quint32 id, QAccessible::Role role)
        : _view(view)
        , _id(id)
        , _role(role)
        , accessibleId(QAccessible::registerAccessibleInterface(this))
    {
    }

    ~SemanticNode() override
    {
        if (_view && _view->_nodes.value(_id) == this) {
            _view->_nodes.remove(_id);
        }
    }

    // From here on it's as if it weren't there.
    void detach()
    {
        _view = nullptr;
    }

    // It's no longer in the tree, but still there for whoever was on it, in
    // what's left of where it was.
    void leave(quint32 parent)
    {
        _left = true;
        _leftParent = parent;
    }

    quint32 leftParent() const
    {
        return _leftParent;
    }

    Told now() const
    {
        Told t;
        const Node &n = *node();
        t.name = text(QAccessible::Name);
        t.description = _view->descriptionOf(n);
        if (hasText(n)) {
            t.text = string(n.value);
            const int end = int(t.text.size());
            const int anchor = n.sel ? toUnits(t.text, n.sel->anchor) : end;
            t.caret = n.sel ? toUnits(t.text, n.sel->focus) : end;
            t.selectionStart = std::min(anchor, t.caret);
            t.selectionEnd = std::max(anchor, t.caret);
        }
        t.selected = _view->isSelected(_id);
        const auto s = state();
        t.checked = s.checked;
        t.mixed = s.checkStateMixed;
        t.disabled = n.disabled;
        t.expanded = s.expanded;
        t.num = n.num;
        return t;
    }

    // QAccessibleInterface

    bool isValid() const override
    {
        return _left ? _view != nullptr : node() != nullptr;
    }

    QObject *object() const override
    {
        return nullptr;
    }

    QWindow *window() const override
    {
        return _view ? _view->_display->window()->windowHandle() : nullptr;
    }

    QAccessibleInterface *parent() const override
    {
        if (!_view) {
            return nullptr;
        }
        if (auto *const parent = _view->interfaceFor(_left ? _leftParent : _view->_parents.value(_id))) {
            return parent;
        }
        return QAccessible::queryAccessibleInterface(_view->_display);
    }

    QAccessibleInterface *child(int index) const override
    {
        const auto children = childIds();
        return index >= 0 && index < children.size() ? _view->interfaceFor(children.at(index)) : nullptr;
    }

    int childCount() const override
    {
        return int(childIds().size());
    }

    int indexOfChild(const QAccessibleInterface *child) const override
    {
        const auto children = childIds();
        for (int i = 0; i < children.size(); ++i) {
            if (_view->interfaceFor(children.at(i)) == child) {
                return i;
            }
        }
        return -1;
    }

    QAccessibleInterface *childAt(int x, int y) const override
    {
        for (const auto id : childIds()) {
            if (_view->rectOf(id).contains(x, y)) {
                return _view->interfaceFor(id);
            }
        }
        return nullptr;
    }

    QAccessibleInterface *focusChild() const override
    {
        return _view ? _view->focus() : nullptr;
    }

    QList<std::pair<QAccessibleInterface *, QAccessible::Relation>> relations(QAccessible::Relation match) const override
    {
        QList<std::pair<QAccessibleInterface *, QAccessible::Relation>> result;
        const Node *const n = node();
        if (!n) {
            return result;
        }
        const auto add = [&](const std::vector<uint32_t> &ids, QAccessible::Relation relation) {
            if (!(match & relation)) {
                return;
            }
            for (const auto id : ids) {
                if (auto *const other = _view->interfaceFor(id)) {
                    result.emplace_back(other, relation);
                }
            }
        };
        // Qt's relations say what the other object is to this one.
        // With several labels the name has them all, and Orca would say the
        // first of them as well.
        if (!n->label && n->labelled_by.size() == 1) {
            add(n->labelled_by, QAccessible::Label);
        }
        add(n->controls, QAccessible::Controlled);
        add(n->described_by, QAccessible::DescriptionFor);
        // Both ways, because Orca reads the texts in a dialog that aren't
        // the label of something.
        const auto addThoseThatName = [&](auto field, QAccessible::Relation relation) {
            if (!(match & relation)) {
                return;
            }
            for (const auto &[id, other] : _view->_tree->nodes) {
                if (std::ranges::find((*other).*field, _id) != ((*other).*field).end()) {
                    add({id}, relation);
                }
            }
        };
        addThoseThatName(&Node::labelled_by, QAccessible::Labelled);
        addThoseThatName(&Node::described_by, QAccessible::Described);
        if (match & QAccessible::Controller) {
            for (const auto &[id, other] : _view->_tree->nodes) {
                if (std::ranges::find(other->controls, _id) != other->controls.end()) {
                    add({id}, QAccessible::Controller);
                }
            }
        }
        return result;
    }

    QString text(QAccessible::Text t) const override
    {
        const Node *const n = node();
        if (!n) {
            return _left && t == QAccessible::Name ? told.name : QString();
        }
        switch (t) {
        case QAccessible::Name:
            return _view->nameOf(*n);
        case QAccessible::Description: {
            // Orca takes the name of a combo box for its value if it has one,
            // and so never says the text in one that the user can type in. It
            // reads this as the box gets the focus. No event tells of it, as it
            // would be said over the echo of what the user types.
            const QString description = _view->descriptionOf(*n);
            const QString value = string(n->value);
            const QString name = _view->ownNameOf(*n);
            if (n->role != "combobox" || !n->is_text_field() || n->is_protected || value.isEmpty() || name.isEmpty() || value == name) {
                return description;
            }
            return description.isEmpty() ? value : value + u", "_s + description;
        }
        case QAccessible::Value:
            return string(n->value);
        default:
            return {};
        }
    }

    void setText(QAccessible::Text t, const QString &text) override
    {
        if (t == QAccessible::Value) {
            setValue(text);
        }
    }

    QRect rect() const override
    {
        return _view ? _view->rectOf(_id) : QRect();
    }

    QAccessible::Role role() const override
    {
        return _role;
    }

    QAccessible::State state() const override
    {
        QAccessible::State s;
        const Node *const n = node();
        if (!n) {
            s.invalid = true;
            return s;
        }
        // A program can put the focus on anything, such as a list without items.
        s.focusable = isFocusable(*n) || _view->_focus == _id;
        s.focused = _view->focus() == this;
        s.disabled = n->disabled;
        s.offscreen = _view->isScrolledOut(_id);
        s.busy = n->busy;
        s.readOnly = n->readonly;
        s.editable = n->is_text_field() && !n->readonly;
        s.multiLine = n->multiline;
        s.passwordEdit = n->is_protected;
        s.searchEdit = n->role == "searchbox";
        s.multiSelectable = n->multiselectable;
        s.modal = n->role == "alertdialog";
        s.selected = _view->isSelected(_id);
        s.selectable = s.selected || n->selected || hasRole(*n, {"option", "tab", "treeitem", "gridcell"});
        s.expandable = n->expanded.has_value();
        // Never `collapsed`. Clients keep the states and only hear what changes
        // about `expanded`, so it would stay when something opens.
        s.expanded = n->expanded.value_or(false);
        s.hasPopup = n->has_popup.has_value();
        s.checkable = n->checked || n->pressed || hasRole(*n, {"checkbox", "switch", "radio", "menuitemcheckbox", "menuitemradio"});
        s.checked = n->checked == Osc508::Checked::True || n->pressed.value_or(false);
        s.checkStateMixed = n->checked == Osc508::Checked::Mixed;
        s.pressed = n->pressed.value_or(false);
        return s;
    }

    void *interface_cast(QAccessible::InterfaceType type) override
    {
        const Node *const n = node();
        if (!n) {
            return nullptr;
        }
        switch (type) {
        case QAccessible::TextInterface:
            return hasText(*n) ? static_cast<QAccessibleTextInterface *>(this) : nullptr;
        case QAccessible::EditableTextInterface:
            return n->is_text_field() && accepts("set_value") ? static_cast<QAccessibleEditableTextInterface *>(this) : nullptr;
        case QAccessible::ValueInterface:
            return n->num ? static_cast<QAccessibleValueInterface *>(this) : nullptr;
        case QAccessible::ActionInterface:
            return !actionNames().isEmpty() ? static_cast<QAccessibleActionInterface *>(this) : nullptr;
        case QAccessible::SelectionInterface:
            return holdsItems(*n) ? static_cast<QAccessibleSelectionInterface *>(this) : nullptr;
        // Screen readers get the headers of a cell from these.
        case QAccessible::TableInterface:
            return Osc508::Table::is_table(n->role) ? static_cast<QAccessibleTableInterface *>(this) : nullptr;
        case QAccessible::TableCellInterface:
            return Osc508::Table::is_cell(n->role) && ownTable().find(_id) ? static_cast<QAccessibleTableCellInterface *>(this) : nullptr;
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
        case QAccessible::AttributesInterface:
            return static_cast<QAccessibleAttributesInterface *>(this);
#endif
        default:
            return nullptr;
        }
    }

    // QAccessibleTextInterface

    void selection(int index, int *start, int *end) const override
    {
        const Told t = isValid() ? now() : Told();
        *start = index == 0 ? t.selectionStart : 0;
        *end = index == 0 ? t.selectionEnd : 0;
    }

    int selectionCount() const override
    {
        const Told t = isValid() ? now() : Told();
        return t.selectionStart != t.selectionEnd ? 1 : 0;
    }

    void addSelection(int start, int end) override
    {
        select(start, end);
    }

    void removeSelection(int index) override
    {
        if (index == 0) {
            setCursorPosition(cursorPosition());
        }
    }

    void setSelection(int index, int start, int end) override
    {
        if (index == 0) {
            select(start, end);
        }
    }

    int cursorPosition() const override
    {
        return isValid() ? now().caret : 0;
    }

    void setCursorPosition(int position) override
    {
        select(position, position);
    }

    QString text(int start, int end) const override
    {
        const QString all = text(QAccessible::Value);
        start = std::clamp(start, 0, int(all.size()));
        return all.mid(start, std::clamp(end, start, int(all.size())) - start);
    }

    int characterCount() const override
    {
        return int(text(QAccessible::Value).size());
    }

    // The protocol says where a field is, but not its characters.
    QRect characterRect(int) const override
    {
        return rect();
    }

    int offsetAtPoint(const QPoint &) const override
    {
        return -1;
    }

    void scrollToSubstring(int, int) override
    {
        if (_view && _view->_source) {
            _view->_source->act(_id, "scroll_into_view");
        }
    }

    QString attributes(int, int *start, int *end) const override
    {
        *start = 0;
        *end = characterCount();
        return {};
    }

    // QAccessibleEditableTextInterface

    void deleteText(int start, int end) override
    {
        // A password isn't known, so it can only be replaced as a whole.
        if (const Node *const n = node(); n && !n->is_protected) {
            replaceText(start, end, QString());
        }
    }

    void insertText(int offset, const QString &text) override
    {
        if (const Node *const n = node(); n && !n->is_protected) {
            replaceText(offset, offset, text);
        }
    }

    void replaceText(int start, int end, const QString &text) override
    {
        const int count = characterCount();
        start = std::clamp(start, 0, count);
        setValue(this->text(0, start) + text + this->text(std::clamp(end, start, count), count));
    }

    // QAccessibleValueInterface

    QVariant currentValue() const override
    {
        return number(&Node::num);
    }

    void setCurrentValue(const QVariant &value) override
    {
        if (_view && _view->_source) {
            _view->_source->setValue(_id, value.toDouble());
        }
    }

    QVariant maximumValue() const override
    {
        return number(&Node::max);
    }

    QVariant minimumValue() const override
    {
        return number(&Node::min);
    }

    QVariant minimumStepSize() const override
    {
        return number(&Node::step);
    }

    // QAccessibleActionInterface

    QStringList actionNames() const override
    {
        QStringList names;
        for (const Offered &offered : offeredActions()) {
            names << offered.name;
        }
        return names;
    }

    void doAction(const QString &actionName) override
    {
        for (const Offered &offered : offeredActions()) {
            if (offered.name != actionName) {
                continue;
            }
            if (offered.customId != 0) {
                _view->_source->actCustom(_id, offered.customId);
                return;
            }
            if (offered.action == "focus") {
                _view->_display->setFocus();
            }
            _view->_source->act(_id, offered.action);
            return;
        }
    }

    QStringList keyBindingsForAction(const QString &) const override
    {
        return {};
    }

    // QAccessibleSelectionInterface. Programs decide what's selected, so this
    // only passes on what `click` would do.

    int selectedItemCount() const override
    {
        return int(selectedItems().size());
    }

    QList<QAccessibleInterface *> selectedItems() const override
    {
        QList<QAccessibleInterface *> items;
        for (const auto id : childIds()) {
            if (_view->isSelected(id)) {
                items << _view->interfaceFor(id);
            }
        }
        return items;
    }

    bool select(QAccessibleInterface *child) override
    {
        const int index = indexOfChild(child);
        return index >= 0 && _view->_source && _view->_source->act(childIds().at(index), "click");
    }

    bool unselect(QAccessibleInterface *) override
    {
        return false;
    }

    bool selectAll() override
    {
        return false;
    }

    bool clear() override
    {
        return false;
    }

    // QAccessibleTableInterface. Programs decide what's selected here too.

    QAccessibleInterface *caption() const override
    {
        return nullptr;
    }

    QAccessibleInterface *summary() const override
    {
        return nullptr;
    }

    // Null for a cell that the program hasn't sent, as in a long table that
    // has scrolled
    QAccessibleInterface *cellAt(int row, int column) const override
    {
        const auto table = ownTable();
        const auto *const cell = row >= 0 && column >= 0 ? table.at(quint32(row), quint32(column)) : nullptr;
        return cell ? _view->interfaceFor(cell->id) : nullptr;
    }

    int selectedCellCount() const override
    {
        return int(selectedCells().size());
    }

    QList<QAccessibleInterface *> selectedCells() const override
    {
        std::vector<uint32_t> ids;
        for (const auto &cell : ownTable().cells) {
            if (_view->isSelected(cell.id)) {
                ids.push_back(cell.id);
            }
        }
        return interfaces(ids);
    }

    QString columnDescription(int column) const override
    {
        QStringList names;
        for (const auto &cell : ownTable().cells) {
            if (cell.column_header && column >= 0 && cell.col == quint32(column)) {
                names << _view->nameOf(*_view->node(cell.id));
            }
        }
        return names.join(u", "_s);
    }

    QString rowDescription(int row) const override
    {
        QStringList names;
        for (const auto &cell : ownTable().cells) {
            if (cell.row_header && row >= 0 && cell.row == quint32(row)) {
                names << _view->nameOf(*_view->node(cell.id));
            }
        }
        return names.join(u", "_s);
    }

    int selectedColumnCount() const override
    {
        return 0;
    }

    int selectedRowCount() const override
    {
        return int(selectedRows().size());
    }

    int columnCount() const override
    {
        return toIndex(ownTable().cols);
    }

    int rowCount() const override
    {
        return toIndex(ownTable().rows);
    }

    QList<int> selectedColumns() const override
    {
        return {};
    }

    QList<int> selectedRows() const override
    {
        QList<int> rows;
        for (const auto &cell : ownTable().cells) {
            if (_view->isSelected(_view->_parents.value(cell.id)) && !rows.contains(toIndex(cell.row))) {
                rows << toIndex(cell.row);
            }
        }
        return rows;
    }

    bool isColumnSelected(int) const override
    {
        return false;
    }

    bool isRowSelected(int row) const override
    {
        return selectedRows().contains(row);
    }

    bool selectRow(int) override
    {
        return false;
    }

    bool selectColumn(int) override
    {
        return false;
    }

    bool unselectRow(int) override
    {
        return false;
    }

    bool unselectColumn(int) override
    {
        return false;
    }

    void modelChange(QAccessibleTableModelChangeEvent *) override
    {
    }

    // QAccessibleTableCellInterface

    bool isSelected() const override
    {
        return _view && _view->isSelected(_id);
    }

    QList<QAccessibleInterface *> columnHeaderCells() const override
    {
        return interfaces(ownTable().column_headers(_id));
    }

    QList<QAccessibleInterface *> rowHeaderCells() const override
    {
        return interfaces(ownTable().row_headers(_id));
    }

    int columnIndex() const override
    {
        const auto table = ownTable();
        const auto *const cell = table.find(_id);
        return cell ? toIndex(cell->col) : -1;
    }

    int rowIndex() const override
    {
        const auto table = ownTable();
        const auto *const cell = table.find(_id);
        return cell ? toIndex(cell->row) : -1;
    }

    // The protocol has no cells that span several.
    int columnExtent() const override
    {
        return 1;
    }

    int rowExtent() const override
    {
        return 1;
    }

    QAccessibleInterface *table() const override
    {
        return node() ? _view->interfaceFor(_view->tableOf(_id).first) : nullptr;
    }

#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
    // QAccessibleAttributesInterface

    QList<QAccessible::Attribute> attributeKeys() const override
    {
        QList<QAccessible::Attribute> keys{QAccessible::Attribute::Custom};
        const Node *const n = node();
        if (n && (n->level || _view->_levels.contains(_id))) {
            keys << QAccessible::Attribute::Level;
        }
        if (n && n->lang) {
            keys << QAccessible::Attribute::Locale;
        }
#if QT_VERSION >= QT_VERSION_CHECK(6, 11, 0)
        if (n && n->orientation) {
            keys << QAccessible::Attribute::Orientation;
        }
#endif
        return keys;
    }

    QVariant attributeValue(QAccessible::Attribute key) const override
    {
        const Node *const n = node();
        if (!n) {
            return {};
        }
        if (key == QAccessible::Attribute::Level && n->level) {
            return int(std::min(*n->level, quint32(INT_MAX)));
        }
        if (key == QAccessible::Attribute::Level && _view->_levels.contains(_id)) {
            return _view->_levels.value(_id);
        }
        if (key == QAccessible::Attribute::Locale && n->lang) {
            return QLocale(string(n->lang));
        }
#if QT_VERSION >= QT_VERSION_CHECK(6, 11, 0)
        // Only if the program says it. Orca says "horizontal slider" for one that is, and the usual way isn't worth a word.
        if (key == QAccessible::Attribute::Orientation && n->orientation) {
            return QVariant::fromValue(*n->orientation == Osc508::Orientation::Vertical ? Qt::Vertical : Qt::Horizontal);
        }
#endif
        if (key != QAccessible::Attribute::Custom) {
            return {};
        }
        // The names are those of the Core Accessibility API Mappings.
        QHash<QString, QString> custom;
        const auto count = [&](const QString &name, const std::optional<uint32_t> &v) {
            if (v) {
                custom.insert(name, QString::number(*v));
            }
        };
        count(u"posinset"_s, n->pos);
        count(u"setsize"_s, Osc508::set_size(*_view->_tree, *n));
        count(u"rowcount"_s, n->rows);
        count(u"colcount"_s, n->cols);
        if (n->placeholder) {
            custom.insert(u"placeholder-text"_s, string(n->placeholder));
        }
        return QVariant::fromValue(custom);
    }
#endif

private:
    const Node *node() const
    {
        // Another node may have the id by now.
        return _view && !_left ? _view->node(_id) : nullptr;
    }

    QList<quint32> childIds() const
    {
        return _view && !_left ? _view->childrenOf(_id) : QList<quint32>();
    }

    // The table that it is, or is a cell of
    Osc508::Table ownTable() const
    {
        return node() ? _view->tableOf(_id).second : Osc508::Table();
    }

    QList<QAccessibleInterface *> interfaces(const std::vector<uint32_t> &ids) const
    {
        QList<QAccessibleInterface *> result;
        for (const auto id : ids) {
            if (auto *const other = _view->interfaceFor(id)) {
                result << other;
            }
        }
        return result;
    }

    static int toIndex(quint32 value)
    {
        return int(std::min(value, quint32(INT_MAX)));
    }

    bool accepts(std::string_view action) const
    {
        const Node *const n = node();
        return n && _view->_source && _view->_source->session().accepts(*n, action);
    }

    QVariant number(std::optional<double> Node::*field) const
    {
        const Node *const n = node();
        return n ? (n->*field).value_or(0.0) : 0.0;
    }

    struct Offered {
        QString name;
        std::string_view action; // one of the standard ones, or else
        quint16 customId = 0; // one of the program's own
    };

    /* Qt only passes on the name of an action. So a program's own action whose
     * label is taken, by another one or by a standard action, gets a number. */
    QList<Offered> offeredActions() const
    {
        QList<Offered> actions;
        const Node *const n = node();
        if (!n || n->disabled || !_view->_source) {
            return actions;
        }
        for (const auto &[action, name] : ::actionNames()) {
            if (accepts(action)) {
                actions << Offered{name, action};
            }
        }
        if (!_view->_source->session().numeric_actions()) {
            return actions;
        }
        for (const auto &[id, label] : n->custom_actions) {
            const QString wanted = QString::fromStdString(label);
            QString name = wanted;
            const auto taken = [&actions, &name] {
                return std::ranges::any_of(actions, [&name](const Offered &other) {
                    return other.name == name;
                });
            };
            for (int number = 2; taken(); ++number) {
                name = wanted + QLatin1Char(' ') + QString::number(number);
            }
            actions << Offered{name, {}, id};
        }
        return actions;
    }

    void setValue(const QString &value)
    {
        if (_view && _view->_source) {
            _view->_source->setValue(_id, value);
        }
    }

    void select(int start, int end)
    {
        if (_view && _view->_source) {
            const QString all = text(QAccessible::Value);
            _view->_source->setSelection(_id, {toCodePoints(all, start), toCodePoints(all, end)});
        }
    }

    SemanticTreeView *_view;
    const quint32 _id;
    const QAccessible::Role _role;
    bool _left = false;
    quint32 _leftParent = 0;

public:
    const QAccessible::Id accessibleId;
    Told told;
};

SemanticTreeView::SemanticTreeView(SemanticTree *tree, TerminalDisplay *display)
    : QObject(display)
    , _source(tree)
    , _display(display)
{
    // Programs can update far more often than anyone can listen, so the tree
    // is only read once per pass of the event loop.
    _refresh.setSingleShot(true);
    _refresh.setInterval(0);
    connect(&_refresh, &QTimer::timeout, this, &SemanticTreeView::refresh);
    connect(tree, &SemanticTree::treeChanged, this, &SemanticTreeView::queueRefresh);
    connect(tree, &SemanticTree::textReleased, display, &TerminalDisplay::reportHeldText);
    connect(
        tree,
        &SemanticTree::announced,
        this,
        [this](const QString &text, bool assertive) {
            // It's about what the program shows now.
            flush();
            announce(text, assertive);
        });

    _leftTimer.setSingleShot(true);
    _leftTimer.setInterval(1000);
    connect(&_leftTimer, &QTimer::timeout, this, &SemanticTreeView::letGo);
    _later.setSingleShot(true);
    connect(&_later, &QTimer::timeout, this, &SemanticTreeView::queueRefresh);
    _clock.start();

    QAccessible::installActivationObserver(this);
    tree->setWanted(QAccessible::isActive());
    queueRefresh();
}

SemanticTreeView::~SemanticTreeView()
{
    QAccessible::removeActivationObserver(this);
    letGo();
    const auto nodes = std::exchange(_nodes, {});
    for (auto *const node : nodes) {
        node->detach();
        QAccessible::deleteAccessibleInterface(node->accessibleId);
    }
}

void SemanticTreeView::accessibilityActiveChanged(bool active)
{
    if (_source) {
        _source->setWanted(active);
    }
}

QAccessibleInterface *SemanticTreeView::root() const
{
    return _tree ? interfaceFor(_tree->root) : nullptr;
}

QAccessibleInterface *SemanticTreeView::focus() const
{
    return _display->hasFocus() ? interfaceFor(_focus) : nullptr;
}

bool SemanticTreeView::replacesText() const
{
    return root() && !_tree->supplement;
}

bool SemanticTreeView::holdsText() const
{
    return _source && _source->holdsText();
}

void SemanticTreeView::flush()
{
    if (_refresh.isActive()) {
        _refresh.stop();
        refresh();
    }
}

void SemanticTreeView::focusChanged()
{
    if (root()) {
        _focus = 0;
        queueRefresh();
    }
}

// Looks again once something that was held back may be said
void SemanticTreeView::refreshIn(int milliseconds)
{
    if (!_later.isActive() || _later.remainingTime() > milliseconds) {
        _later.start(milliseconds);
    }
}

void SemanticTreeView::queueRefresh()
{
    if (!_refresh.isActive()) {
        _refresh.start();
    }
}

const Node *SemanticTreeView::node(quint32 id) const
{
    return _tree && _shown.contains(id) ? _tree->get(id) : nullptr;
}

SemanticNode *SemanticTreeView::interfaceFor(quint32 id) const
{
    return _nodes.value(id);
}

QList<quint32> SemanticTreeView::childrenOf(quint32 id) const
{
    QList<quint32> children;
    if (const Node *const n = node(id)) {
        // Items inside other items of a tree come after them, see refresh().
        std::vector<uint32_t> todo(n->children.rbegin(), n->children.rend());
        while (!todo.empty()) {
            const auto child = todo.back();
            todo.pop_back();
            if (_nodes.contains(child) && _parents.value(child) == id) {
                children << child;
            }
            const Node *const inner = node(child);
            if (inner && inner->role == "treeitem" && n->role != "treeitem") {
                todo.insert(todo.end(), inner->children.rbegin(), inner->children.rend());
            }
        }
    }
    return children;
}

// What assistive technologies call a node. Around everything is the program's
// own name (§11.1), so that it can't pass itself off as something else.
QString SemanticTreeView::nameOf(const Node &node) const
{
    const QString name = ownNameOf(node);
    if (node.id != _tree->root || _tree->name.empty()) {
        return name;
    }
    const QString program = QString::fromStdString(_tree->name);
    return name.isEmpty() || name == program ? program : program + u", "_s + name;
}

QString SemanticTreeView::ownNameOf(const Node &node) const
{
    if (node.label) {
        return string(node.label);
    }
    QString names;
    for (const auto id : node.labelled_by) {
        if (const Node *const other = _tree->get(id)) {
            append(names, string(other->label ? other->label : other->value), u" "_s);
        }
    }
    if (!names.isEmpty()) {
        return names;
    }
    return hasText(node) || node.num ? QString() : string(node.value);
}

// What the program says about a node, after what Qt has no other way to pass on
QString SemanticTreeView::descriptionOf(const Node &node) const
{
    QStringList parts;
    // AT-SPI has nowhere else for a value that's neither a number nor text one
    // can move through.
    if (node.role == "meter") {
        // It has no role that says what it is, and Orca reads no number of one
        // that has none.
        parts << i18nc("@info said by a screen reader, of a gauge such as that of a battery", "meter");
        parts << (node.value ? string(node.value) : node.num ? QLocale().toString(*node.num) : QString());
    } else if (!hasText(node) && !node.num && string(node.value) != ownNameOf(node)) {
        parts << string(node.value);
    }
    // Qt has no states for these. The words are Orca's.
    if (node.required) {
        parts << i18nc("@info said by a screen reader, of a field", "required");
    }
    if (node.invalid) {
        parts << i18nc("@info said by a screen reader, of a field", "invalid entry");
    }
    parts << (node.description ? string(node.description) : textOfAll(node.described_by));
    parts.removeAll(QString());
    return parts.join(u", "_s);
}

// What a node and everything shown below it says, with or without the live
// regions below it, which say what changes in them themselves
QString SemanticTreeView::textIn(quint32 id, bool skipLive) const
{
    QStringList parts;
    if (const Node *const n = node(id)) {
        parts << string(n->label) << string(n->value);
        for (const auto child : n->children) {
            const Node *const below = skipLive ? node(child) : nullptr;
            if (!below || below->liveness() == Live::Off) {
                parts << textIn(child, skipLive);
            }
        }
    }
    parts.removeAll(QString());
    return parts.join(u", "_s);
}

// What the nodes that describe another one say, with everything in them. Every
// node of a tree can be described by one that holds the whole tree, so this
// stops at a limit instead of reading all of it for each.
QString SemanticTreeView::textOfAll(const std::vector<uint32_t> &ids) const
{
    QString all;
    int left = MaxRelatedNodes;
    for (const auto id : ids) {
        auto separator = u" "_s;
        std::vector<uint32_t> todo{id};
        while (!todo.empty() && left > 0 && all.size() < MaxRelatedText) {
            const Node *const n = node(todo.back());
            todo.pop_back();
            --left;
            if (!n) {
                continue;
            }
            for (const auto &part : {string(n->label), string(n->value)}) {
                if (append(all, part, separator)) {
                    separator = u", "_s;
                }
            }
            todo.insert(todo.end(), n->children.rbegin(), n->children.rend());
        }
    }
    return all;
}

// The current item of a list counts as selected. Qt doesn't pass on active
// descendants to AT-SPI (as of 6.12), but it does pass on selections, and Orca
// follows those while the focus is on the field that filters the list.
bool SemanticTreeView::isSelected(quint32 id) const
{
    const Node *const n = node(id);
    if (!n) {
        return false;
    }
    const Node *const parent = node(_parents.value(id));
    return n->selected.value_or(false) || (id == _active && parent && holdsItems(*parent) && !parent->multiselectable);
}

std::pair<quint32, Osc508::Table> SemanticTreeView::tableOf(quint32 id) const
{
    const Node *const n = node(id);
    if (!n) {
        return {};
    }
    if (!Osc508::Table::is_table(n->role)) {
        id = Osc508::Table::around(*_tree, id, [this](uint32_t child) {
            return _parents.value(child);
        });
    }
    return {id, Osc508::Table(*_tree, id)};
}

// Whether a node is text that's scrolled out of view: it can be scrolled to, and
// nothing in it says where it is (§7.7)
bool SemanticTreeView::isScrolledOut(quint32 id) const
{
    const auto bounded = [&](const auto &self, quint32 id) -> bool {
        const Node *const n = node(id);
        return n && (n->bounds || std::any_of(n->children.begin(), n->children.end(), [&](quint32 child) {
                   return self(self, child);
               }));
    };
    const Node *const n = node(id);
    return n && std::find(n->actions.begin(), n->actions.end(), "scroll_into_view") != n->actions.end() && !bounded(bounded, id);
}

// Where a node is on the screen: at its bounds, or else where its children
// are, or else anywhere in the display
QRect SemanticTreeView::rectOf(quint32 id) const
{
    if (!_tree || !_display->screenWindow()) {
        return {};
    }
    // With the place of the whole display, Orca reads all of these as one long
    // line on the screen.
    if (isScrolledOut(id)) {
        return {};
    }
    const QRect content = _display->contentRect();
    const int width = _display->terminalFont()->fontWidth();
    const int height = _display->terminalFont()->fontHeight();
    const int top = _originLine - _display->screenWindow()->currentLine();
    const auto find = [&](const auto &self, quint32 id) -> std::optional<QRect> {
        const Node *const n = node(id);
        if (!n) {
            return std::nullopt;
        }
        if (n->bounds) {
            const auto [col, row, cols, rows] = *n->bounds;
            return QRect(content.left() + col * width, content.top() + (top + row) * height, cols * width, rows * height);
        }
        std::optional<QRect> all;
        for (const auto child : n->children) {
            if (const auto rect = self(self, child)) {
                all = all ? all->united(*rect) : *rect;
            }
        }
        return all;
    };
    const QRect rect = find(find, id).value_or(content) & content;
    return QRect(_display->mapToGlobal(rect.topLeft()), rect.size());
}

void SemanticTreeView::letGo()
{
    _leftTimer.stop();
    if (auto *const object = std::exchange(_left, nullptr)) {
        QAccessible::deleteAccessibleInterface(object->accessibleId);
    }
}

// Once there's something to scroll to, what a screen reader says about where
// it is matters.
void SemanticTreeView::followReader()
{
#if HAVE_DBUS
    const auto scrolls = [](const auto &entry) {
        const auto &actions = entry.second->actions;
        return std::find(actions.begin(), actions.end(), "scroll_into_view") != actions.end();
    };
    if (!_following && _tree && QAccessible::isActive() && std::any_of(_tree->nodes.begin(), _tree->nodes.end(), scrolls)) {
        _following = true;
        connect(ScreenReader::self(), &ScreenReader::movedTo, this, &SemanticTreeView::readerMovedTo);
    }
#endif
}

// Scrolls to a node once each time the screen reader gets to it, or it would
// pull back a user who scrolls on.
void SemanticTreeView::readerMovedTo(QAccessible::Id id)
{
    const auto at = std::find_if(_nodes.cbegin(), _nodes.cend(), [id](const SemanticNode *node) {
        return node->accessibleId == id;
    });
    const quint32 node = at == _nodes.cend() ? 0 : at.key();
    if (std::exchange(_readerAt, node) != node && node != 0 && _source) {
        _source->act(node, "scroll_into_view");
    }
}

void SemanticTreeView::refresh()
{
    const auto tree = _source ? _source->tree() : nullptr;

    // A tree that comes while the last one is kept is another program's. Its
    // nodes can have the same ids, and a screen reader wouldn't notice that a
    // new dialog has taken the place of the old one.
    if (tree && _ending && !_nodes.isEmpty()) {
        letGo();
        QList<SemanticNode *> below;
        for (auto it = _nodes.cbegin(); it != _nodes.cend(); ++it) {
            if (_nodes.contains(_parents.value(it.key()))) {
                below << it.value();
            } else {
                QAccessible::deleteAccessibleInterface(it.value()->accessibleId);
            }
        }
        for (auto *const object : std::as_const(below)) {
            object->detach();
            QAccessible::deleteAccessibleInterface(object->accessibleId);
        }
        _nodes.clear();
        _parents.clear();
        _levels.clear();
        _shown.clear();
        _focus = 0;
        _active = 0;
        _activeSaid.reset();
        _live.clear();
        _name = {};
    }

    const bool first = _nodes.isEmpty();

    // Programs take their tree away before they clear the screen, and Orca
    // would read what they had drawn. So the last tree stays for a moment.
    if (tree || first) {
        _ending = false;
    } else {
        if (!std::exchange(_ending, true)) {
            _end.setRemainingTime(300);
        }
        if (!_end.hasExpired()) {
            refreshIn(int(_end.remainingTime()) + 1);
            return;
        }
        _ending = false;
    }

    // The nodes that are shown: all that the root leads to
    std::set<quint32> shown;
    QHash<quint32, quint32> parents;
    std::vector<quint32> order;
    if (tree) {
        std::vector<quint32> todo{tree->root};
        while (!todo.empty()) {
            const Node &node = *tree->get(todo.back());
            todo.pop_back();
            for (const auto child : node.children) {
                parents[child] = node.id;
            }
            shown.insert(node.id);
            order.push_back(node.id);
            todo.insert(todo.end(), node.children.rbegin(), node.children.rend());
        }
    }

    // Items inside other items of a tree become children of the tree itself, as
    // in Qt's own trees. In AT-SPI they're table cells, and of a cell with
    // children Orca says what those are called and not its own name. The level
    // says how deep they are.
    const auto inside = parents;
    QHash<quint32, int> levels;
    bool nested = false;
    for (const auto id : order) {
        if (tree->get(id)->role != "treeitem") {
            continue;
        }
        const auto outer = inside.value(id);
        levels[id] = levels.value(outer) + 1;
        if (levels.contains(outer)) {
            parents[id] = parents.value(outer);
            nested = true;
        }
    }
    if (!nested) {
        levels.clear();
    }

    // Take away nodes that went, or whose parent or role changed, while the
    // rest is still as it was. Qt sends an event for each valid one it
    // deletes, and only the top of what goes needs one.
    std::set<quint32> gone;
    for (auto it = _nodes.cbegin(); it != _nodes.cend(); ++it) {
        const auto id = it.key();
        if (!shown.contains(id) || roleOf(*tree->get(id)) != it.value()->role() || parents.value(id) != _parents.value(id)) {
            gone.insert(id);
        }
    }

    // A screen reader compares where the focus was with where it is now, and
    // only says what's new around it. By the time it does, the node that had
    // the focus can be gone, such as an item that was filtered out or scrolled
    // away, and then it reads the window's title and everything else around the
    // new one again. So it stays for a moment, in what's left of where it was.
    if (_left && gone.contains(_left->leftParent())) {
        letGo();
    }
    if (!shown.empty() && gone.contains(_focus)) {
        letGo();
        auto parent = _parents.value(_focus);
        while (gone.contains(parent)) {
            parent = _parents.value(parent);
        }
        gone.erase(_focus);
        _left = _nodes.take(_focus);
        _left->leave(parent);
        _leftTimer.start();
    }

    QList<SemanticNode *> below;
    for (const auto id : gone) {
        auto *const object = _nodes.value(id);
        if (gone.contains(_parents.value(id))) {
            below << object;
        } else {
            QAccessible::deleteAccessibleInterface(object->accessibleId);
        }
    }
    for (auto *const object : std::as_const(below)) {
        object->detach();
        QAccessible::deleteAccessibleInterface(object->accessibleId);
    }
    for (const auto id : gone) {
        _nodes.remove(id);
    }

    const Node *const was = node(_focus);
    const auto wasChecked = was ? was->checked : std::nullopt;
    const auto wasExpanded = was ? was->expanded : std::nullopt;
    // Kept until the end, so that the old node is
    const auto wasTree = _tree;

    // Move to the new tree.
    _tree = tree;
    followReader();
    _shown = shown;
    _parents = parents;
    _levels = levels;
    const auto oldFocus = std::exchange(_focus, 0);
    _active = 0;
    if (shown.empty()) {
        _activeSaid.reset();
        _live.clear();
        _name = {};
        if (!first && _display->hasFocus()) {
            QAccessibleEvent event(_display, QAccessible::Focus);
            QAccessible::updateAccessibility(&event);
        }
        return;
    }

    // Bounds are relative to the program's region, if it has one (§7.5).
    if (const auto window = _display->screenWindow()) {
        const auto *const screen = window->screen();
        _originLine = screen->getHistLines() + (tree->region ? screen->getCursorY() - int(tree->region->cursor) : 0);
    }

    // The focus is the focused node, or the item that a list which keeps the
    // focus says is current (§7.10, §11.2).
    auto focus = tree->focus;
    const Node &focused = *tree->get(focus);
    if (focused.active && shown.contains(*focused.active)) {
        _active = *focused.active;
        if (!focused.is_text_field()) {
            focus = _active;
        }
    }
    _focus = focus;

    std::set<quint32> added;
    for (const auto id : order) {
        if (!_nodes.contains(id)) {
            _nodes[id] = new SemanticNode(this, id, roleOf(*tree->get(id)));
            added.insert(id);
        }
    }
    const auto send = [](SemanticNode *object, QAccessible::Event type) {
        QAccessibleEvent event(object, type);
        QAccessible::updateAccessibility(&event);
    };
    for (const auto id : added) {
        if (!added.contains(parents.value(id))) {
            send(_nodes.value(id), QAccessible::ObjectCreated);
        }
    }

    // Say what changed in the rest.
    std::vector<SemanticNode *> selected, unselected;
    for (const auto id : order) {
        auto *const object = _nodes.value(id);
        const auto old = std::exchange(object->told, object->now());
        const auto &now = object->told;
        if (now.selected != (!added.contains(id) && old.selected)) {
            (now.selected ? selected : unselected).push_back(object);
        }
        if (added.contains(id)) {
            continue;
        }
        if (now.name != old.name) {
            send(object, QAccessible::NameChanged);
        }
        if (now.description != old.description) {
            send(object, QAccessible::DescriptionChanged);
        }
        if (now.text != old.text) {
            // Only what's different, so that what the user types is echoed.
            const auto shorter = std::min(old.text.size(), now.text.size());
            qsizetype before = 0, after = 0;
            while (before < shorter && old.text.at(before) == now.text.at(before)) {
                ++before;
            }
            while (after < shorter - before && old.text.at(old.text.size() - 1 - after) == now.text.at(now.text.size() - 1 - after)) {
                ++after;
            }
            QAccessibleTextUpdateEvent event(object,
                                             int(before),
                                             old.text.mid(before, old.text.size() - before - after),
                                             now.text.mid(before, now.text.size() - before - after));
            event.setCursorPosition(now.caret);
            QAccessible::updateAccessibility(&event);
        }
        if (now.caret != old.caret) {
            QAccessibleTextCursorEvent event(object, now.caret);
            QAccessible::updateAccessibility(&event);
        }
        if (now.selectionStart != old.selectionStart || now.selectionEnd != old.selectionEnd) {
            QAccessibleTextSelectionEvent event(object, now.selectionStart, now.selectionEnd);
            QAccessible::updateAccessibility(&event);
        }
        if (now.num && now.num != old.num) {
            QAccessibleValueChangeEvent event(object, *now.num);
            QAccessible::updateAccessibility(&event);
        }
        // Qt passes on one state per event.
        if (now.checked != old.checked || now.mixed != old.mixed) {
            QAccessible::State state;
            state.checked = true;
            QAccessibleStateChangeEvent event(object, state);
            QAccessible::updateAccessibility(&event);
        }
        if (now.disabled != old.disabled) {
            QAccessible::State state;
            state.disabled = true;
            QAccessibleStateChangeEvent event(object, state);
            QAccessible::updateAccessibility(&event);
        }
        if (now.expanded != old.expanded) {
            QAccessible::State state;
            state.expanded = true;
            QAccessibleStateChangeEvent event(object, state);
            QAccessible::updateAccessibility(&event);
        }
    }

    // What's selected when a list appears isn't news.
    const auto isNews = [&](SemanticNode *object) {
        auto *const parent = object->parent();
        return std::ranges::none_of(added, [&](quint32 id) {
            return _nodes.value(id) == parent;
        });
    };
    for (auto *const object : unselected) {
        send(object, QAccessible::SelectionRemove);
    }
    for (auto *const object : selected) {
        if (isNews(object)) {
            send(object, QAccessible::SelectionAdd);
        }
    }

    if (_display->hasFocus() && (_focus != oldFocus || added.contains(_focus))) {
        send(_nodes.value(_focus), QAccessible::Focus);
    }

    // Before 6.12, Qt doesn't tell screen readers that something opened or
    // closed, so it's announced instead.
    if (QLibraryInfo::version() < QVersionNumber(6, 12) && _focus == oldFocus && !added.contains(_focus)) {
        const auto expanded = tree->get(_focus)->expanded;
        if (expanded && wasExpanded && expanded != wasExpanded) {
            announce(*expanded ? i18nc("@info said by a screen reader", "expanded") : i18nc("@info said by a screen reader", "collapsed"), false);
        }
    }

    if (was && _focus == oldFocus) {
        findMoved(*was, *tree->get(_focus));
    } else {
        _move = Osc508::Move::eNONE;
    }
    presentMove();
    presentName();

    // A current item that isn't in a list where it can count as selected
    // has to be announced instead.
    if (_active != 0 && _active != _focus && !isSelected(_active)) {
        const auto said = std::pair(_active, textIn(_active));
        if (_activeSaid != said && !said.second.isEmpty()) {
            announce(said.second, false);
        }
        _activeSaid = said;
    } else if (_active != 0 && _active != _focus) {
        auto *const object = _nodes.value(_active);
        const auto said = std::pair(_active, textIn(_active));
        // Nothing says what's selected in a list that has just appeared, such
        // as the first result when a search opens.
        const bool appeared = _focus != oldFocus && !isNews(object);
        const bool sentSelection = isNews(object) && std::ranges::find(selected, object) != selected.end();
        const bool renamed = _activeSaid && _activeSaid->first == _active && _activeSaid->second != said.second;
        if (appeared && !said.second.isEmpty()) {
            announce(said.second, false);
        } else if (renamed && !sentSelection) {
            // The selected item stays the same but says something else (§11.2).
            // Orca reads the new name itself if it's at the item, but not after
            // typing in the field. This takes it there. An announcement would
            // be heard twice when it's there already.
            send(object, QAccessible::SelectionAdd);
        }
        _activeSaid = said;
    } else {
        _activeSaid.reset();
    }

    // Ticking an item often changes a count too, and opening something a
    // status. Orca says those first, unless they come a little later.
    if (_focus == oldFocus && !added.contains(_focus) && (tree->get(_focus)->checked != wasChecked || tree->get(_focus)->expanded != wasExpanded)) {
        _quiet.setRemainingTime(150);
    }

    // Live regions. What's there when a program appears isn't news. When the
    // focus moves too, Orca has to read that first, but it says what's
    // assertive before anything else. What's polite waits its turn.
    const bool moved = oldFocus != 0 && _focus != oldFocus;
    QHash<quint32, LiveText> live;
    for (const auto id : order) {
        const auto liveness = tree->get(id)->liveness();
        if (liveness == Live::Off) {
            continue;
        }
        const auto old = _live.constFind(id);
        const bool known = old != _live.cend();
        const LiveText now{textIn(id, true), known ? old->time : 0};
        live[id] = now;
        const bool news = known ? old->text != now.text : !first;
        if (!news || now.text.isEmpty()) {
            continue;
        }
        // No more than a few times a second (§12.7), and then the latest
        const qint64 wait = std::max(now.time == 0 ? 0 : now.time + 500 - _clock.elapsed(), _quiet.remainingTime());
        if (liveness != Live::Assertive && wait > 0) {
            if (known) {
                live[id] = *old;
            } else {
                live.remove(id);
            }
            refreshIn(int(wait) + 1);
            continue;
        }
        live[id].time = _clock.elapsed();
        announce(now.text, liveness == Live::Assertive && !moved);
    }
    _live = live;
}

// When the focused node gets another name, the user has to hear it (§11.2).
// Orca says so by itself, unless the name is much like the one before or it's
// that of a combo box. If the description changed as well, which can have the
// value in it, Orca only says the name. It treats a description that changed
// by itself like a name.
void SemanticTreeView::presentName()
{
    const Node &node = *_tree->get(_focus);
    const QString text = nameOf(node);
    const QString description = descriptionOf(node);
    if (_name.id != _focus) {
        _name = {_focus, text, text, description, description};
        return;
    }
    const auto at = _clock.elapsed();
    const bool described = std::exchange(_name.description, description) != description;
    const bool renamed = _name.text != text;
    if (renamed) {
        _name.text = text;
        _name.nameDue = node.role == "combobox" || orcaSkips(_name.heard, text);
        if (!_name.nameDue) {
            _name.heard = text;
            _name.noticed = description;
            _name.descriptionDue |= described;
        } else if (described) {
            _name.descriptionDue = node.role == "combobox" || orcaSkips(_name.noticed, description);
        }
    } else if (described) {
        _name.descriptionDue = orcaSkips(_name.noticed, description);
    }
    if (renamed || described) {
        if (!_name.descriptionDue) {
            _name.noticed = description;
        }
        if (!_name.nameDue && !_name.descriptionDue) {
            _name.changed = 0;
            _name.said = at;
        } else if (_name.changed == 0) {
            _name.changed = at;
        }
    }
    if (_name.changed == 0) {
        return;
    }
    // A moment for it to settle. A name that keeps changing while the user does
    // nothing is only said now and then.
    const int gap = _keyTime > _name.said ? 500 : 5000;
    const auto due = std::max(_name.changed + 150, _name.said != 0 ? _name.said + gap : 0);
    if (at < due) {
        refreshIn(int(due - at));
        return;
    }
    QStringList parts;
    if (std::exchange(_name.nameDue, false)) {
        parts << text;
    }
    if (std::exchange(_name.descriptionDue, false)) {
        parts << description;
    }
    parts.removeAll(QString());
    _name.changed = 0;
    _name.said = at;
    if (!parts.isEmpty()) {
        announce(parts.join(u", "_s), false);
    }
}

void SemanticTreeView::keyPressed(int key, Qt::KeyboardModifiers modifiers)
{
    _keyTime = _clock.elapsed();
    _keyPending = true;
    switch (key) {
    // Orca reads the line or character that these move to. With Ctrl, it takes
    // some of them for something else.
    case Qt::Key_Up:
    case Qt::Key_Down:
    case Qt::Key_PageUp:
    case Qt::Key_PageDown:
        _keyUnknown = modifiers & Qt::ControlModifier;
        break;
    case Qt::Key_Left:
    case Qt::Key_Right:
    case Qt::Key_Home:
    case Qt::Key_End:
    // The caret can go back a character as this ends a mode.
    case Qt::Key_Escape:
        _keyUnknown = false;
        break;
    default:
        _keyUnknown = true;
        break;
    }
    if (!_keyUnknown) {
        _move = Osc508::Move::eNONE;
    }
    _keyEdits = key == Qt::Key_Return || key == Qt::Key_Enter || key == Qt::Key_Backspace || key == Qt::Key_Delete || key == Qt::Key_Tab
        || key == Qt::Key_Backtab;
}

// Orca reads the text at the caret after the arrow keys and their like, and
// says nothing after a letter, which it takes for typing. But in some programs
// letters move the caret, such as j and k.
void SemanticTreeView::findMoved(const Node &before, const Node &node)
{
    using Osc508::Move;
    if (!hasText(before) || !hasText(node) || !before.sel || !node.sel) {
        return;
    }
    if (before.sel->anchor == node.sel->anchor && before.sel->focus == node.sel->focus && before.value == node.value) {
        return;
    }
    const auto waiting = std::exchange(_move, Move::eNONE);

    // The first thing that a key does can take a while to get here over a slow
    // connection. What comes long after that is the program's doing.
    const auto at = _clock.elapsed();
    const int limit = std::exchange(_keyPending, false) ? 5000 : 1000;
    if (!_keyUnknown || at - _keyTime > limit) {
        return;
    }
    // Orca says what is selected by itself.
    if (!_display->hasFocus() || node.is_protected || node.sel->anchor != node.sel->focus) {
        return;
    }

    // A block cursor stands on the last character of what was selected.
    const auto oldCaret = before.sel->focus - (before.sel->focus > before.sel->anchor ? 1 : 0);
    const auto move = Osc508::find_move(codePoints(before.value), oldCaret, codePoints(node.value), node.sel->focus);
    // A new line at the bottom looks like scrolling.
    if (move == Move::eNONE || (move == Move::eSCROLLED && _keyEdits)) {
        return;
    }

    // The first move is said at once. When more follow quickly, such as while j
    // is held down, only the last one is, once the caret rests. Or a screen
    // reader would go on with all the lines in between, long after the key was
    // let go.
    _moveDue = waiting != Move::eNONE || at < _moved + 250 ? at + 150 : at;
    _moved = at;
    _move = std::max(move, waiting);
}

void SemanticTreeView::presentMove()
{
    using Osc508::Move;
    if (_move == Move::eNONE) {
        return;
    }
    const Node &node = *_tree->get(_focus);
    if (!_display->hasFocus() || !hasText(node) || !node.sel) {
        _move = Move::eNONE;
        return;
    }
    if (const auto wait = _moveDue - _clock.elapsed(); wait > 0) {
        refreshIn(int(wait));
        return;
    }
    const auto move = std::exchange(_move, Move::eNONE);
    int start = 0, end = 0;
    const QString text = _nodes.value(_focus)->textAtOffset(toUnits(string(node.value), node.sel->focus),
                                                            move == Move::eCHARACTER ? QAccessible::CharBoundary
                                                                : move == Move::eWORD ? QAccessible::WordBoundary
                                                                                      : QAccessible::LineBoundary,
                                                            &start,
                                                            &end);
    if (!text.trimmed().isEmpty()) {
        announce(text.trimmed(), false);
    } else if (move == Move::eCHARACTER && text == u" "_s) {
        announce(i18nc("@info said by a screen reader, of a character", "space"), false);
    } else {
        announce(i18nc("@info said by a screen reader, of a line", "blank"), false);
    }
}

// Only the terminal in use gets to speak. It speaks through the node with the
// focus, because Orca drops announcements from elsewhere.
void SemanticTreeView::announce(const QString &text, bool assertive)
{
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
    if (!_display->hasFocus()) {
        return;
    }
    auto *const from = focus();
    QAccessibleAnnouncementEvent event(from ? from : QAccessible::queryAccessibleInterface(_display), text);
    event.setPoliteness(assertive ? QAccessible::AnnouncementPoliteness::Assertive : QAccessible::AnnouncementPoliteness::Polite);
    QAccessible::updateAccessibility(&event);
#else
    Q_UNUSED(text)
    Q_UNUSED(assertive)
#endif
}

#include "moc_SemanticTreeView.cpp"
