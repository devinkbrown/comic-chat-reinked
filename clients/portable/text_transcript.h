// SPDX-License-Identifier: AGPL-3.0-or-later
// A text window: Status, a room's plain-text view or a private query. All of
// them draw alike, in the shared text themes (native/text_themes.h): the time,
// the nick and the message in columns, wrapped under the message, or the
// classic "[12:34] <@nick> text". Protected-room messages never reach this view.
#pragma once
#include "comic_canvas.h"
#include "native/text_themes.h"
#include <QClipboard>
#include <QFontDatabase>
#include <QFontMetricsF>
#include <QMouseEvent>
#include <cmath>
#include <QCheckBox>
#include <QDesktopServices>
#include <QFile>
#include <QFileDialog>
#include <QFontDialog>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMap>
#include <QMenu>
#include <QSaveFile>
#include <QScrollBar>
#include <QTextBlock>
#include <QTextBrowser>
#include <QTextCursor>
#include <QTextDocument>
#include <QToolButton>
#include <QVBoxLayout>
#include <functional>

class TextTranscript final : public QWidget {
public:
    enum class Kind { message, join, leave, quit, kick, nick, topic, info, mode, notice, error, motd };
    // The full nickname behind a name drawn in the text, for its menu.
    static constexpr int NickProperty = QTextFormat::UserProperty + 1;
    struct Entry {
        Kind kind{Kind::info};
        QString who, text, other;
        QDateTime time;
        QString id;
        classic_wire::Mode mode{classic_wire::Mode::say};
        comic_text::Formats formats;
        QString addressees;
        QString replyTo;                       // "who: words" of the message this one answers
        bool edited{};
        QMap<QString, QStringList> reactions;  // emoji -> people who reacted
        QString rank;                          // the status mark when it was said
    };
    static constexpr int maxEntries = 5000;
    // Sends typed characters to the composer, as the original text view did.
    std::function<void(QKeyEvent*)> forwardKey;
    std::function<void(const QString&)> notify;
    // Adds reply, reaction, edit and removal actions for one message.
    std::function<void(QMenu&, const Entry&)> messageMenu;
    // Names in the text: whether a word is someone here, their menu, and a
    // double click on them.
    std::function<bool(const QString&)> isPerson;
    std::function<void(QMenu&, const QString&)> personMenu;
    std::function<void(const QString&)> openPerson;

