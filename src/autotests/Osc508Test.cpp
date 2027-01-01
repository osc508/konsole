/*
    SPDX-FileCopyrightText: 2026 Henry Catalini Smith <henry@catalinismith.se>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

// Runs the shared examples of https://github.com/osc508/spec (tests/), which
// are copied to data/osc508, and checks what the program is told.

#include <QAccessible>
#include <QTest>

#include <fstream>

#include <nlohmann/json.hpp>

#include "../Vt102Emulation.h"
#include "../osc508/SemanticTree.h"
#include "../osc508/Table.h"
#include "../terminalDisplay/TerminalDisplay.h"

using json = nlohmann::json;
using namespace Konsole;
using namespace Konsole::Osc508;

namespace
{
static json
to_json(Node const& n)
{
    auto j = json{{"id", n.id}, {"role", n.role}, {"children", n.children},
              {"labelled_by", n.labelled_by}, {"described_by", n.described_by},
              {"controls", n.controls}, {"actions", n.actions},
              {"busy", n.busy}, {"disabled", n.disabled},
              {"required", n.required}, {"invalid", n.invalid},
              {"protected", n.is_protected}, {"secret", n.is_protected}, {"multiline", n.multiline},
              {"multiselectable", n.multiselectable}, {"readonly", n.readonly}};
    auto const put = [&](char const* name, auto const& v) { if (v) j[name] = *v; };
    put("label", n.label); put("value", n.value); put("description", n.description);
    put("placeholder", n.placeholder); put("lang", n.lang);
    put("selected", n.selected); put("expanded", n.expanded); put("pressed", n.pressed);
    put("num", n.num); put("min", n.min); put("max", n.max); put("step", n.step);
    put("pos", n.pos); put("size", n.size); put("level", n.level);
    put("rows", n.rows); put("cols", n.cols); put("row", n.row); put("col", n.col);
    put("active", n.active); put("active_descendant", n.active); put("bounds", n.bounds);
    if (n.has_popup)
        j["has_popup"] = std::array{"menu", "listbox", "tree", "grid", "dialog"}[size_t(*n.has_popup)];
    if (n.orientation)
        j["orientation"] = *n.orientation == Orientation::Vertical ? "vertical" : "horizontal";
    if (n.checked)
        j["checked"] = *n.checked == Checked::Mixed ? json("mixed") : json(*n.checked == Checked::True);
    if (n.live)
        j["live"] = *n.live == Live::Off ? "off" : *n.live == Live::Polite ? "polite" : "assertive";
    if (n.sel)
        j["sel"] = j["selection"] = {{"anchor", n.sel->anchor}, {"focus", n.sel->focus}};
    for (auto const& [id, label] : n.custom_actions)
        j["custom_actions"].push_back({{"id", id}, {"label", label}});
    return j;
}

static json
to_json(Tree const& t)
{
    auto j = json{{"name", t.name}, {"seq", t.seq}, {"root", t.root}, {"focus", t.focus},
              {"presentation", t.supplement ? "supplement" : "replace"}};
    if (t.region)
        j["region"] = {{"rows", t.region->rows}, {"cursor", t.region->cursor}};
    for (auto const& [id, node] : t.nodes)
        j["nodes"][std::to_string(id)] = to_json(*node);
    return j;
}

/* Whether @got has what @want lists. Absent, false and empty are the same. */
static bool
matches(json const& want, json const& got)
{
    if (want.is_null())
        return got.is_null() || got == false || (got.is_array() && got.empty());
    if (want.is_object()) {
        if (!got.is_object())
            return false;
        for (auto const& [key, v] : want.items())
            if (!matches(v, got.contains(key) ? got[key] : json{}))
                return false;
        return true;
    }
    if (want.is_array()) {
        if (!got.is_array() || want.size() != got.size())
            return want.empty() && got.is_null();
        for (auto i = size_t{0}; i < want.size(); ++i)
            if (!matches(want[i], got[i]))
                return false;
        return true;
    }
    if (want == false && got.is_null())
        return true;
    return want == got;
}

json examples(const char *name)
{
    std::ifstream file(QFINDTESTDATA(QStringLiteral("data/osc508/") + QString::fromLatin1(name)).toStdString());
    return json::parse(file);
}

class TestEmulation : public Vt102Emulation
{
public:
    TestEmulation()
    {
        reset();
        setCodec(Utf8Codec);
        semanticTree()->setKeySource([] {
            return std::optional{Key{{12345, 54321, 33333}}};
        });
    }
};

