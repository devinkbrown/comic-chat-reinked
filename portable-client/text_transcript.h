// SPDX-License-Identifier: AGPL-3.0-or-later
// Plain-text view of the public room, the counterpart of the original
// client's View > Plain Text. It shows the same messages as the comic strip
// with their speech mode, formatting and links, plus joins, departures, nick
// and topic changes. Protected-room messages never reach this view.
#pragma once
#include "comic_canvas.h"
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
    enum class Kind { message, join, leave, quit, kick, nick, topic, info };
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
    };
    static constexpr int maxEntries = 5000;
    // Sends typed characters to the composer, as the original text view did.
    std::function<void(QKeyEvent*)> forwardKey;
    std::function<void(const QString&)> notify;
    // Adds reply, reaction, edit and removal actions for one message.
    std::function<void(QMenu&, const Entry&)> messageMenu;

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
        layout->addWidget(strip);

        view = new QTextBrowser;
        view->setObjectName("textTranscriptView");
        view->setOpenLinks(false);
        view->setFrameShape(QFrame::NoFrame);
        view->setUndoRedoEnabled(false);
        view->document()->setDocumentMargin(12);
        view->setContextMenuPolicy(Qt::CustomContextMenu);
        view->installEventFilter(this);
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
        connect(findKey, &QAction::triggered, this, [this] { search->setFocus(); search->selectAll(); });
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
    }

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
    void append(const ComicMessage& message) {
        if (message.reaction) return; // pose-only lines are not text, as in the original
        add(fromMessage(message));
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
    void event(Kind kind, const QString& who, const QString& text = {}, const QString& other = {}) {
        add({kind, who, text, other, QDateTime::currentDateTime()});
    }
    void clear() {
        entries.clear();
        rebuild();
    }
    void addEntry(Entry entry) { add(std::move(entry)); }

    int entryCount() const { return int(entries.size()); }
    const Entry& entryAt(int i) const { return entries.at(i); }
    QString plainText() const { return view->document()->toPlainText(); }
    QTextDocument* document() const { return view->document(); }
    QTextBrowser* browser() const { return view; }
    bool showingTimestamps() const { return stamps->isChecked(); }
    void setTimestamps(bool on) { stamps->setChecked(on); }
    void setTranscriptFont(const QFont& font) {
        view->document()->setDefaultFont(font);
        rebuild(false);
    }
    QFont transcriptFont() const { return view->document()->defaultFont(); }

    bool save(const QString& path) {
        QSaveFile file(path);
        if (!file.open(QIODevice::WriteOnly)) return false;
        const bool html = path.endsWith(".htm", Qt::CaseInsensitive) || path.endsWith(".html", Qt::CaseInsensitive);
        const QByteArray bytes = html ? view->document()->toHtml().toUtf8() : view->document()->toPlainText().toUtf8();
        return file.write(bytes) == bytes.size() && file.commit();
    }
    // Prints or writes a PDF of the transcript. Returns the page count, 0 on failure.
    int print(QPagedPaintDevice& device) const {
        std::unique_ptr<QTextDocument> copy(view->document()->clone());
        copy->setDocumentMargin(0);
        copy->print(&device);
        return copy->pageCount();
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
            render(cursor, entries.back(), entries.size() == 1);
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
        QTextCursor cursor(view->document());
        cursor.beginEditBlock();
        for (int i = 0; i < entries.size(); ++i) render(cursor, entries[i], i == 0);
        cursor.endEditBlock();
        if (follow) scrollToEnd(); else bar->setValue(from);
        countMatches();
    }
    static QColor nickColor(const QString& who) {
        static const QColor palette[] = {QColor(0x1f5f8b), QColor(0x8b3a1f), QColor(0x2e7d32), QColor(0x6a1b9a),
                                         QColor(0x00796b), QColor(0xad1457), QColor(0x5d4037), QColor(0x283593)};
        return palette[qHash(who.toCaseFolded()) % (sizeof palette / sizeof *palette)];
    }
    bool mentions(const Entry& e) const {
        if (local.isEmpty() || e.kind != Kind::message || e.who.compare(local, Qt::CaseInsensitive) == 0) return false;
        const QRegularExpression word("(?<![\\w])" + QRegularExpression::escape(local) + "(?![\\w])",
                                      QRegularExpression::CaseInsensitiveOption);
        return word.match(e.text).hasMatch();
    }
    void render(QTextCursor& cursor, const Entry& e, bool first) const {
        QTextBlockFormat block;
        block.setTopMargin(1);
        block.setBottomMargin(1);
        if (mentions(e)) block.setBackground(QColor(0xfff4c2));
        if (first) cursor.setBlockFormat(block); else cursor.insertBlock(block);
        QTextCharFormat plain;
        if (stamps->isChecked() && e.time.isValid()) {
            QTextCharFormat stamp;
            stamp.setForeground(QColor(0x8a8378));
            cursor.insertText(e.time.toLocalTime().toString("[HH:mm] "), stamp);
        }
        QTextCharFormat status;
        status.setForeground(QColor(0x5f6f52));
        status.setFontItalic(true);
        QTextCharFormat name;
        name.setFontWeight(QFont::Bold);
        name.setForeground(nickColor(e.who));
        switch (e.kind) {
        case Kind::message: break;
        case Kind::join: cursor.insertText(tr("→ %1 has joined %2").arg(e.who, e.other), status); return;
        case Kind::leave:
            cursor.insertText(e.text.isEmpty() ? tr("← %1 has left %2").arg(e.who, e.other)
                                               : tr("← %1 has left %2 (%3)").arg(e.who, e.other, e.text), status);
            return;
        case Kind::quit:
            cursor.insertText(e.text.isEmpty() ? tr("← %1 has quit").arg(e.who) : tr("← %1 has quit (%2)").arg(e.who, e.text), status);
            return;
        case Kind::kick:
            cursor.insertText(e.text.isEmpty() ? tr("← %1 was removed by %2").arg(e.other, e.who)
                                               : tr("← %1 was removed by %2 (%3)").arg(e.other, e.who, e.text), status);
            return;
        case Kind::nick: cursor.insertText(tr("%1 is now known as %2").arg(e.who, e.other), status); return;
        case Kind::topic:
            cursor.insertText(e.who.isEmpty() ? tr("Topic: ") : tr("%1 set the topic: ").arg(e.who), status);
            body(cursor, e, plain);
            return;
        case Kind::info: cursor.insertText(e.text, status); return;
        }
        if (!e.replyTo.isEmpty()) {
            cursor.insertText(QStringLiteral("↪ ") + tr("Reply to %1").arg(e.replyTo), status);
            cursor.insertText(QString(QChar::LineSeparator), plain);
        }
        messageBody(cursor, e, name, status);
        if (e.edited) cursor.insertText(tr(" (edited)"), status);
        for (auto it = e.reactions.cbegin(); it != e.reactions.cend(); ++it) {
            QTextCharFormat chip = status;
            chip.setFontItalic(false);
            chip.setToolTip(it.value().join(", "));
            cursor.insertText(QStringLiteral("  %1 %2").arg(it.key()).arg(it.value().size()), chip);
        }
    }
    void messageBody(QTextCursor& cursor, const Entry& e, const QTextCharFormat& name, const QTextCharFormat& status) const {
        QTextCharFormat text;
        switch (e.mode) {
        case classic_wire::Mode::action: {
            QTextCharFormat act = name;
            act.setFontWeight(QFont::Normal);
            act.setFontItalic(true);
            cursor.insertText("* ", act);
            text.setFontItalic(true);
            text.setForeground(nickColor(e.who));
            body(cursor, e, text);
            return;
        }
        case classic_wire::Mode::think:
            cursor.insertText(e.who, name);
            cursor.insertText(tr(" thinks: "), status);
            text.setFontItalic(true);
            cursor.insertText("( ", text);
            body(cursor, e, text);
            cursor.insertText(" )", text);
            return;
        case classic_wire::Mode::whisper:
            cursor.insertText(e.who, name);
            cursor.insertText(e.addressees.isEmpty() ? tr(" whispers: ") : tr(" whispers to %1: ").arg(e.addressees), status);
            text.setForeground(QColor(0x555555));
            body(cursor, e, text);
            return;
        case classic_wire::Mode::say:
        default:
            cursor.insertText(e.who, name);
            cursor.insertText(": ", name);
            body(cursor, e, text);
            return;
        }
    }
    // Inserts styled text, applying the original control-code formatting and links.
    static void body(QTextCursor& cursor, const Entry& e, const QTextCharFormat& base) {
        const int start = cursor.position();
        cursor.insertText(e.text, base);
        const int end = cursor.position();
        for (const auto& run : e.formats) {
            if (run.length <= 0 || run.start < 0 || start + run.start + run.length > end) continue;
            QTextCursor range(cursor.document());
            range.setPosition(start + run.start);
            range.setPosition(start + run.start + run.length, QTextCursor::KeepAnchor);
            auto format = run.format;
            if (!format.anchorHref().isEmpty()) { format.setAnchor(true); format.setFontUnderline(true); }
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
        connect(menu.addAction(tr("Find…")), &QAction::triggered, this, [this] { search->setFocus(); search->selectAll(); });
        connect(menu.addAction(tr("Save transcript…")), &QAction::triggered, this, [this] { saveDialog(); });
        connect(menu.addAction(tr("Clear window")), &QAction::triggered, this, [this] { clear(); });
        menu.exec(view->viewport()->mapToGlobal(at));
    }
};