    explicit TextTranscript(QWidget* parent = nullptr) : QWidget(parent) {
        setObjectName("textTranscript");
        auto* layout = new QVBoxLayout(this);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setSpacing(0);
        auto* strip = new QWidget;
        strip->setObjectName("textTranscriptBar");
        auto* row = new QHBoxLayout(strip);
        row->setContentsMargins(10, 4, 10, 4);
        search = new QLineEdit;
        search->setObjectName("transcriptFind");
        search->setPlaceholderText(tr("Find in transcript"));
        search->setClearButtonEnabled(true);
        search->setMaximumWidth(260);
        auto button = [&](const QString& text, const QString& tip, auto slot) {
            auto* b = new QToolButton;
            b->setText(text);
            b->setToolTip(tip);
            b->setAutoRaise(true);
            connect(b, &QToolButton::clicked, this, slot);
            row->addWidget(b);
            return b;
        };
        row->addWidget(search);
        button(tr("Previous"), tr("Find previous (Shift+F3)"), [this] { find(true); });
        button(tr("Next"), tr("Find next (F3)"), [this] { find(false); });
        found = new QLabel;
        row->addWidget(found);
        row->addStretch();
        stamps = new QCheckBox(tr("Timestamps"));
        stamps->setObjectName("transcriptTimestamps");
        stamps->setChecked(true);
        row->addWidget(stamps);
        button(tr("Font…"), tr("Choose the transcript font"), [this] { chooseFont(); });
        button(tr("Save…"), tr("Save the transcript as text or HTML"), [this] { saveDialog(); });
        button(tr("Clear"), tr("Clear the transcript window"), [this] { clear(); });
        auto* closeBar = button(tr("Done"), tr("Hide this bar (Esc)"), [this] { findBar->hide(); view->setFocus(); });
        closeBar->setShortcut(QKeySequence(Qt::Key_Escape));
        findBar = strip;
        strip->hide();
        layout->addWidget(strip);

        view = new QTextBrowser;
        view->setObjectName("textTranscriptView");
        view->setOpenLinks(false);
        view->setFrameShape(QFrame::NoFrame);
        view->setUndoRedoEnabled(false);
        view->setContextMenuPolicy(Qt::CustomContextMenu);
        view->installEventFilter(this);
        view->viewport()->installEventFilter(this);
        textFont = QFontDatabase::systemFont(QFontDatabase::FixedFont);
        // Some platforms answer with an alias that names no font.
        textFont.setFamilies({textFont.family(), "Menlo", "Consolas", "DejaVu Sans Mono", "Courier New"});
        textFont.setStyleHint(QFont::TypeWriter);
        textFont.setPointSizeF(12.5);
        theme = &comic_native::kTextThemes[0];
        layout->addWidget(view, 1);

        connect(view, &QTextBrowser::anchorClicked, this, [](const QUrl& target) {
            if (target.isValid() && (target.scheme() == "https" || target.scheme() == "http" ||
                                     target.scheme() == "mailto" || target.scheme() == "ftp"))
                QDesktopServices::openUrl(target);
        });
        connect(view, &QWidget::customContextMenuRequested, this, &TextTranscript::contextMenu);
        connect(search, &QLineEdit::returnPressed, this, [this] { find(QGuiApplication::keyboardModifiers() & Qt::ShiftModifier); });
        connect(search, &QLineEdit::textChanged, this, [this] { countMatches(); });
        connect(stamps, &QCheckBox::toggled, this, [this] { rebuild(); });
        auto* findKey = new QAction(this);
        findKey->setShortcut(QKeySequence::Find);
        findKey->setShortcutContext(Qt::WidgetWithChildrenShortcut);
        connect(findKey, &QAction::triggered, this, [this] { showFind(); });
        addAction(findKey);
        auto* nextKey = new QAction(this);
        nextKey->setShortcuts(QKeySequence::FindNext);
        nextKey->setShortcutContext(Qt::WidgetWithChildrenShortcut);
        connect(nextKey, &QAction::triggered, this, [this] { find(false); });
        addAction(nextKey);
        auto* previousKey = new QAction(this);
        previousKey->setShortcuts(QKeySequence::FindPrevious);
        previousKey->setShortcutContext(Qt::WidgetWithChildrenShortcut);
        connect(previousKey, &QAction::triggered, this, [this] { find(true); });
        addAction(previousKey);
        applyColours();
    }

    // A new theme redraws every line.
    void setTheme(const comic_native::TextTheme& chosen) {
        theme = &chosen;
        applyColours();
        rebuild(false);
    }
    const comic_native::TextTheme& textTheme() const { return *theme; }