QByteArray osc(const char *params, const json &payload)
{
    return QByteArray("\033]508;") + params + ":k=12345.54321.33333;" + QByteArray::fromStdString(payload.dump()).toBase64() + "\033\\";
}
}

class Osc508Test : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void initTestCase()
    {
        QAccessible::setActive(true);
    }

    void cleanupTestCase()
    {
        QAccessible::setActive(false);
    }

    void updates_data()
    {
        QTest::addColumn<QByteArray>("example");
        for (const auto &c : examples("updates.json")) {
            QTest::newRow(c["name"].get<std::string>().c_str()) << QByteArray::fromStdString(c.dump());
        }
    }

    void updates()
    {
        QFETCH(QByteArray, example);
        const auto c = json::parse(example.toStdString());
        std::shared_ptr<const Tree> before;
        for (const auto &update : c.value("before", json::array())) {
            before = apply_update(before.get(), update.get<std::string>()).tree;
        }
        const auto r = apply_update(before.get(), c["update"].get<std::string>());
        QCOMPARE(QByteArray(r.result == Result::Applied ? "applied" : r.result == Result::Rejected ? "rejected" : "incomplete"),
                 QByteArray::fromStdString(c["result"].get<std::string>()));
        if (r.tree && c.contains("expect")) {
            QVERIFY(matches(c["expect"], to_json(*r.tree)));
        }
    }

    // Three fields have new names since draft 0.3.22, and the old ones still work.
    void names_data()
    {
        QTest::addColumn<QByteArray>("fields");
        QTest::addColumn<bool>("hidden");
        QTest::newRow("new names") << QByteArray(R"("active_descendant":7,"selection":{"anchor":1,"focus":2})") << false;
        QTest::newRow("old names") << QByteArray(R"("active":7,"sel":{"anchor":1,"focus":2})") << false;
        QTest::newRow("the new name wins") << QByteArray(R"("active_descendant":7,"active":8,"selection":{"anchor":1,"focus":2},"sel":{"anchor":0,"focus":0})") << false;
        QTest::newRow("secret") << QByteArray(R"("secret":true)") << true;
        QTest::newRow("secret with a mistake") << QByteArray(R"("secret":"no")") << true;
        QTest::newRow("secret but not protected") << QByteArray(R"("secret":true,"protected":false)") << true;
        QTest::newRow("protected but not secret") << QByteArray(R"("secret":false,"protected":true)") << true;
    }

    void names()
    {
        QFETCH(QByteArray, fields);
        QFETCH(bool, hidden);
        const auto r = apply_update(nullptr,
                                    R"({"full":true,"seq":1,"root":1,"focus":1,"name":"t","nodes":[{"id":1,"role":"combobox","value":"ab",)"
                                        + fields.toStdString() + "}]}");
        QVERIFY(r.tree);
        const auto &node = *r.tree->nodes.at(1);
        QCOMPARE(node.is_protected, hidden);
        QCOMPARE(node.value.has_value(), !hidden);
        if (!hidden) {
            QVERIFY(node.active && node.sel);
            QCOMPARE(*node.active, 7u);
            QCOMPARE(node.sel->anchor, 1u);
            QCOMPARE(node.sel->focus, 2u);
        }
    }

    // What assistive technologies get for a table: the same with and without
    // the program saying where each cell is
    void tables_data()
    {
        QTest::addColumn<bool>("placed");
        QTest::newRow("with places") << true;
        QTest::newRow("without places") << false;
    }

    void tables()
    {
        QFETCH(bool, placed);
        const auto cell = [&](int id, const char *role, const char *label, int row, int col) {
            json j{{"id", id}, {"role", role}, {"label", label}};
            if (placed) {
                j["row"] = row;
                j["col"] = col;
            }
            return j;
        };
        const json update{{"full", true}, {"seq", 1}, {"root", 1}, {"focus", 22}, {"name", "test"}, {"nodes", {
            {{"id", 1}, {"role", "grid"}, {"label", "People"}, {"rows", 9}, {"children", {10, 20, 30}}},
            {{"id", 10}, {"role", "row"}, {"children", {11, 12}}},
            cell(11, "columnheader", "Name", 0, 0), cell(12, "columnheader", "City", 0, 1),
            {{"id", 20}, {"role", "row"}, {"children", {21, 22}}},
            cell(21, "rowheader", "Ada Berg", 1, 0), cell(22, "gridcell", "Oslo", 1, 1),
            {{"id", 30}, {"role", "row"}, {"label", "Bo Dahl, Lund"}, {"selected", true}, {"children", {31, 32}}},
            cell(31, "rowheader", "Bo Dahl", 2, 0), cell(32, "gridcell", "Lund", 2, 1),
        }}};
        TestEmulation emulation;
        TerminalDisplay display(nullptr);
        display.setSemanticTree(emulation.semanticTree());
        const QByteArray bytes = "\033[?2508h" + osc("t=update:f=1", update);
        emulation.receiveData(bytes.constData(), int(bytes.size()));
        QCoreApplication::processEvents();

        const auto names = [](const QList<QAccessibleInterface *> &cells) {
            QStringList list;
            for (const auto *const c : cells) {
                list << c->text(QAccessible::Name);
            }
            return list.join(QLatin1Char('|'));
        };
        QAccessibleInterface *const grid = QAccessible::queryAccessibleInterface(&display)->child(0);
        QVERIFY(grid);
        QCOMPARE(grid->role(), QAccessible::Table);
        QAccessibleTableInterface *const table = grid->tableInterface();
        QVERIFY(table);
        QVERIFY(!grid->tableCellInterface());
        QCOMPARE(table->rowCount(), 9);
        QCOMPARE(table->columnCount(), 2);
        QCOMPARE(table->columnDescription(1), QStringLiteral("City"));
        QCOMPARE(table->rowDescription(2), QStringLiteral("Bo Dahl"));
        QCOMPARE(table->selectedRows(), QList<int>{2});
        QVERIFY(!table->cellAt(5, 1));
        QVERIFY(!table->cellAt(-1, 0));

        QAccessibleInterface *const lund = table->cellAt(2, 1);
        QVERIFY(lund);
        QCOMPARE(lund->text(QAccessible::Name), QStringLiteral("Lund"));
        QVERIFY(lund->tableCellInterface());
        QVERIFY(!lund->tableInterface());
        QCOMPARE(names(lund->tableCellInterface()->columnHeaderCells()), QStringLiteral("City"));
        QCOMPARE(names(lund->tableCellInterface()->rowHeaderCells()), QStringLiteral("Bo Dahl"));
        QCOMPARE(lund->tableCellInterface()->rowIndex(), 2);
        QCOMPARE(lund->tableCellInterface()->columnIndex(), 1);
        QCOMPARE(lund->tableCellInterface()->table(), grid);

        // A header isn't its own.
        auto *const rowHeader = table->cellAt(2, 0)->tableCellInterface();
        QCOMPARE(names(rowHeader->columnHeaderCells()), QStringLiteral("Name"));
        QVERIFY(rowHeader->rowHeaderCells().isEmpty());
        QVERIFY(table->cellAt(0, 1)->tableCellInterface()->columnHeaderCells().isEmpty());

        // Rows are as they were, with and without a name.
        QVERIFY(!grid->child(2)->tableCellInterface());
        QCOMPARE(grid->child(2)->role(), QAccessible::Row);
        QCOMPARE(grid->child(2)->text(QAccessible::Name), QStringLiteral("Bo Dahl, Lund"));
        QCOMPARE(grid->child(1)->text(QAccessible::Name), QString());
    }

    void states()
    {
        // What an element opens, and which ones can be partly checked
        const auto parsed = [](const std::string &fields) {
            const auto r = apply_update(nullptr, R"({"full":true,"seq":1,"root":1,"focus":1,"name":"t","nodes":[{"id":1,)" + fields + "}]}");
            return r.tree ? to_json(*r.tree->nodes.at(1)) : json{};
        };
        for (const std::string popup : {"menu", "listbox", "tree", "grid", "dialog"}) {
            QCOMPARE(parsed(R"("role":"button","has_popup":")" + popup + '"').value("has_popup", ""), popup);
        }
        for (const std::string wrong : {"true", "false", "null", R"("true")", R"("tooltip")", R"(["menu"])"}) {
            const auto node = parsed(R"("role":"button","has_popup":)" + wrong);
            QVERIFY(node.is_object() && !node.contains("has_popup"));
        }
        for (const std::string role : {"slider", "tablist", "toolbar", "menubar", "separator", "scrollbar", "listbox", "menu", "tree", "radiogroup"}) {
            for (const std::string orientation : {"horizontal", "vertical"}) {
                const auto node = parsed("\"role\":\"" + role + "\",\"orientation\":\"" + orientation + "\"");
                QCOMPARE(node.value("orientation", ""), orientation);
            }
        }
        for (const std::string wrong : {"true", "null", "\"undefined\"", "\"Vertical\"", "[\"vertical\"]"}) {
            const auto node = parsed("\"role\":\"slider\",\"orientation\":" + wrong);
            QVERIFY(node.is_object() && !node.contains("orientation"));
        }
        for (const std::string role : {"button", "group", "list", "tab", "progressbar"}) {
            const auto node = parsed("\"orientation\":\"vertical\",\"role\":\"" + role + "\"");
            QVERIFY(node.is_object() && !node.contains("orientation"));
        }
        for (const std::string role : {"radio", "menuitemradio", "switch"}) {
            QCOMPARE(parsed(R"("checked":"mixed","role":")" + role + '"')["checked"], json(false));
        }
        for (const std::string role : {"checkbox", "menuitemcheckbox", "option", "treeitem"}) {
            QCOMPARE(parsed(R"("checked":"mixed","role":")" + role + '"')["checked"], json("mixed"));
        }

        TestEmulation emulation;
        TerminalDisplay display(nullptr);
        display.setSemanticTree(emulation.semanticTree());
        const QByteArray bytes = "\033[?2508h" + osc("t=update:f=1", json::parse(R"({"full":true,"seq":1,"root":1,"focus":2,"name":"test","nodes":[
            {"id":1,"role":"group","children":[2,3]},{"id":2,"role":"button","label":"Sort","expanded":false,"has_popup":"menu"},
            {"id":3,"role":"button","label":"Save"}]})"));
        emulation.receiveData(bytes.constData(), int(bytes.size()));
        QCoreApplication::processEvents();
        QAccessibleInterface *const root = QAccessible::queryAccessibleInterface(&display)->child(0);
        QVERIFY(root);
        QVERIFY(root->child(0)->state().hasPopup);
        QVERIFY(!root->child(1)->state().hasPopup);
    }

    // What screen readers are told was typed or deleted
    void edits()
    {
        const auto expect = [](const std::u32string &before, const std::u32string &after, size_t caret, const Edit &want) {
            const auto got = find_edit(before, after, caret);
            QCOMPARE(got.start, want.start);
            QCOMPARE(got.removed, want.removed);
            QCOMPARE(got.inserted, want.inserted);
        };
        expect(U"", U"F", 1, {0, 0, 1});
        expect(U"Fix login redirect", U"Fix login rediret", 16, {16, 1, 0});
        expect(U"The session ended", U"The session ended\n", 18, {17, 0, 1});
        expect(U"one\ntwo", U"one\ntwo\n", 8, {7, 0, 1});
        expect(U"cafe\U0001F600!", U"cafe!", 4, {4, 1, 0});
        expect(U"css", U"login.css", 9, {0, 0, 6});
        expect(U"Fix it", U"", 0, {0, 6, 0});
        expect(U"vim", U"helix", 5, {0, 3, 5});
        expect(U"same", U"same", 2, {2, 0, 0});
        /* A change that isn't at the caret. */
        expect(U"abcdef", U"abXdef", 6, {2, 1, 1});
        expect(U"abcdef", U"abXdef", 0, {2, 1, 1});
        /* A caret past the end. */
        expect(U"ab", U"abc", 99, {2, 0, 1});

        /* Every place to type or delete in short texts of only a few letters. */
        for (auto n = 0; n < 3 * 3 * 3 * 3 * 3; ++n) {
            auto text = std::u32string{};
            for (auto i = 0, rest = n; i < 5; ++i, rest /= 3)
                text += U"ab\n"[rest % 3];
            for (auto at = size_t{0}; at < text.size(); ++at) {
                auto without = text;
                without.erase(at, 1);
                expect(text, without, at, {at, 1, 0});
                expect(without, text, at + 1, {at, 0, 1});
            }
        }
    }

    // What is said when a key that a screen reader doesn't know moves the caret
    void moves()
    {
        const auto expect = [](const std::u32string &before, size_t oldCaret, const std::u32string &after, size_t caret, Move want) {
            QCOMPARE(find_move(before, oldCaret, after, caret), want);
        };
        auto const text = std::u32string{U"use a;\nmod b;\n\nfn c() {}"};
        expect(text, 0, text, 0, Move::eNONE);
        expect(text, 0, text, 7, Move::eLINE);
        expect(text, 7, text, 0, Move::eLINE);
        expect(text, 6, text, 7, Move::eLINE);
        expect(text, 7, text, 14, Move::eLINE);
        expect(text, 14, text, 15, Move::eLINE);
        expect(text, 0, text, 1, Move::eCHARACTER);
        expect(text, 0, text, 4, Move::eWORD);
        /* Carets past the end */
        expect(text, 0, text, 99, Move::eLINE);
        expect(text, 99, text, text.size(), Move::eNONE);
        /* Characters, not bytes */
        expect(U"\U0001F600\u00e5b", 0, U"\U0001F600\u00e5b", 1, Move::eCHARACTER);
        expect(U"\u65e5\u672c\n\u8a9e", 1, U"\u65e5\u672c\n\u8a9e", 3, Move::eLINE);

        /* The window moved over the text. */
        expect(U"aaa\nbbb\nccc", 8, U"bbb\nccc\nddd", 8, Move::eSCROLLED);
        expect(U"bbb\nccc\nddd", 0, U"aaa\nbbb\nccc", 0, Move::eSCROLLED);
        expect(U"a\nb\nc\nd", 6, U"c\nd\ne\nf", 6, Move::eSCROLLED);
        /* Also if the last line ends too, as in Helix */
        expect(U"a\nb\nc\nd\n", 6, U"b\nc\nd\ne\n", 6, Move::eSCROLLED);
        expect(U"b\nc\nd\n\n", 0, U"a\nb\nc\nd\n", 0, Move::eSCROLLED);
        /* By a page, with two lines left */
        expect(U"a\nb\nc\nd\ne\nf", 0, U"e\nf\ng\nh\ni\nj", 0, Move::eSCROLLED);
        expect(U"e\nf\ng\nh\ni\nj", 0, U"a\nb\nc\nd\ne\nf", 0, Move::eSCROLLED);
        /* By a page or more, with next to nothing left */
        expect(U"a\nb\nc\nd\n\nf", 0, U"\nf\ng\nh\ni\nj", 0, Move::eSCROLLED);
        expect(U"a\nb\nc\n}\n", 0, U"d\n}\n\ne\nf\ng\nh\n", 0, Move::eSCROLLED);
        expect(U"a\nb\nc\nd", 6, U"d\ne\nf\ng", 6, Move::eNONE);
        /* Too short to tell */
        expect(U"a\nb", 0, U"c\nd", 0, Move::eNONE);
        expect(U"a\nb\nc", 0, U"", 0, Move::eNONE);

        /* Edits */
        expect(text, 0, U"X" + text, 1, Move::eNONE);
        expect(U"abc", 2, U"abd", 3, Move::eNONE);
        expect(U"a\n\n", 0, U"\n\nb", 0, Move::eNONE);
        expect(U"", 0, U"a", 1, Move::eNONE);
        /* Among lines that are alike */
        expect(U"foo\nfoo", 3, U"foox\nfoo", 4, Move::eNONE);
        expect(U"}\n}\n}", 0, U" }\n}\n}", 1, Move::eNONE);
        expect(U"x}\n}\n}", 1, U"}\n}\n}", 0, Move::eNONE);
        /* A line more or less in the middle */
        expect(U"a\nb\nc\nd", 2, U"a\nc\nd\ne", 2, Move::eNONE);
        expect(U"a\nb\nc", 1, U"a\n\nb\nc", 2, Move::eNONE);
        /* A line deleted near the top of a window, so that one comes up at the bottom */
        expect(U"a\nb\nc\nd\ne\nf\ng\nh", 2, U"a\nc\nd\ne\nf\ng\nh\ni", 2, Move::eNONE);

        /* Too many lines to look through */
        auto many = std::u32string{};
        for (auto i = 0; i < 8000; ++i)
            many += U"a\n";
        expect(many + U"b", 0, U"b\n" + many, 0, Move::eNONE);
    }

    // The last of too many announcements at once is given a little later.
    void announcements()
    {
        Osc508::Session session;
        session.set_key_source([] {
            return Key{{1, 2, 3}};
        });
        session.enable(false, 0);
        const auto say = [&](const std::string &text, const char *priority, uint64_t now) {
            const auto message = json{{"text", text}, {"priority", priority}}.dump();
            const auto encoded = QByteArray::fromStdString(message).toBase64();
            session.sequence("t=announce:k=1.2.3;" + encoded.toStdString(), 100, now);
        };
        using Texts = std::vector<std::string>;
        const auto taken = [&] {
            Texts texts;
            for (const auto &announcement : session.take_announcements()) {
                texts.push_back(announcement.text);
            }
            return texts;
        };
        for (const auto text : {"1", "2", "3", "4"}) {
            say(text, "polite", 5000);
        }
        QCOMPARE(taken(), (Texts{"1", "2", "3", "4"}));
        say("5", "polite", 5100);
        say("disk full", "assertive", 5200);
        say("6", "polite", 5300);
        session.release_announcements(5999);
        QCOMPARE(taken(), Texts{});
        QCOMPARE(session.announcement_due(), std::optional<uint64_t>(6000));
        session.release_announcements(6000);
        QCOMPARE(taken(), (Texts{"disk full", "6"}));
        QVERIFY(!session.announcement_due());
    }

    // The program's name is around everything, and a value that has no other
    // place is in the description.
    void namesAndValues()
    {
        TestEmulation emulation;
        TerminalDisplay display(nullptr);
        display.setSemanticTree(emulation.semanticTree());
        const QByteArray bytes = "\033[?2508h" + osc("t=update:f=1", json::parse(R"({"full":true,"seq":1,"root":1,"focus":2,"name":"shop","nodes":[
            {"id":1,"role":"group","label":"Order","children":[2,3,4,5,6]},
            {"id":2,"role":"combobox","label":"Size","value":"M","readonly":true,"description":"Fits"},
            {"id":3,"role":"textbox","label":"Email","value":"a@b","required":true,"invalid":true},
            {"id":4,"role":"meter","label":"Memory","num":45,"value":"45 percent"},
            {"id":5,"role":"slider","label":"Volume","num":3,"value":"Low"},
            {"id":6,"role":"combobox","label":"Colour","value":"Red","description":"For the walls"}]})"));
        emulation.receiveData(bytes.constData(), int(bytes.size()));
        QCoreApplication::processEvents();
        QAccessibleInterface *const root = QAccessible::queryAccessibleInterface(&display)->child(0);
        QVERIFY(root);
        QCOMPARE(root->text(QAccessible::Name), QStringLiteral("shop, Order"));
        const auto description = [&](int index) {
            return root->child(index)->text(QAccessible::Description);
        };
        QCOMPARE(root->child(0)->text(QAccessible::Name), QStringLiteral("Size"));
        QCOMPARE(description(0), QStringLiteral("M, Fits"));
        QCOMPARE(description(1), QStringLiteral("required, invalid entry"));
        QCOMPARE(description(2), QStringLiteral("meter, 45 percent"));
        QVERIFY(root->child(2)->role() != QAccessible::ProgressBar);
        QCOMPARE(description(3), QString());
        QCOMPARE(description(4), QStringLiteral("Red, For the walls"));
    }

    void nestedItems()
    {
        TestEmulation emulation;
        TerminalDisplay display(nullptr);
        display.setSemanticTree(emulation.semanticTree());
        const QByteArray bytes = "\033[?2508h" + osc("t=update:f=1", json::parse(R"({"full":true,"seq":1,"root":1,"focus":3,"name":"test","nodes":[
            {"id":1,"role":"group","children":[2,10]},
            {"id":2,"role":"tree","label":"Files","children":[3,8]},
            {"id":3,"role":"treeitem","label":"src","expanded":true,"children":[4,7]},
            {"id":4,"role":"treeitem","label":"components","expanded":true,"children":[5,6]},
            {"id":5,"role":"treeitem","label":"button.tsx"},{"id":6,"role":"button","label":"More"},
            {"id":7,"role":"treeitem","label":"app.ts"},{"id":8,"role":"treeitem","label":"tests","level":5},
            {"id":10,"role":"menubar","children":[11]},{"id":11,"role":"menuitem","label":"File","children":[12]},
            {"id":12,"role":"menu","children":[13]},{"id":13,"role":"menuitem","label":"Open"}]})"));
        emulation.receiveData(bytes.constData(), int(bytes.size()));
        QCoreApplication::processEvents();

        // The items of a tree are all its own, in the order that they're read.
        QAccessibleInterface *const root = QAccessible::queryAccessibleInterface(&display)->child(0);
        QVERIFY(root);
        QAccessibleInterface *const files = root->child(0);
        QCOMPARE(files->childCount(), 5);
        const QStringList names{QStringLiteral("src"), QStringLiteral("components"), QStringLiteral("button.tsx"), QStringLiteral("app.ts"), QStringLiteral("tests")};
        const QList<int> levels{1, 2, 3, 2, 5};
        for (int i = 0; i < 5; ++i) {
            QAccessibleInterface *const item = files->child(i);
            QCOMPARE(item->text(QAccessible::Name), names.at(i));
            QCOMPARE(item->parent(), files);
            QCOMPARE(files->indexOfChild(item), i);
            // What isn't an item stays inside.
            QCOMPARE(item->childCount(), i == 1 ? 1 : 0);
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
            QCOMPARE(item->attributesInterface()->attributeValue(QAccessible::Attribute::Level).toInt(), levels.at(i));
#endif
        }
        QCOMPARE(files->child(1)->child(0)->text(QAccessible::Name), QStringLiteral("More"));

        // Menus keep theirs.
        QAccessibleInterface *const file = root->child(1)->child(0);
        QCOMPARE(file->childCount(), 1);
        QCOMPARE(file->child(0)->child(0)->text(QAccessible::Name), QStringLiteral("Open"));
    }

    void unusualTables()
    {
        // Two header rows, one of them shorter, far above the rows that are
        // there, and a table in a cell
        const auto r = apply_update(nullptr, R"({"full":true,"seq":1,"root":1,"focus":1,"name":"t","nodes":[
            {"id":1,"role":"table","rows":50001,"children":[2,30]},{"id":2,"role":"rowgroup","children":[10,20]},
            {"id":10,"role":"row","children":[11,12]},{"id":11,"role":"columnheader"},{"id":12,"role":"columnheader"},
            {"id":20,"role":"row","children":[21]},{"id":21,"role":"columnheader"},
            {"id":30,"role":"row","row":900,"children":[31,32]},{"id":31,"role":"cell"},{"id":32,"role":"cell","children":[40]},
            {"id":40,"role":"table","children":[41]},{"id":41,"role":"row","children":[42]},{"id":42,"role":"cell"}]})");
        QVERIFY(r.tree);
        using Ids = std::vector<uint32_t>;
        const Osc508::Table table(*r.tree, 1);
        QCOMPARE(table.rows, 50001u);
        QCOMPARE(table.column_headers(31), (Ids{11, 21}));
        QCOMPARE(table.column_headers(32), Ids{12});
        QVERIFY(table.row_headers(32).empty());
        QCOMPARE(table.find(32)->row, 900u);
        QVERIFY(!table.find(42));
        const Osc508::Table inner(*r.tree, 40);
        QVERIFY(inner.find(42) && inner.column_headers().empty());
        const auto parent = [&](uint32_t id) {
            for (const auto &[parent, node] : r.tree->nodes) {
                if (std::find(node->children.begin(), node->children.end(), id) != node->children.end()) {
                    return parent;
                }
            }
            return 0u;
        };
        QCOMPARE(Osc508::Table::around(*r.tree, 42, parent), 40u);
        QCOMPARE(Osc508::Table::around(*r.tree, 32, parent), 1u);
        QCOMPARE(Osc508::Table::around(*r.tree, 30, parent), 0u);
    }

    void messages_data()
    {
        QTest::addColumn<QByteArray>("example");
        for (const auto &c : examples("messages.json")) {
            QTest::newRow(c["name"].get<std::string>().c_str()) << QByteArray::fromStdString(c.dump());
        }
    }

    void messages()
    {
        QFETCH(QByteArray, example);
        const auto c = json::parse(example.toStdString());
        TestEmulation emulation;
        quint64 now = 0;
        auto *const tree = emulation.semanticTree();
        tree->setClock([&] {
            return now;
        });
        auto announced = json::array();
        connect(tree, &SemanticTree::announced, this, [&](const QString &text, bool assertive) {
            announced.push_back({{"text", text.toStdString()}, {"priority", assertive ? "assertive" : "polite"}});
        });
        tree->setWanted(true);
        emulation.receiveData("\033[?2508h", 8);
        for (const auto &write : c["writes"]) {
            now += write["after"].get<quint64>();
            const auto bytes = write["bytes"].get<std::string>();
            emulation.receiveData(bytes.data(), int(bytes.size()));
        }
        QCOMPARE(tree->tree() ? json(tree->tree()->seq) : json(), c["expect"]["seq"]);
        QCOMPARE(announced, c["expect"]["announced"]);
    }

    void keys()
    {
        const auto one = Key::random();
        const auto other = Key::random();
        QVERIFY(one && other && one->parts != other->parts);
        QVERIFY(std::find(one->parts.begin(), one->parts.end(), 0) == one->parts.end());

        // Each session has a new one, also if the mode was already set.
        Osc508::Session session;
        session.enable(false, 0);
        const auto first = session.take_replies();
        session.enable(false, 0);
        QVERIFY(first != session.take_replies());
        session.set_key_source([] {
            return std::optional<Key>();
        });
        session.enable(false, 0);
        QVERIFY(!session.enabled());
    }

    void replies()
    {
        TestEmulation emulation;
        auto *const tree = emulation.semanticTree();
        QByteArray sent;
        // What "Copy Input To" copies to other sessions
        QByteArray copied;
        connect(&emulation, &Emulation::sendData, this, [&](const QByteArray &data) {
            sent += data;
            copied += data;
        });
        connect(&emulation, &Emulation::sendToProgram, this, [&](const QByteArray &data) {
            sent += data;
        });
        const auto feed = [&](const QByteArray &data) {
            sent.clear();
            emulation.receiveData(data.constData(), int(data.size()));
            return sent;
        };

        // Detection (§6.1) and enabling (§6.2)
        QCOMPARE(feed("\033[?2508$p\033[c"), "\033[?2508;2$y\033[?62;1;4c");
        feed("\033[?2509h");
        QCOMPARE(feed("\033[?2509$p"), "\033[?2509;2$y");
        QCOMPARE(feed("\033[?2508h"), "\033[?508;1;1;4;1024;10000;7;12345;54321;33333y");
        sent.clear();
        tree->setWanted(true);
        QCOMPARE(sent, "\033[?508;2y");

        // Actions (§9), only for programs that asked for them
        const json update{{"full", true}, {"seq", 1}, {"root", 1}, {"focus", 1}, {"name", "test"}, {"nodes", {
            {{"id", 1}, {"children", {2, 70000}}},
            {{"id", 2}, {"role", "textbox"}, {"value", ""}, {"actions", {"set_value", "set_selection"}}},
            {{"id", 70000}, {"role", "button"}, {"actions", {"click"}}, {"custom_actions", {{{"id", 3}, {"label", "Stage"}}}}},
        }}};
        // Text that is only printed doesn't have the session's key (§6.2).
        QCOMPARE(feed(osc("t=update:f=1", update).replace(":k=12345", ":k=12346")), "");
        QCOMPARE(feed(osc("t=update:f=1", update).replace(":k=12345.54321.33333", "")), "");
        QVERIFY(!tree->tree());
        feed(osc("t=update:f=1", update));
        QVERIFY(tree->tree());
        QVERIFY(!tree->act(70000, "click"));
        QVERIFY(!tree->setValue(2, QStringLiteral("a")));
        feed("\033[?2509;2510h");
        QVERIFY(!tree->act(70000, "focus"));
        QVERIFY(tree->act(70000, "click"));
        QCOMPARE(sent, "\033[?508;4;1;4464;1y");
        sent.clear();
        QVERIFY(tree->actCustom(70000, 3));
        QCOMPARE(sent, "\033[?508;4;1;4464;12;3y");
        sent.clear();
        QVERIFY(tree->setValue(2, QStringLiteral("cargo\033 t")));
        QCOMPARE(sent, "\033]508;t=action:node=2:do=set_value;" + QByteArray("{\"value\":\"cargo t\"}").toBase64() + "\033\\");

        // Nothing about the tree is for other sessions, where the same id can
        // be another button (§12.8).
        QCOMPARE(copied, "\033[?62;1;4c");

        // A soft reset ends the session without a word (§6.5).
        QCOMPARE(feed("\033[!p"), "");
        QVERIFY(!tree->tree());
        QCOMPARE(feed("\033[?2510$p"), "\033[?2510;2$y");
    }
};

QTEST_MAIN(Osc508Test)

#include "Osc508Test.moc"