    // Starts a new room. The local nick is used to highlight mentions.
    void begin(const QString& channel, const QString& self) {
        entries.clear();
        local = self;
        room = channel;
        if (!channel.isEmpty()) entries.push_back({Kind::info, {}, tr("Now chatting in %1").arg(channel), {}, QDateTime::currentDateTime()});
        rebuild();
    }
    void setSelf(const QString& self) { local = self; }
    // Copies the strip's existing messages, for example the preview's sample conversation.
    void seed(const ComicCanvas& canvas) {
        for (qsizetype i = 0; i < canvas.messageCount(); ++i) entries.push_back(fromMessage(canvas.messageAt(i)));
        rebuild();
    }
    void append(const ComicMessage& message, const QString& rank = {}) {
        if (message.reaction) return; // pose-only lines are not text, as in the original
        auto entry = fromMessage(message);
        entry.rank = rank;
        add(std::move(entry));
    }
    void prepend(const QVector<ComicMessage>& page) {
        QVector<Entry> older;
        for (const auto& message : page) if (!message.reaction) older.push_back(fromMessage(message));
        if (older.isEmpty()) return;
        const int start = room.isEmpty() || entries.isEmpty() || entries.front().kind != Kind::info ? 0 : 1;
        entries.insert(start, older.size(), {});
        std::move(older.begin(), older.end(), entries.begin() + start);
        trim();
        rebuild(false);
    }
    void redact(const QString& id) {
        if (id.isEmpty()) return;
        if (entries.removeIf([&](const Entry& e) { return e.id == id; })) rebuild(false);
    }
    // Applies an edit the server confirmed. Only the author's own message changes.
    void edit(const ComicMessage& message) {
        auto* e = find(message.msgid);
        if (!e || e->kind != Kind::message || e->who.compare(message.who, Qt::CaseInsensitive) != 0) return;
        const auto fresh = fromMessage(message);
        e->text = fresh.text;
        e->formats = fresh.formats;
        e->mode = fresh.mode;
        e->edited = true;
        rebuild(false);
    }
    void setReply(const QString& id, const QString& parent) {
        auto* e = find(id);
        if (!e || parent.isEmpty() || parent == id) return;
        const auto* p = find(parent);
        e->replyTo = p ? quote(*p) : tr("an earlier message");
        rebuild(false);
    }
    // Returns true when the reaction changed what the message shows.
    bool react(const QString& id, const QString& who, const QString& emoji, bool add) {
        auto* e = find(id);
        if (!e || e->kind != Kind::message || emoji.isEmpty() || who.isEmpty()) return false;
        auto names = e->reactions.value(emoji);
        const bool had = names.contains(who, Qt::CaseInsensitive);
        if (add == had || (add && e->reactions.size() >= 24 && !e->reactions.contains(emoji))) return false;
        if (add) names.append(who);
        else names.removeIf([&](const QString& n) { return n.compare(who, Qt::CaseInsensitive) == 0; });
        if (names.isEmpty()) e->reactions.remove(emoji); else e->reactions.insert(emoji, names);
        rebuild(false);
        return true;
    }
    const Entry* entryFor(const QString& id) const { return const_cast<TextTranscript*>(this)->find(id); }
    QString quoteOf(const QString& id) const {
        const auto* e = entryFor(id);
        return e ? quote(*e) : QString{};
    }
    // The entry under a point in the transcript view's viewport, or -1.
    int entryAt(const QPoint& at) const {
        const int block = view->cursorForPosition(at).blockNumber();
        return block >= 0 && block < entries.size() ? block : -1;
    }
    // One event line, worded in full. who is a notice's sender.
    using QWidget::event;
    void event(Kind kind, QString text, const QString& who = {}, const QDateTime& when = {}) {
        if (text.isEmpty()) return;
        Entry entry{kind, who, {}, {}, when.isValid() ? when : QDateTime::currentDateTime()};
        entry.formats = comic_text::parse(text);
        entry.text = std::move(text);
        add(std::move(entry));
    }
    void clear() {
        entries.clear();
        rebuild();
    }
    // Adds a line once: a message already shown under the same id is skipped.
    void addEntry(Entry entry) {
        if (!entry.id.isEmpty() && find(entry.id)) return;
        add(std::move(entry));
    }

    int entryCount() const { return int(entries.size()); }
    const Entry& entryAt(int i) const { return entries.at(i); }
    QString plainText() const { return view->document()->toPlainText(); }
    QTextDocument* document() const { return view->document(); }
    QTextBrowser* browser() const { return view; }
    bool showingTimestamps() const { return stamps->isChecked(); }
    void setTimestamps(bool on) { stamps->setChecked(on); }
    void setTranscriptFont(const QFont& font) {
        textFont = font;
        view->setFont(textFont);
        rebuild(false);
    }
    QFont transcriptFont() const { return textFont; }
    void showFind() { findBar->show(); search->setFocus(); search->selectAll(); }
    // The name drawn or written at a point of the viewport, when it is a person.
    QString nameAt(const QPoint& at) const {
        QTextCursor cursor = view->cursorForPosition(at);
        const QTextBlock block = cursor.block();
        const int column = cursor.positionInBlock();
        for (const int offset : {1, 0}) {
            QTextCursor probe(cursor);
            if (column + offset > block.length() - 1 || column + offset < 1) continue;
            probe.setPosition(block.position() + column + offset);
            const QString nick = probe.charFormat().property(NickProperty).toString();
            if (!nick.isEmpty()) return nick;
        }
        const QString line = block.text();
        auto part = [](QChar c) { return c.isLetterOrNumber() || QStringLiteral("_-[]\\`^{}|").contains(c); };
        int from = std::min<int>(column, int(line.size())), to = from;
        while (from > 0 && part(line[from - 1])) --from;
        while (to < line.size() && part(line[to])) ++to;
        const QString word = line.mid(from, to - from);
        return !word.isEmpty() && isPerson && isPerson(word) ? word : QString{};
    }

    bool save(const QString& path) {
        QSaveFile file(path);
        if (!file.open(QIODevice::WriteOnly)) return false;
        const bool html = path.endsWith(".htm", Qt::CaseInsensitive) || path.endsWith(".html", Qt::CaseInsensitive);
        const QByteArray bytes = html ? view->document()->toHtml().toUtf8() : logText().toUtf8();
        return file.write(bytes) == bytes.size() && file.commit();
    }
    // Prints or writes a PDF of the transcript. Returns the page count, 0 on failure.
    // Paper is white, whatever the theme.
    int print(QPagedPaintDevice& device) const {
        QTextDocument copy;
        copy.setDefaultFont(textFont);
        copy.setDocumentMargin(0);
        const auto& paper = theme->classic ? *theme : comic_native::kTextThemes[0];
        QTextCursor cursor(&copy);
        for (int i = 0; i < entries.size(); ++i) render(cursor, entries[i], i == 0, paper);
        copy.print(&device);
        return copy.pageCount();
    }
    // "[12:34] <nick> text" lines, as saved to a file.
    QString logText() const {
        QString all;
        for (const auto& e : entries) {
            if (stamps->isChecked() && e.time.isValid()) all += e.time.toLocalTime().toString("[HH:mm] ");
            if (!e.replyTo.isEmpty()) all += QStringLiteral("(") + tr("Reply to %1").arg(e.replyTo) + QStringLiteral(") ");
            if (e.kind == Kind::message && e.mode == classic_wire::Mode::action) all += "* " + e.text;
            else if (e.kind == Kind::message) all += "<" + e.rank + e.who + "> " + e.text;
            else if (e.kind == Kind::notice) all += "-" + e.who + "- " + e.text;
            else all += (e.kind == Kind::motd ? QString{} : QStringLiteral("* ")) + e.text;
            if (e.edited) all += tr(" (edited)");
            all += '\n';
        }
        return all;
    }
    // Finds the next or previous match from the cursor. Wraps once.
    bool find(bool backward) {
        const QString needle = search->text();
        if (needle.isEmpty()) return false;
        const QTextDocument::FindFlags flags = backward ? QTextDocument::FindBackward : QTextDocument::FindFlags{};
        if (view->find(needle, flags)) return true;
        QTextCursor wrap(view->document());
        wrap.movePosition(backward ? QTextCursor::End : QTextCursor::Start);
        view->setTextCursor(wrap);
        const bool hit = view->find(needle, flags);
        if (!hit && notify) notify(tr("“%1” is not in the transcript").arg(needle));
        return hit;
    }
    void setSearch(const QString& text) { search->setText(text); }
    int matchCount() const { return matches; }

protected:
    bool eventFilter(QObject* watched, QEvent* e) override {
        if (view && watched == view->viewport() && e->type() == QEvent::MouseButtonDblClick) {
            auto* mouse = static_cast<QMouseEvent*>(e);
            const QString nick = mouse->button() == Qt::LeftButton ? nameAt(mouse->position().toPoint()) : QString{};
            if (!nick.isEmpty() && openPerson) { openPerson(nick); return true; }
        }
        if (watched == view && e->type() == QEvent::KeyPress) {
            auto* key = static_cast<QKeyEvent*>(e);
            const bool printable = !key->text().isEmpty() && key->text().front().isPrint() &&
                !(key->modifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier));
            if (printable && forwardKey) { forwardKey(key); return true; }
        }
        return QWidget::eventFilter(watched, e);
    }

private:
    QTextBrowser* view{};
    QLineEdit* search{};
    QLabel* found{};
    QCheckBox* stamps{};
    QWidget* findBar{};
    QFont textFont;
    const comic_native::TextTheme* theme{};
    QVector<Entry> entries;
    QString local, room;
    int matches{};

    Entry* find(const QString& id) {
        if (id.isEmpty()) return nullptr;
        for (auto it = entries.rbegin(); it != entries.rend(); ++it)
            if (it->id == id) return &*it;
        return nullptr;
    }
    static QString quote(const Entry& e) {
        QString words = e.text.simplified();
        if (words.size() > 60) words = words.left(57) + QStringLiteral("…");
        return e.who.isEmpty() ? words : e.who + ": " + words;
    }
    static Entry fromMessage(const ComicMessage& m) {
        Entry e{Kind::message, m.who, m.text, {}, m.timestamp, m.msgid, m.mode, m.formats};
        if (m.display) e.addressees = QString::fromStdString(m.display->addressees);
        return e;
    }
    void add(Entry entry) {
        const auto* bar = view->verticalScrollBar();
        const bool follow = bar->value() >= bar->maximum() - 4;
        entries.push_back(std::move(entry));
        if (entries.size() > maxEntries) { trim(); rebuild(false); }
        else {
            QTextCursor cursor(view->document());
            cursor.movePosition(QTextCursor::End);
            render(cursor, entries.back(), entries.size() == 1, *theme);
        }
        if (follow) scrollToEnd();
        countMatches();
    }
    void trim() {
        if (entries.size() > maxEntries) entries.erase(entries.begin(), entries.begin() + (entries.size() - maxEntries));
    }
    void scrollToEnd() {
        auto* bar = view->verticalScrollBar();
        bar->setValue(bar->maximum());
    }
    void rebuild(bool toEnd = true) {
        auto* bar = view->verticalScrollBar();
        const bool follow = toEnd || bar->value() >= bar->maximum() - 4;
        const int from = bar->value();
        view->clear();
        view->document()->setDefaultFont(textFont);
        view->document()->setDocumentMargin(theme->classic ? 4 : 10);
        QTextCursor cursor(view->document());
        cursor.beginEditBlock();
        for (int i = 0; i < entries.size(); ++i) render(cursor, entries[i], i == 0, *theme);
        cursor.endEditBlock();
        if (follow) scrollToEnd(); else bar->setValue(from);
        countMatches();
    }
    static QColor rgb(unsigned colour) { return QColor::fromRgb(QRgb(colour)); }
    void applyColours() {
        view->setStyleSheet(QStringLiteral("QTextBrowser#textTranscriptView{background:%1;color:%2;}")
                                .arg(rgb(theme->background).name(), rgb(theme->text).name()));
        view->setFont(textFont);
        view->document()->setDefaultFont(textFont);
    }
    bool mentions(const Entry& e) const {
        if (local.isEmpty() || e.kind != Kind::message || e.who.compare(local, Qt::CaseInsensitive) == 0) return false;
        const QString part = QStringLiteral("[\\w\\-\\[\\]`^{}|]");
        const QRegularExpression word("(?<!" + part + ")" + QRegularExpression::escape(local) + "(?!" + part + ")",
                                      QRegularExpression::CaseInsensitiveOption);
        return word.match(e.text).hasMatch();
    }
    // The nick column: 14 characters, right-aligned.
    static constexpr int nickColumns = 14;
    // Spaces that fill exactly the given width, whatever the glyphs beside them.
    void pad(QTextCursor& cursor, qreal width) const {
        const QFontMetricsF metrics(textFont);
        const qreal space = metrics.horizontalAdvance(QLatin1Char(' '));
        if (width <= 0.01 || space <= 0) return;
        const int count = std::max(1, int(std::floor(width / space)));
        if (count > 1) cursor.insertText(QString(count - 1, QLatin1Char(' ')), QTextCharFormat{});
        QTextCharFormat last;
        last.setFontLetterSpacingType(QFont::AbsoluteSpacing);
        last.setFontLetterSpacing(width - count * space);
        cursor.insertText(QStringLiteral(" "), last);
    }
    static QTextCharFormat coloured(unsigned colour) {
        QTextCharFormat format;
        format.setForeground(rgb(colour));
        return format;
    }
    static QTextCharFormat named(QTextCharFormat format, const QString& nick) {
        format.setProperty(NickProperty, nick);
        return format;
    }
    void render(QTextCursor& cursor, const Entry& e, bool first, const comic_native::TextTheme& t) const {
        const bool classic = t.classic;
        const QFontMetricsF metrics(textFont);
        const qreal cell = metrics.horizontalAdvance(QLatin1Char('0'));
        const bool stamped = stamps->isChecked() && e.time.isValid();
        const QString stamp = !stamped ? QString{} : e.time.toLocalTime().toString(classic ? "[HH:mm] " : "HH:mm ");
        // Wrapped lines hang under the message column.
        const qreal stampWidth = stamps->isChecked() ? metrics.horizontalAdvance(classic ? QStringLiteral("[00:00] ")
                                                                                        : QStringLiteral("00:00 ")) : 0;
        const qreal column = nickColumns * cell;
        const qreal indent = classic ? stampWidth : stampWidth + column + 3 * cell;
        const bool mention = mentions(e);
        QTextBlockFormat block;
        block.setLeftMargin(indent);
        block.setTextIndent(-indent);
        block.setLineHeight(std::ceil(metrics.height() * 1.25), QTextBlockFormat::MinimumHeight);
        if (mention && !classic) block.setBackground(rgb(t.mentionBack));
        if (first) { cursor.setBlockFormat(block); cursor.setCharFormat(QTextCharFormat{}); }
        else cursor.insertBlock(block, QTextCharFormat{});
        if (!stamp.isEmpty()) cursor.insertText(stamp, coloured(t.muted));
        else if (!classic && stamps->isChecked()) pad(cursor, stampWidth);

        const bool message = e.kind == Kind::message, action = message && e.mode == classic_wire::Mode::action;
        const QTextCharFormat nick = coloured(comic_native::nickColour(t, e.who.toStdString()));
        QTextCharFormat event = coloured(e.kind == Kind::motd ? t.text : e.kind == Kind::notice ? t.notice
                                         : e.kind == Kind::error ? t.alert : t.event);
        if (classic) {
            switch (e.kind) {
            case Kind::join: event = coloured(t.join); break;
            case Kind::leave: case Kind::quit: event = coloured(t.leave); break;
            case Kind::info: event = coloured(t.accent); break;
            default: break;
            }
        }
        if (classic) {
            if (action) {
                cursor.insertText("* ", coloured(t.action));
            } else if (message) {
                const auto who = coloured(mention ? t.mention : t.text);
                cursor.insertText("<" + e.rank, who);
                cursor.insertText(e.who, named(who, e.who));
                cursor.insertText("> ", who);
            } else if (e.kind == Kind::notice) {
                cursor.insertText("-", event);
                cursor.insertText(e.who, named(event, e.who));
                cursor.insertText("- ", event);
            } else if (e.kind != Kind::motd) {
                cursor.insertText("* ", event);
            }
        } else {
            QString mark, before, shown, after;
            unsigned colour = t.muted;
            switch (e.kind) {
            case Kind::message:
                if (action) { mark = "*"; colour = t.action; }
                else { before = e.rank; shown = e.who; }
                break;
            case Kind::notice: before = "-"; shown = e.who; after = "-"; break;
            case Kind::join: mark = QString::fromUtf8("\u2192"); colour = t.join; break;
            case Kind::leave: case Kind::quit: mark = QString::fromUtf8("\u2190"); colour = t.leave; break;
            case Kind::kick: mark = QString::fromUtf8("\u2715"); colour = t.alert; break;
            case Kind::error: mark = "!"; colour = t.alert; break;
            case Kind::nick: case Kind::mode: case Kind::topic: mark = "--"; colour = t.accent; break;
            case Kind::info: mark = "--"; break;
            case Kind::motd: break;
            }
            // A long nick is cut short; its menu still has all of it.
            const int room = nickColumns - int(before.size() + after.size());
            if (shown.size() > room) shown = shown.left(room - 1) + QString::fromUtf8("\u2026");
            QTextCharFormat strong = e.kind == Kind::notice ? event : nick;
            QTextCharFormat faint = coloured(e.kind == Kind::notice ? t.notice : t.muted);
            const QString whole = mark + before + shown + after;
            pad(cursor, column + cell - metrics.horizontalAdvance(whole));
            if (!mark.isEmpty()) cursor.insertText(mark, coloured(colour));
            if (!before.isEmpty()) cursor.insertText(before, faint);
            if (!shown.isEmpty()) cursor.insertText(shown, named(strong, e.who));
            if (!after.isEmpty()) cursor.insertText(after, faint);
            cursor.insertText("  ", QTextCharFormat{});
        }

        if (!message) {
            body(cursor, e, event, t);
            return;
        }
        QTextCharFormat status = coloured(t.muted);
        status.setFontItalic(true);
        if (!e.replyTo.isEmpty()) {
            cursor.insertText(QString::fromUtf8("\u21aa ") + tr("Reply to %1").arg(e.replyTo), status);
            cursor.insertText(QString(QChar::LineSeparator), QTextCharFormat{});
        }
        const QTextCharFormat words = coloured(mention ? t.mention : action ? t.action : t.text);
        const int start = cursor.position();
        body(cursor, e, words, t);
        if (action && e.text.startsWith(e.who)) {
            // "Nick does something": the name keeps its colour and menu.
            QTextCursor range(cursor.document());
            range.setPosition(start);
            range.setPosition(start + int(e.who.size()), QTextCursor::KeepAnchor);
            range.mergeCharFormat(named(classic ? words : nick, e.who));
        }
        if (e.edited) cursor.insertText(tr(" (edited)"), status);
        for (auto it = e.reactions.cbegin(); it != e.reactions.cend(); ++it) {
            QTextCharFormat chip = coloured(t.muted);
            chip.setToolTip(it.value().join(", "));
            cursor.insertText(QStringLiteral("  %1 %2").arg(it.key()).arg(it.value().size()), chip);
        }
    }
    // Inserts styled text, applying the original control-code formatting and links.
    static void body(QTextCursor& cursor, const Entry& e, const QTextCharFormat& base, const comic_native::TextTheme& t) {
        const int start = cursor.position();
        QString words = e.text;
        words.replace('\n', QChar::LineSeparator);  // one block for each entry
        cursor.insertText(words, base);
        const int end = cursor.position();
        for (const auto& run : e.formats) {
            if (run.length <= 0 || run.start < 0 || start + run.start + run.length > end) continue;
            QTextCursor range(cursor.document());
            range.setPosition(start + run.start);
            range.setPosition(start + run.start + run.length, QTextCursor::KeepAnchor);
            auto format = run.format;
            if (!format.anchorHref().isEmpty()) {
                format.setAnchor(true);
                format.setFontUnderline(true);
                format.setForeground(rgb(t.link));
            }
            range.mergeCharFormat(format);
        }
        cursor.movePosition(QTextCursor::End);
        cursor.setCharFormat(QTextCharFormat{});
    }
    void countMatches() {
        const QString needle = search->text();
        matches = 0;
        if (!needle.isEmpty()) {
            QTextCursor at(view->document());
            while (matches < 9999) {
                at = view->document()->find(needle, at);
                if (at.isNull()) break;
                ++matches;
            }
        }
        found->setText(needle.isEmpty() ? QString{} : tr("%n match(es)", nullptr, matches));
    }
    void chooseFont() {
        bool ok = false;
        const auto chosen = QFontDialog::getFont(&ok, transcriptFont(), this, tr("Transcript font"));
        if (ok) setTranscriptFont(chosen);
    }
    void saveDialog() {
        const QString name = QFileDialog::getSaveFileName(this, tr("Save transcript"), {},
                                                          tr("Text files (*.txt);;Web pages (*.html *.htm)"));
        if (name.isEmpty()) return;
        const bool ok = save(name);
        if (notify) notify(ok ? tr("Saved the transcript to %1").arg(name) : tr("Could not save the transcript"));
    }
    void contextMenu(const QPoint& at) {
        QMenu menu(this);
        if (const QString nick = nameAt(at); !nick.isEmpty() && personMenu) {
            personMenu(menu, nick);
            if (!menu.isEmpty()) {
                menu.exec(view->viewport()->mapToGlobal(at));
                return;
            }
        }
        const int index = entryAt(at);
        if (messageMenu && index >= 0 && entries[index].kind == Kind::message && !entries[index].id.isEmpty()) {
            messageMenu(menu, entries[index]);
            if (!menu.isEmpty()) menu.addSeparator();
        }
        const QString link = view->anchorAt(at);
        if (!link.isEmpty())
            connect(menu.addAction(tr("Copy link address")), &QAction::triggered, this,
                    [link] { QGuiApplication::clipboard()->setText(link); });
        auto* copy = menu.addAction(tr("Copy"));
        copy->setEnabled(view->textCursor().hasSelection());
        connect(copy, &QAction::triggered, view, &QTextBrowser::copy);
        connect(menu.addAction(tr("Select all")), &QAction::triggered, view, &QTextBrowser::selectAll);
        menu.addSeparator();
        connect(menu.addAction(tr("Find…")), &QAction::triggered, this, [this] { showFind(); });
        auto* times = menu.addAction(tr("Timestamps"));
        times->setCheckable(true);
        times->setChecked(stamps->isChecked());
        connect(times, &QAction::toggled, stamps, &QCheckBox::setChecked);
        connect(menu.addAction(tr("Font…")), &QAction::triggered, this, [this] { chooseFont(); });
        connect(menu.addAction(tr("Save transcript…")), &QAction::triggered, this, [this] { saveDialog(); });
        connect(menu.addAction(tr("Clear window")), &QAction::triggered, this, [this] { clear(); });
        menu.exec(view->viewport()->mapToGlobal(at));
    }
};
