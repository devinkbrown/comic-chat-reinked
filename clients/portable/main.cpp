#include <QApplication>
#include "sysinfo.h"
#include "floodguard.h"
#include "scripting.h"
#include "qt_dialogs.h"
#include "portable_help.h"
#include <QDesktopServices>
#include <QSystemTrayIcon>
#include <QUrl>
#include <deque>
#include "version.h"
#include <QPointer>
#include <QDateTime>
#include <QStandardPaths>
#include <QCryptographicHash>
#include <QGuiApplication>
#include <QScreen>
#include <QWindow>
#include <QFont>
#include <QFontMetrics>
#include <QMainWindow>
#include <QPainter>
#include <QPainterPath>
#include <QSplitter>
#include <QActionGroup>
#include <QMenuBar>
#include <QSettings>
#include <QStyleHints>
#include <QStyleFactory>
#include <QTabBar>
#include <QTextBrowser>
#include <QToolTip>
#include <QHelpEvent>
#include <cmath>
#include <QListWidget>
#include <QTreeWidget>
#include <QTextEdit>
#include <QElapsedTimer>
#include <QHash>
#include <QMenu>
#include <functional>
#include <QMessageBox>
#include <optional>
#include "private_inbox.h"
#include <QPushButton>
#include <QToolBar>
#include <QToolButton>
#include <QStatusBar>
#include <QLabel>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QScrollArea>
#include <QScrollBar>
#include <QVector>
#include <QSet>
#include <QTimer>
#include <QStyle>
#include <QAction>
#include <QFileDialog>
#include <QFontDialog>
#include <QPdfWriter>
#include <QSaveFile>
#ifdef COMIC_CHAT_PRINT_DIALOG
#include <QPrintDialog>
#include <QPrinter>
#endif
#include <QFrame>
#include <QDialog>
#include <QFormLayout>
#include <QLineEdit>
#include <QSpinBox>
#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QInputDialog>
#include <QEvent>
#include <QKeyEvent>
#include <QTcpSocket>
#include "fast_connect.h"
#include <QCloseEvent>
#include <QFutureWatcher>
#include <QPromise>
#include <QThreadPool>
#include <memory>
#ifdef COMIC_CHAT_MULTIMEDIA
#include "onyx_call_dialog.h"
#include <QPointer>
#endif
#include "armor_session.h"
#include "device_review_dialog.h"
#include "protected_room.h"
#include "redaction_cache.h"
#include "classic_pose.h"
#include <QHostAddress>
#include <QStringList>
#include "ircv3.h"
#include <algorithm>
#include <cstddef>
#include <utility>
#include <string_view>

// Scrub buffers owned by the client as soon as the socket has copied them.
static void eraseBytes(QByteArray &bytes) {
    volatile char *p = bytes.data();
    for (qsizetype i = 0; i < bytes.size(); ++i) p[i] = 0;
    bytes.clear();
}

#include "comic_canvas.h"
#include "text_transcript.h"
#include <QActionGroup>
#include <QStackedWidget>
#include <QRegularExpression>
#include <QRandomGenerator>
#include <QStandardItemModel>
#include <QDir>
#include <QFile>

class ArmorHandshakePool final : public QThreadPool {
public:
    ArmorHandshakePool() {
        // ArmorTLS certificate verification uses more stack than musl's
        // default pthread allocation. Configure only the handshake workers.
        setStackSize(4 * 1024 * 1024);
    }
};

// The local character as the original shows it beside the comic.
class CharacterPreview final : public QWidget {
public:
    std::function<void(QPainter&, QRect)> paint;
    explicit CharacterPreview(QWidget* parent = nullptr) : QWidget(parent) {
        setObjectName("characterPreview");
        setMinimumSize(120, 150);
    }
protected:
    void paintEvent(QPaintEvent*) override {
        QPainter painter(this);
        painter.fillRect(rect(), palette().color(QPalette::Base));
        if (paint) paint(painter, rect().adjusted(10, 10, -10, -6));
    }
};

// The emotion wheel: eight expressions around a neutral centre. Clicking one
// sets the expression for what is said next; the centre clears it.
class EmotionWheel final : public QWidget {
public:
    std::function<void(int)> chosen;    // a comic_pose::Emotion, or -1 for neutral
    explicit EmotionWheel(QWidget* parent = nullptr) : QWidget(parent) {
        setObjectName("emotionWheel");
        setMinimumSize(140, 140);
        setMouseTracking(true);
    }
    int emotion() const { return current; }
    void setEmotion(int emotion) { current = emotion; update(); }
private:
    struct Face { int emotion; const char* glyph; const char* name; };
    static constexpr Face faces[8] = {
        {0, "glyphs/shout", "Shout"}, {1, "glyphs/laugh", "Laugh"}, {2, "glyphs/happy", "Happy"},
        {7, "glyphs/coy", "Coy"}, {10, "glyphs/bored", "Bored"}, {3, "glyphs/sad", "Sad"},
        {9, "glyphs/scared", "Scared"}, {8, "glyphs/angry", "Angry"},
    };
    int current = -1;
    QPointF centre() const { return QPointF(width() / 2.0, height() / 2.0); }
    qreal radius() const { return std::max(20.0, std::min(width(), height()) / 2.0 - 18); }
    QPointF position(int i) const {
        const qreal angle = (-90.0 + 45.0 * i) * 3.14159265358979 / 180.0;
        return centre() + QPointF(std::cos(angle), std::sin(angle)) * radius();
    }
    // Which face is at a point: 0..7, 8 for the centre, -1 for none.
    int hit(QPointF at) const {
        for (int i = 0; i < 8; ++i)
            if (QLineF(at, position(i)).length() <= 15) return i;
        return QLineF(at, centre()).length() <= 18 ? 8 : -1;
    }
protected:
    void paintEvent(QPaintEvent*) override {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.fillRect(rect(), palette().color(QPalette::Window));
        painter.setPen(QPen(palette().color(QPalette::Mid), 1));
        painter.setBrush(palette().color(QPalette::Base));
        painter.drawEllipse(centre(), radius() * 0.62, radius() * 0.62);
        auto face = [&](QPointF at, const char* glyph, bool selected) {
            if (selected) {
                painter.setPen(Qt::NoPen);
                painter.setBrush(palette().color(QPalette::Highlight));
                painter.drawEllipse(at, 15, 15);
            }
            ClassicArt::uiIcon(glyph).paint(&painter, QRect((at - QPointF(11, 11)).toPoint(), QSize(22, 22)));
        };
        for (int i = 0; i < 8; ++i) face(position(i), faces[i].glyph, faces[i].emotion == current);
        face(centre(), "glyphs/neutral", current < 0);
    }
    void mousePressEvent(QMouseEvent* event) override {
        const int at = hit(event->position());
        if (at < 0) return;
        current = at == 8 ? -1 : faces[at].emotion;
        update();
        if (chosen) chosen(current);
    }
    bool event(QEvent* e) override {
        if (e->type() == QEvent::ToolTip) {
            auto* help = static_cast<QHelpEvent*>(e);
            const int at = hit(help->pos());
            if (at < 0) QToolTip::hideText();
            else QToolTip::showText(help->globalPos(), at == 8 ? tr("Neutral") : tr(faces[at].name), this);
            return true;
        }
        return QWidget::event(e);
    }
};

// Help > About: the app and its version above, and below a rule the butterfly
// beside the release's dedication to the former MSN staff.
static QDialog* aboutDialog(QWidget* parent) {
    auto* dialog = new QDialog(parent);
    dialog->setWindowTitle(QCoreApplication::translate("About", "About %1").arg(COMIC_CHAT_PRODUCT));
    auto picture = [](const QString& name, int size) {
        auto* label = new QLabel;
        const qreal ratio = label->devicePixelRatioF();
        QPixmap pixmap = ClassicArt::uiIcon(name).pixmap(QSize(size, size), ratio);
        label->setPixmap(pixmap);
        label->setFixedSize(size, size);
        label->setAlignment(Qt::AlignCenter);
        return label;
    };

    auto* title = new QLabel(QString::fromUtf8(COMIC_CHAT_PRODUCT));
    QFont big = title->font();
    big.setPointSizeF(big.pointSizeF() * 1.6);
    big.setBold(true);
    title->setFont(big);
    auto* version = new QLabel(QCoreApplication::translate("About", "Version %1").arg(COMIC_CHAT_VERSION));
    auto* blurb = new QLabel(QCoreApplication::translate("About",
        "The comic-strip chat client, with the original comic art, remastered, "
        "for IRC and Onyx servers."));
    blurb->setWordWrap(true);
    auto* small = new QLabel(QCoreApplication::translate("About", "Free software under the MIT license. Built with Qt %1.")
                                 .arg(QString::fromLatin1(qVersion())));
    small->setWordWrap(true);
    small->setForegroundRole(QPalette::PlaceholderText);

    auto* heading = new QVBoxLayout;
    heading->setSpacing(4);
    heading->addWidget(title);
    heading->addWidget(version);
    heading->addSpacing(6);
    heading->addWidget(blurb);
    heading->addWidget(small);
    auto* top = new QHBoxLayout;
    top->setSpacing(16);
    top->addWidget(picture(QStringLiteral("comic-chat-app"), 72), 0, Qt::AlignTop);
    top->addLayout(heading, 1);

    auto* rule = new QFrame;
    rule->setFrameShape(QFrame::HLine);
    rule->setFrameShadow(QFrame::Sunken);

    auto* dedication = new QLabel(QCoreApplication::translate("About", COMIC_CHAT_DEDICATION));
    dedication->setWordWrap(true);
    QFont italic = dedication->font();
    italic.setItalic(true);
    italic.setPointSizeF(italic.pointSizeF() * 1.08);
    dedication->setFont(italic);
    auto* bottom = new QHBoxLayout;
    bottom->setSpacing(16);
    bottom->addWidget(picture(QStringLiteral("butterfly"), 72), 0, Qt::AlignVCenter);
    bottom->addWidget(dedication, 1, Qt::AlignVCenter);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok);
    QObject::connect(buttons, &QDialogButtonBox::accepted, dialog, &QDialog::accept);

    auto* layout = new QVBoxLayout(dialog);
    layout->setContentsMargins(22, 22, 22, 16);
    layout->setSpacing(14);
    layout->addLayout(top);
    layout->addWidget(rule);
    layout->addLayout(bottom);
    layout->addWidget(buttons);
    dialog->setFixedWidth(460);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    return dialog;
}

class ChatWindow final : public QMainWindow {
public:
#ifdef COMIC_CHAT_NO_MAIN
    friend struct ModerationFixture;
    friend bool roomToolsFlow(QApplication& app);  // tests/qt_irc_test.cpp
    friend bool multipleRoomsFlow(QApplication& app);  // tests/qt_irc_test.cpp
#endif
#ifdef COMIC_CHAT_GROUP_ACCEPTANCE
    friend class GroupWindow;
    // Schedules a real competing UI send during the loopback acceptance test.
    std::function<void()> beforeProtectedDelivery,afterDirectoryRequest;
    bool simulateMissedDelivery=false;
#endif
    explicit ChatWindow(QString backupLocation={},QString moderationDirectory={})
        : redactionCache(std::move(moderationDirectory)), backupLocation(std::move(backupLocation)) {
        setWindowTitle("Comic Chat — portable preview");
        QApplication::setWindowIcon(ClassicArt::uiIcon("comic-chat-app"));
        // Qt widget and screen geometry both use device-independent pixels.
        QScreen *screen = QGuiApplication::screenAt(QCursor::pos());
        if (!screen) screen = QGuiApplication::primaryScreen();
        const QRect available = screen ? screen->availableGeometry() : QRect(0, 0, 1180, 790);
        setMinimumSize(QSize(620, 440).boundedTo(available.size()));
        setGeometry(QStyle::alignedRect(Qt::LeftToRight, Qt::AlignCenter, preferredSize(available.size()), available));
        // The original's layout: room tabs over the comic or text view and the
        // say box; the members, your character and the emotion wheel beside it.
        auto *splitter = new QSplitter;
        splitter->setChildrenCollapsible(false);

        auto *center = new QWidget;
        auto *layout = new QVBoxLayout(center);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setSpacing(0);
        roomTabs = new QTabBar;
        roomTabs->setObjectName("roomTabs");
        roomTabs->setDocumentMode(true);
        roomTabs->setExpanding(false);
        roomTabs->setDrawBase(true);
        roomTabs->addTab(ClassicArt::uiIcon("icons/chatdoc"), tr("Status"));
        // Each room's tab closes it (leaves the room); the status tab stays.
        roomTabs->setTabsClosable(true);
        roomTabs->setTabButton(0, QTabBar::RightSide, nullptr);
        roomTabs->setTabButton(0, QTabBar::LeftSide, nullptr);
        connect(roomTabs, &QTabBar::tabCloseRequested, this, [this](int tab) { leaveRoom(tab - 1); });
        layout->addWidget(roomTabs);

        // Each room has its own comic strip and plain-text transcript, fed
        // by the same messages (makeRoomView). These show until a room opens.
        views = new QStackedWidget;
        lobby = makeRoomView();
        canvas = lobby.canvas;
        textView = lobby.text;
        transcriptScroll = lobby.scroll;
        // Each server's status window: what the server and the client report.
        statusLog = new QTextBrowser;
        statusLog->setObjectName("statusLog");
        statusLog->setOpenExternalLinks(true);
        statusLog->setFrameShape(QFrame::NoFrame);
        views->addWidget(statusLog);
        views->setCurrentWidget(statusLog);
        connect(roomTabs, &QTabBar::currentChanged, this, [this](int) { showCurrentTab(); });
        layout->addWidget(views, 1);

        auto *compose = new QWidget;
        auto *composeLayout = new QHBoxLayout(compose);
        composeLayout->setContentsMargins(4, 4, 4, 4);
        composeLayout->setSpacing(2);
        input = new QTextEdit; input->setObjectName("ircComposer");
        connect(input, &QTextEdit::textChanged, this, [this] {
            if (protectedDraft && input->document()->isEmpty() && roomPolicy.allows_message(currentChannel.toStdString())) {
                protectedDraft = false;
                input->document()->clearUndoRedoStacks();
            } else if (!input->document()->isEmpty() && registered && joined && roomPolicy.active()
                       && !roomPolicy.allows_message(currentChannel.toStdString())) {
                protectedDraft = true;
            }
            updateTyping();
        });
        input->setPlaceholderText(tr("Type here and press Enter to say it"));
        input->setFixedHeight(48);
        input->installEventFilter(this);
        sendButton = new QPushButton("Send");
        sendButton->setIcon(ClassicArt::uiIcon("glyphs/say"));
        sendButton->setToolTip(tr("Say (Enter)"));
        sendButton->setDefault(true);
        composeLayout->addWidget(input, 1);
        // Format buttons are added with the Format menu's actions.
        composeTools = new QHBoxLayout;
        composeTools->setSpacing(0);
        composeLayout->addLayout(composeTools);
        auto composeButton = [&](const char* glyph, const QString& tip, auto handler) {
            auto* button = new QToolButton;
            button->setIcon(ClassicArt::uiIcon(glyph));
            button->setToolTip(tip);
            button->setAutoRaise(true);
            button->setIconSize(QSize(20, 20));
            connect(button, &QToolButton::clicked, this, handler);
            composeLayout->addWidget(button);
            return button;
        };
        composeLayout->addWidget(sendButton);
        composeButton("glyphs/think", tr("Think"), [this] { sendAs(classic_wire::Mode::think); });
        composeButton("icons/whisper", tr("Whisper to the selected member"), [this] { whisperSelected(); });
        composeButton("glyphs/action", tr("Action: say what you do"), [this] {
            if (!input->toPlainText().trimmed().startsWith("/me ", Qt::CaseInsensitive)) {
                QTextCursor start(input->document());
                start.insertText("/me ");
            }
            sendMessage(transcriptScroll);
        });
        composeContext = new QLabel;
        composeContext->setObjectName("composeContext");
        composeContext->setContentsMargins(14, 4, 14, 0);
        composeContext->setStyleSheet("color: #5f6f52; font-style: italic;");
        composeContext->hide();
        layout->addWidget(composeContext);
        layout->addWidget(compose);
        connect(sendButton, &QPushButton::clicked, this, [this] { sendMessage(transcriptScroll); });
        splitter->addWidget(center);
        splitter->addWidget(makeMemberPane());
        splitter->setStretchFactor(0, 1);
        splitter->setStretchFactor(1, 0);
        splitter->setSizes({880, 260});
        setCentralWidget(splitter);
        createToolbar();
        typingLabel = new QLabel;
        typingLabel->setObjectName("typingIndicator");
        statusBar()->addPermanentWidget(typingLabel);
        membersLabel = new QLabel;
        membersLabel->setObjectName("memberCount");
        statusBar()->addPermanentWidget(membersLabel);
        connect(statusBar(), &QStatusBar::messageChanged, this, [this](const QString& text) {
            if (!text.isEmpty()) appendStatus(text);
        });
        applyScheme(QSettings().value("theme", 0).toInt());
        matchSettings(*canvas);
        updateTabs();
        connect(&typingTimer, &QTimer::timeout, this, [this] { refreshTyping(); });
        attachmentTimer.setSingleShot(true);
        connect(&attachmentTimer, &QTimer::timeout, this, [this] {
            failAuthentication(tr("Onyx session request timed out. Reconnect to retry."));
        });
        authTimer.setSingleShot(true);
        handshakeTimer.setSingleShot(true);
        handshakeTimer.setObjectName("armorHandshakeDeadline");
        connect(&handshakeTimer, &QTimer::timeout, this, [this] {
            if (socket && useTls && !secureReady) failAuthentication("ArmorTLS handshake timed out");
        });
        connect(&authTimer, &QTimer::timeout, this, [this] { failAuthentication("Account authentication timed out"); });
        reconnectTimer.setSingleShot(true);
        connect(&reconnectTimer, &QTimer::timeout, this, [this] { reconnect(); });
        statusBar()->showMessage("Disconnected · choose Connect to enter an IRC server");
        startScripts();
    }
    ~ChatWindow() override {
        scriptTimer.stop();
        if (scripts) scripts->stop();
        retireCall();
        eraseBytes(attachmentToken);
        eraseBytes(authSecret);
        if (!socket) return;
        QObject::disconnect(socket, nullptr, this, nullptr);
        socket->abort();
    }
private:
    QSize preferredSize(QSize available) const {
        return QSize(available.width() * 85 / 100, available.height() * 85 / 100)
            .expandedTo(minimumSize()).boundedTo(QSize(1180, 790));
    }

    QRect currentWorkArea;
    QSize requestedWorkAreaSize;

    void fitWorkArea(const QRect &area) {
        currentWorkArea = area;
        requestedWorkAreaSize = {};
        if (area.isEmpty() || !windowHandle()) return;
        const auto margins = windowHandle()->frameMargins();
        const QSize available = area.marginsRemoved(margins).size().expandedTo(QSize(1, 1));
        setMinimumSize(QSize(620, 440).boundedTo(available));
        if (isMaximized() || isFullScreen()) return;
        const QSize preferred = preferredSize(available);
        const QSize target(width() > available.width() ? preferred.width() : width(),
                           height() > available.height() ? preferred.height() : height());
        if (target != size()) {
            requestedWorkAreaSize = target;
            resize(target);
        }
    }

    void resizeEvent(QResizeEvent *event) override {
        QMainWindow::resizeEvent(event);
        if (requestedWorkAreaSize.isValid() && event->size() != requestedWorkAreaSize) {
            // Wayland may deliver an older compositor configure after the new
            // screen geometry. Recheck the resulting size after acknowledging it.
            requestedWorkAreaSize = {};
            QTimer::singleShot(0, this, [this] { fitWorkArea(currentWorkArea); });
        }
    }

    QMetaObject::Connection workAreaConnection;
    void watchScreen(QScreen *screen) {
        disconnect(workAreaConnection);
        if (!screen) return;
        workAreaConnection = connect(screen, &QScreen::availableGeometryChanged, this, &ChatWindow::fitWorkArea);
        fitWorkArea(screen->availableGeometry());
    }

    void showEvent(QShowEvent *event) override {
        QMainWindow::showEvent(event);
        if (auto *native = windowHandle()) {
            connect(native, &QWindow::screenChanged, this, &ChatWindow::watchScreen, Qt::UniqueConnection);
            watchScreen(native->screen());
        }
    }

    void closeEvent(QCloseEvent *event) override {
        if (!socket || socket->state() == QAbstractSocket::UnconnectedState) {
            QMainWindow::closeEvent(event);
            return;
        }
        event->ignore();
        closeRequested = true;
        reconnectTimer.stop();
        closeConnection();
    }
    QWidget *makeMemberPane() {
        auto *pane = new QSplitter(Qt::Vertical);
        pane->setObjectName("memberPane");
        pane->setChildrenCollapsible(false);
        memberList = new QListWidget;
        memberList->setObjectName("memberList");
        memberList->setIconSize(QSize(40, 40));
        memberList->setViewMode(QListView::IconMode);
        memberList->setResizeMode(QListView::Adjust);
        memberList->setMovement(QListView::Static);
        memberList->setGridSize(QSize(92, 70));
        memberList->setWordWrap(true);
        memberList->setTextElideMode(Qt::ElideRight);
        connect(memberList, &QListWidget::itemDoubleClicked, this, [this](QListWidgetItem*) { whisperSelected(); });
        memberList->setContextMenuPolicy(Qt::CustomContextMenu);
        connect(memberList, &QWidget::customContextMenuRequested, this, [this](const QPoint& at) {
            auto* item = memberList->itemAt(at);
            if (!item) return;
            memberList->setCurrentItem(item);
            QMenu menu(this);
            connect(menu.addAction(tr("&Whisper")), &QAction::triggered, this, [this] { whisperSelected(); });
            connect(menu.addAction(tr("Get &Profile")), &QAction::triggered, this, [this] { requestProfileSelected(); });
            menu.addSeparator();
            addMemberActions(menu, item->text());
            addScriptMenu(menu, "nicklist", {item->text().toStdString()});
            menu.exec(memberList->viewport()->mapToGlobal(at));
        });
        pane->addWidget(memberList);
        preview = new CharacterPreview;
        preview->paint = [this](QPainter& painter, QRect bounds) {
            canvas->drawCharacter(painter, bounds, canvas->localAvatarName(), wheel ? wheel->emotion() : -1);
        };
        pane->addWidget(preview);
        wheel = new EmotionWheel;
        wheel->setFixedHeight(170);
        wheel->chosen = [this](int) { preview->update(); };
        pane->addWidget(wheel);
        pane->setStretchFactor(0, 3);
        pane->setStretchFactor(1, 2);
        pane->setStretchFactor(2, 0);
        pane->setSizes({300, 220, 170});
        pane->setMinimumWidth(200);
        return pane;
    }
    void refreshMembers() {
        if (!memberList) return;
        const QString selected = memberList->currentItem() ? memberList->currentItem()->text() : QString{};
        memberList->clear();
        const auto members = joined ? canvas->members() : QStringList{};
        const qreal ratio = devicePixelRatioF();
        for (const auto& nick : members) {
            QPixmap icon(QSize(40, 40) * ratio);
            icon.setDevicePixelRatio(ratio);
            icon.fill(Qt::transparent);
            QPainter painter(&icon);
            canvas->drawMemberIcon(painter, nick, QRectF(0, 0, 40, 40));
            painter.end();
            auto* item = new QListWidgetItem(QIcon(icon), nick, memberList);
            item->setToolTip(nick); if (memberList->viewMode() == QListView::IconMode) item->setSizeHint(QSize(88, 66));
            if (nick == selected) memberList->setCurrentItem(item);
        }
        if (membersLabel) membersLabel->setText(members.isEmpty() ? QString{} : tr("%n member(s)", nullptr, int(members.size())));
        if (preview) preview->update();
    }
    void whisperSelected() {
        auto* item = memberList ? memberList->currentItem() : nullptr;
        if (auto* recipient = privateInbox->findChild<QLineEdit*>("ircPrivateRecipient"); recipient && item)
            recipient->setText(item->text());
        privateInbox->show();
        privateInbox->raise();
        if (auto* draft = privateInbox->findChild<QLineEdit*>("ircPrivateDraft")) {
            if (!input->toPlainText().trimmed().isEmpty() && draft->text().isEmpty()) {
                draft->setText(input->toPlainText().trimmed());
                input->clear();
            }
            draft->setFocus();
        }
    }
    // The status window collects what the status bar reports.
    void appendStatus(const QString& text) {
        if (!statusLog || text == lastStatus) return;
        lastStatus = text;
        statusLog->append(QStringLiteral("<span style='color:#888888'>%1</span>&nbsp; %2")
            .arg(QLocale().toString(QTime::currentTime(), QLocale::ShortFormat), text.toHtmlEscaped()));
    }
    QString networkLabel() const {
        if (!networkName.isEmpty()) return networkName;
        return serverName.isEmpty() ? tr("Status") : serverName;
    }
    // Room tabs: the server's status window, then one tab for each room
    // joined. The title reads "Network - room", as the original's does.
    void updateTabs() {
        if (!roomTabs) return;
        {
            const QSignalBlocker quiet(roomTabs);
            roomTabs->setTabText(0, networkLabel());
            for (int i = 0; i < pages.size(); ++i) {
                const int tab = i + 1;
                if (tab >= roomTabs->count()) roomTabs->addTab(ClassicArt::uiIcon("glyphs/rooms"), pages[i].name);
                roomTabs->setTabText(tab, pages[i].name);
                roomTabs->setTabToolTip(tab, pages[i].topic);
                // A room with news you have not seen stands out.
                roomTabs->setTabTextColor(tab, pages[i].unread ? palette().color(QPalette::Link) : QColor());
            }
            while (roomTabs->count() > pages.size() + 1) roomTabs->removeTab(roomTabs->count() - 1);
            if (activePage >= 0 && roomTabs->currentIndex() > 0) roomTabs->setCurrentIndex(activePage + 1);
        }
        const bool room = joined && !currentChannel.isEmpty();
        const QString network = networkLabel();
        setWindowTitle(room ? network + " - " + currentChannel
                            : serverName.isEmpty() ? QStringLiteral("Comic Chat") : network + " - " + tr("Status"));
        refreshMembers();
        showCurrentTab();
    }
    void showCurrentTab() {
        if (!views || !roomTabs) return;
        const int tab = roomTabs->currentIndex();
        if (tab <= 0 || tab > pages.size()) { views->setCurrentWidget(statusLog); return; }
        if (tab - 1 != activePage) { activateRoom(tab - 1); return; }
        views->setCurrentWidget(textModeOn ? static_cast<QWidget*>(textView) : transcriptScroll);
    }
    // A room's comic strip and plain-text transcript.
    struct RoomView {
        QString name, topic, announced;
        QScrollArea* scroll = nullptr;
        ComicCanvas* canvas = nullptr;
        TextTranscript* text = nullptr;
        QDateTime latest;
        comic_data::BackdropPairs backdrops;  // background rooms: one change per backdrop sent
        bool unread = false, historyAsked = false;
    };
    RoomView lobby;          // shown before the first room; the first room uses it
    QList<RoomView> pages;   // the rooms joined, in tab order after the status tab
    int activePage = -1;     // the room in front: canvas, textView and currentChannel are its
    RoomView makeRoomView() {
        RoomView view;
        view.scroll = new QScrollArea;
        view.scroll->setWidgetResizable(true);
        view.scroll->setFrameShape(QFrame::NoFrame);
        view.canvas = new ComicCanvas;
        view.scroll->setWidget(view.canvas);
        view.text = new TextTranscript;
        view.text->seed(*view.canvas);
        auto* comic = view.canvas;
        auto* text = view.text;
        comic->appended = [text](const ComicMessage& m) { text->append(m); };
        comic->prepended = [text](const QVector<ComicMessage>& page) { text->prepend(page); };
        comic->redacted = [text](const QString& id) { text->redact(id); };
        comic->edited = [text](const ComicMessage& m) { text->edit(m); };
        comic->castChanged = [this, comic] { if (comic == canvas) refreshMembers(); };
        text->messageMenu = [this](QMenu& menu, const TextTranscript::Entry& e) { messageMenu(menu, e); };
        text->notify = [this](const QString& line) { statusBar()->showMessage(line); };
        text->forwardKey = [this](QKeyEvent* key) {
            if (!input || !input->isEnabled()) return;
            input->setFocus();
            input->textCursor().insertText(key->text());
        };
        views->addWidget(view.scroll);
        views->addWidget(view.text);
        if (canvas) {
            matchSettings(*comic);
            comic->setComicFont(canvas->font());
        }
        return view;
    }
    // A room's canvas follows the View settings and your own backdrop.
    void matchSettings(ComicCanvas& comic) {
        QSettings settings;
        comic.setBubbleStyle(settings.value("bubbles", 0).toInt());
        comic.setPanelSize(settings.value("panelSize", 1).toInt());
        comic.setPanelColumns(settings.value("panelColumns", 0).toInt());
        if (backdropBox) comic.setBackdrop(backdropBox->currentText());
    }
    // Every room's canvas, the lobby's included.
    template <class Change> void forEachCanvas(Change change) {
        bool lobbyDone = false;
        for (auto& page : pages) {
            change(*page.canvas);
            if (page.canvas == lobby.canvas) lobbyDone = true;
        }
        if (!lobbyDone && lobby.canvas) change(*lobby.canvas);
    }
    int pageOf(const QString& room) const {
        for (int i = 0; i < pages.size(); ++i)
            if (pages[i].name.compare(room, Qt::CaseInsensitive) == 0 ||
                session.same(pages[i].name.toStdString(), room.toStdString())) return i;
        return -1;
    }
    RoomView* roomView(const QString& room) {
        const int at = pageOf(room);
        return at < 0 ? nullptr : &pages[at];
    }
    // A room joined in the background has news.
    void markUnread(int index) {
        if (index < 0 || index >= pages.size() || index == activePage || pages[index].unread) return;
        pages[index].unread = true;
        updateTabs();
    }
    // The room the server just put us in: a new tab, brought to the front.
    void openRoom(const QString& room) {
        const bool lobbyFree = std::none_of(pages.begin(), pages.end(), [this](const RoomView& p) { return p.canvas == lobby.canvas; });
        RoomView view = lobbyFree ? lobby : makeRoomView();
        view.name = room;
        view.topic.clear();
        view.announced.clear();
        view.latest = {};
        view.unread = view.historyAsked = false;
        view.canvas->beginChannel(nickName);
        view.text->begin(room, nickName);
        pages.append(view);
        activePage = -1;  // nothing to save: the room in front is about to change
        activateRoom(int(pages.size()) - 1);
    }
    // Brings a joined room to the front: what you type, the room tools, the
    // room's policy, history and calls then mean that room.
    void activateRoom(int index) {
        if (index < 0 || index >= pages.size()) return;
        if (index == activePage) { showCurrentTab(); return; }
        if (activePage >= 0 && activePage < pages.size()) {
            auto& old = pages[activePage];
            old.topic = roomTopic;
            old.latest = latestRoomTime;
            old.announced = announcedSelf;
            // A history request still on its way is dropped: ask again next time.
            if (history.pending()) old.historyAsked = false;
        }
        activePage = index;
        auto& page = pages[index];
        page.unread = false;
        canvas = page.canvas;
        textView = page.text;
        transcriptScroll = page.scroll;
        currentChannel = page.name;
        joined = true;
        session.focus(page.name.toStdString());
        roomTopic = page.topic;
        latestRoomTime = page.latest;
        pendingReadTime = {};
        announcedSelf = page.announced;
        // What belonged to the room before: calls, pacing, drafts, policy.
        retireCall();
        flood.reset(); pacedLines.clear(); paceTimer.stop();
        clearProtectedDraft();
        if (socket) socket->flush();
        roomPolicy.select(page.name.toStdString());
        if (protectedRoom) protectedRoom->select(page.name.toUtf8());
        clearPrivateTranscript();
        if (const auto reply = roomPolicy.query()) sendRaw(QString::fromStdString(*reply));
        backdropPairs.reset();
        showBackdropChoice();
        poseEchoes.clear();
        resetMessaging();
        historyTimer.stop();
        history.cancel();
        history.select(page.name.toStdString());
        if (!page.historyAsked) {
            page.historyAsked = true;
            requestHistory();
        }
        updateHistoryAction();
        if (roomPropertiesDialog) roomPropertiesDialog->close();
        {
            const QSignalBlocker quiet(roomTabs);
            roomTabs->setCurrentIndex(index + 1);
        }
        updateTabs();
        updateComposerReadiness();
    }
    // Leaves a room (Room > Leave, /part or its tab's close button).
    void leaveRoom(int index, const QString& reason = {}) {
        if (index < 0 || index >= pages.size() || !registered) return;
        const QString room = pages[index].name;
        if (sendRaw("PART " + room + (reason.isEmpty() ? QString{} : " :" + reason)))
            statusBar()->showMessage(tr("Leaving %1…").arg(room));
    }
    // Joins a room, or brings it to the front when you are already there.
    bool joinRoom(const QString& room, const QString& key = {}) {
        if (const int at = pageOf(room); at >= 0) { activateRoom(at); return true; }
        if (!sendRaw("JOIN " + room + (key.isEmpty() ? QString{} : " " + key))) return false;
        pendingChannel = room;
        statusBar()->showMessage(tr("Joining %1…").arg(room));
        return true;
    }
    // The server says we left a room: its tab goes, and another room (or
    // the status tab) comes to the front.
    void closeRoom(int index) {
        if (index < 0 || index >= pages.size()) return;
        const bool front = index == activePage;
        RoomView gone = pages.takeAt(index);
        if (activePage > index) --activePage;
        if (gone.canvas != lobby.canvas) {
            views->removeWidget(gone.scroll);
            views->removeWidget(gone.text);
            gone.scroll->deleteLater();
            gone.text->deleteLater();
        }
        if (!front) { updateTabs(); return; }
        activePage = -1;
        if (!pages.isEmpty()) { activateRoom(std::min(index, int(pages.size()) - 1)); return; }
        // No room left: the lobby's page shows, with the last room's comic.
        retireCall();
        pacedLines.clear(); paceTimer.stop();
        joined = false;
        currentChannel.clear();
        canvas = lobby.canvas == gone.canvas ? gone.canvas : lobby.canvas;
        textView = lobby.canvas == gone.canvas ? gone.text : lobby.text;
        transcriptScroll = lobby.canvas == gone.canvas ? gone.scroll : lobby.scroll;
        canvas->clearRoomBackdrop(); backdropPairs.reset(); showBackdropChoice();
        if (protectedRoom) protectedRoom->select({});
        clearPrivateTranscript(); clearProtectedDraft();
        roomPolicy.select({});
        history.select({});
        historyTimer.stop();
        roomTopic.clear();
        announcedSelf.clear();
        latestRoomTime = pendingReadTime = QDateTime{};
        setComposerEnabled(false);
        updateHistoryAction();
        {
            const QSignalBlocker quiet(roomTabs);
            roomTabs->setCurrentIndex(0);
        }
        updateTabs();
    }
    // A disconnect closes every room's tab.
    void closeAllRooms() {
        for (auto& page : pages)
            if (page.canvas != lobby.canvas) {
                views->removeWidget(page.scroll);
                views->removeWidget(page.text);
                page.scroll->deleteLater();
                page.text->deleteLater();
            }
        pages.clear();
        activePage = -1;
        canvas = lobby.canvas;
        textView = lobby.text;
        transcriptScroll = lobby.scroll;
    }
    // View > Theme: follow the system, or light or dark.
    static void applyScheme(int scheme) {
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
        QGuiApplication::styleHints()->setColorScheme(scheme == 1 ? Qt::ColorScheme::Light
                                                    : scheme == 2 ? Qt::ColorScheme::Dark : Qt::ColorScheme::Unknown);
#else
        static const QString native = QApplication::style()->name();
        if (scheme == 0) {
            QApplication::setStyle(QStyleFactory::create(native));
            QApplication::setPalette(QApplication::style()->standardPalette());
            return;
        }
        QApplication::setStyle(QStyleFactory::create("Fusion"));
        QPalette palette = QApplication::style()->standardPalette();
        if (scheme == 2) {
            const QColor window(32, 32, 32), base(25, 25, 25), text(235, 235, 235);
            palette.setColor(QPalette::Window, window);
            palette.setColor(QPalette::WindowText, text);
            palette.setColor(QPalette::Base, base);
            palette.setColor(QPalette::AlternateBase, window);
            palette.setColor(QPalette::Text, text);
            palette.setColor(QPalette::Button, QColor(45, 45, 45));
            palette.setColor(QPalette::ButtonText, text);
            palette.setColor(QPalette::ToolTipBase, window);
            palette.setColor(QPalette::ToolTipText, text);
            palette.setColor(QPalette::Mid, QColor(80, 80, 80));
            palette.setColor(QPalette::Highlight, QColor(76, 130, 200));
            palette.setColor(QPalette::HighlightedText, Qt::white);
            palette.setColor(QPalette::Link, QColor(120, 170, 255));
        }
        QApplication::setPalette(palette);
#endif
    }
    // Servers on the Connect dialog's list.
    struct SavedServer { QString network, host; int port = 6697; bool tls = true; QString channel; bool insecure = false; };
    static QList<SavedServer> savedServers(const char* group = "servers") {
        QSettings settings;
        QList<SavedServer> out;
        const int count = settings.beginReadArray(group);
        for (int i = 0; i < count; ++i) {
            settings.setArrayIndex(i);
            out.append({settings.value("network").toString(), settings.value("host").toString(),
                        settings.value("port", 6697).toInt(), settings.value("tls", true).toBool(),
                        settings.value("channel").toString(), settings.value("insecure", false).toBool()});
        }
        settings.endArray();
        // The servers Comic Chat shipped with are gone; these are today's.
        // irc.koach.com's certificate names another host, so its TLS port is
        // used without checking the certificate.
        const SavedServer koach{"Koach", "irc.koach.com", 6697, true, {}, true};
        if (QString(group) == "servers" && out.isEmpty() && !settings.value("serversSaved").toBool())
            out = {{"Eshmaki", "eshmaki.me", 6697, true, "#root"}, koach};
        if (QString(group) == "servers" && settings.value("serversVersion", 1).toInt() < 2) {
            bool changed = false;
            for (auto& entry : out)
                if (entry.host.compare("irc.koach.com", Qt::CaseInsensitive) == 0 && !entry.tls) {
                    entry = {entry.network, entry.host, 6697, true, entry.channel, true};
                    changed = true;
                }
            settings.setValue("serversVersion", 2);
            if (changed) saveServers(out);
        }
        return out;
    }
    static void saveServers(const QList<SavedServer>& list, const char* group = "servers") {
        QSettings settings;
        settings.beginWriteArray(group, int(list.size()));
        for (int i = 0; i < list.size(); ++i) {
            settings.setArrayIndex(i);
            settings.setValue("network", list[i].network);
            settings.setValue("host", list[i].host);
            settings.setValue("port", list[i].port);
            settings.setValue("tls", list[i].tls);
            settings.setValue("channel", list[i].channel);
            settings.setValue("insecure", list[i].insecure);
        }
        settings.endArray();
        if (QString(group) == "servers") settings.setValue("serversSaved", true);
    }
    static QString serverLabel(const SavedServer& entry) {
        const QString name = entry.network.isEmpty() ? entry.host : entry.network;
        QString label = QStringLiteral("%1 \u2014 %2:%3").arg(name, entry.host).arg(entry.port);
        if (!entry.channel.isEmpty()) label += "  " + entry.channel;
        return label + (entry.tls ? QStringLiteral("  \U0001F512") : QString{});
    }
#ifdef COMIC_CHAT_MULTIMEDIA
    QPointer<OnyxCallDialog> mediaCall;
    bool canCall(const QString& room) const {
        return socket && !closing && registered && joined && verifiedTls() && roomPolicy.active() &&
            attachmentMode != AttachmentMode::resume && room == currentChannel &&
            roomPolicy.allows_message(room.toStdString()) && !registrationServer.empty();
    }
#endif
    void retireCall() {
#ifdef COMIC_CHAT_MULTIMEDIA
        if (mediaCall) {
            auto old = mediaCall;
            mediaCall.clear();
            old->reject();
        }
#endif
    }
    void createToolbar() {
        auto *bar = addToolBar("Main");
        bar->setObjectName("mainToolbar");
        bar->setMovable(false);
        bar->setToolButtonStyle(Qt::ToolButtonIconOnly);
        bar->setIconSize(QSize(24, 24));
#ifdef Q_OS_MACOS
        // On the Mac the toolbar shares the title bar, as native apps do.
        setUnifiedTitleAndToolBarOnMac(true);
#endif
        deviceReview=new DeviceReviewDialog(this);
        protectedRoom=new ProtectedRoom(this,{
            [this]{return canReviewDevices();},[this]{return groupCapable();},
            [this]{return groupRequired();},[this]{return deviceReview->usingDirectory();},
            [this]{return currentChannel.toUtf8();},[this](const auto& p){return deviceReview->trusts(p);},
            [this]{
                const auto commands=capabilities.request_group_features();
                return !commands.empty() && std::all_of(commands.begin(),commands.end(),[this](const auto& c){return sendRawBytes(QByteArray::fromStdString(c));});
            },
            [this](const QByteArray& line){
                const bool sent=canReviewDevices() && sendRawBytes(line);
#ifdef COMIC_CHAT_GROUP_ACCEPTANCE
                if(sent && line.startsWith("E2EEKEY LIST ") && afterDirectoryRequest){
                    auto callback=std::exchange(afterDirectoryRequest,{});callback();
                }
#endif
                return sent;
            },
            [this](const auto& line){return writeProtected(line);},
            [this]{
                const bool pending=std::exchange(groupQueued,false);
                if(pending && socket && queuedBytes())socket->abort();
            },
            [this]{roomPolicy.hold_local_change(); updateComposerReadiness();},
            [this]{if(auto cmd=roomPolicy.finish_local_change())sendRawBytes(QByteArray::fromStdString(*cmd));},
            [this](const auto& digest){sendVerified(digest);},
            [this]{clearPrivateTranscript();},
            [this](const ircv3::Message& m,QByteArray& body,bool identified){
                auto tag=[&](const char* name){const auto i=m.tags.find(name);return i!=m.tags.end()&&i->second?QString::fromStdString(*i->second):QString{};};
                displayProtected(identified?QString::fromStdString(m.prefix).section('!',0,0):tr("Room history"),body,QDateTime::fromString(tag("time"),Qt::ISODateWithMs),tag("msgid"));
            },
            [this]{
                if(!historyAvailable()||history.pending())return false;
                history.select(currentChannel.toStdString());requestHistory();return history.pending();
            },
            [this]{clearHistoricalTranscript();},
            [this](const ircv3::Message& m,QByteArray& clear){
                const auto it=m.tags.find("time");
                const auto when=it!=m.tags.end()&&it->second?QDateTime::fromString(QString::fromStdString(*it->second),Qt::ISODateWithMs):QDateTime{};
                const auto id=m.tags.find("msgid");
                displayProtected(tr("Room history"),clear,when,
                    id!=m.tags.end() && id->second?QString::fromStdString(*id->second):QString{},true);
            }
        }, backupLocation.isEmpty() ? QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation)+"/room-key-backups" : backupLocation);
        deviceReview->directoryReviewed=[this](const auto& a,const auto& peers,bool complete){protectedRoom->reviewedDirectory(a,peers,complete);};
        auto *connectAction = bar->addAction(ClassicArt::uiIcon("icons/tosrv"), "Connect");
        connect(connectAction, &QAction::triggered, this, [this] {
            showConnectDialog();
        });
        auto *joinAction = bar->addAction(ClassicArt::uiIcon("glyphs/enter"), "Join channel");
        connect(joinAction, &QAction::triggered, this, [this] {
            if (attachmentMode == AttachmentMode::resume) return;
            if (!registered) { statusBar()->showMessage("Connect and register before joining a channel"); return; }
            bool ok = false;
            QString channel = QInputDialog::getText(this, "Join channel", "Channel (for example #lighthouse):", QLineEdit::Normal, currentChannel, &ok).trimmed();
            if (!ok || channel.isEmpty()) return;
            if (!channel.startsWith('#') && !channel.startsWith('&')) channel.prepend('#');
            joinRoom(channel);
        });
        auto* leaveAction = bar->addAction(ClassicArt::uiIcon("glyphs/exit"), tr("Leave channel"));
        connect(leaveAction, &QAction::triggered, this, [this] {
            if (!registered || !joined || currentChannel.isEmpty()) { statusBar()->showMessage(tr("You are not in a channel")); return; }
            leaveRoom(activePage);
        });
        bar->addSeparator();
        // View: the original Comic Strip / Plain Text pair.
        auto* views=new QActionGroup(this);
        comicViewAction=bar->addAction(ClassicArt::uiIcon("glyphs/comic"), tr("Comic strip"));
        textViewAction=bar->addAction(ClassicArt::uiIcon("glyphs/textmode"), tr("Plain text"));
        for (auto* a : {comicViewAction,textViewAction}) { a->setCheckable(true); views->addAction(a); }
        comicViewAction->setShortcut(QKeySequence(tr("Ctrl+Shift+C")));
        textViewAction->setShortcut(QKeySequence(tr("Ctrl+Shift+T")));
        comicViewAction->setChecked(true);
        connect(comicViewAction,&QAction::triggered,this,[this]{ showTextView(false); });
        connect(textViewAction,&QAction::triggered,this,[this]{ showTextView(true); });
        bar->addSeparator();
        auto *poseAction=bar->addAction(ClassicArt::uiIcon("glyphs/action"), "Send pose");
        connect(poseAction,&QAction::triggered,this,&ChatWindow::sendPose);
        auto* messagesAction = bar->addAction(ClassicArt::uiIcon("icons/whisper"), tr("Private messages"));
        messagesAction->setObjectName("ircPrivateAction");
        privateInbox = new PrivateInbox(this);
        privateInbox->sendMessage = [this](const QString& nick, const QString& words) { return sendPrivate(nick, words); };
        privateInbox->read = [this](const QString& peer, const QDateTime& when) {
            if (registered && accountCapability("draft/read-marker") && isPrivateTarget(peer.toStdString()))
                sendRaw("MARKREAD " + peer + " timestamp=" + when.toUTC().toString(Qt::ISODateWithMs));
        };
        privateInbox->unreadChanged = [this, messagesAction](int count) {
            messagesAction->setText(count ? tr("Private messages (%1)").arg(count) : tr("Private messages"));
        };
        connect(messagesAction, &QAction::triggered, this, [this] { privateInbox->show(); privateInbox->raise(); });
        auto* styleMenu=new QMenu(tr("F&ormat"),this);
        auto addStyle=[&](const QString& name,const QString& glyph,QKeySequence shortcut,auto change,auto enabled) {
            auto* action=styleMenu->addAction(ClassicArt::uiIcon(glyph),name);
            action->setCheckable(true);
            action->setShortcut(shortcut);
            action->setShortcutContext(Qt::WidgetShortcut);
            input->addAction(action);
            connect(action,&QAction::triggered,this,[this,change](bool on) {
                QTextCharFormat format;
                change(format,on);
                input->mergeCurrentCharFormat(format);
                input->setFocus();
            });
            connect(input,&QTextEdit::currentCharFormatChanged,action,[action,enabled](const QTextCharFormat& format) {
                action->setChecked(enabled(format));
            });
            // The say box carries the same buttons, as the original's does.
            auto* button=new QToolButton;
            button->setDefaultAction(action);
            button->setAutoRaise(true);
            button->setIconSize(QSize(18,18));
            button->setToolButtonStyle(Qt::ToolButtonIconOnly);
            composeTools->addWidget(button);
        };
        addStyle(tr("Bold"),"glyphs/bold",QKeySequence::Bold,[](auto& f,bool on){f.setFontWeight(on?QFont::Bold:QFont::Normal);},
                 [](const auto& f){return f.fontWeight()>=QFont::Bold;});
        addStyle(tr("Italic"),"glyphs/italic",QKeySequence::Italic,[](auto& f,bool on){f.setFontItalic(on);},
                 [](const auto& f){return f.fontItalic();});
        addStyle(tr("Underline"),"glyphs/underline",QKeySequence::Underline,[](auto& f,bool on){f.setFontUnderline(on);},
                 [](const auto& f){return f.fontUnderline();});
        auto* colors=styleMenu->addMenu(ClassicArt::uiIcon("glyphs/palette"), tr("Text color"));
        auto* colorButton=new QToolButton;
        colorButton->setIcon(ClassicArt::uiIcon("glyphs/palette"));
        colorButton->setToolTip(tr("Text color"));
        colorButton->setAutoRaise(true);
        colorButton->setIconSize(QSize(18,18));
        colorButton->setPopupMode(QToolButton::InstantPopup);
        colorButton->setMenu(colors);
        composeTools->addWidget(colorButton);
        const QStringList names={"White","Black","Navy","Green","Red","Maroon","Purple","Olive",
                                 "Yellow","Lime","Teal","Cyan","Blue","Magenta","Gray","Silver"};
        for (int i=0;i<names.size();++i)
            connect(colors->addAction(names[i]),&QAction::triggered,this,[this,i] {
                QTextCharFormat format;
                format.setForeground(QColor::fromRgb(comic_text::colors[i]));
                input->mergeCurrentCharFormat(format);
                input->setFocus();
            });
        connect(styleMenu->addAction(tr("Clear formatting")),&QAction::triggered,this,[this] {
            input->setCurrentCharFormat(QTextCharFormat{});
            input->setFocus();
        });
        bar->addSeparator();
        auto* backdrop = backdropBox = new QComboBox(bar);
        backdrop->setObjectName("backdropChooser");
        backdrop->setAccessibleName("Panel backdrop");
        backdrop->setToolTip("Panel backdrop");
        backdrop->addItems(canvas->backdrops());
        backdrop->setCurrentText("room");
        connect(backdrop, &QComboBox::currentTextChanged, this, [this](const QString& name) {
            forEachCanvas([&](ComicCanvas& comic) { comic.setBackdrop(name); });
        });
        bar->addWidget(backdrop);
        markReadAction = bar->addAction(ClassicArt::uiIcon("glyphs/check"), tr("Mark channel read"));
        markReadAction->setEnabled(false);
        connect(markReadAction, &QAction::triggered, this, [this] {
            if (canMarkRead() && sendRaw("MARKREAD " + currentChannel + " timestamp=" +
                                         latestRoomTime.toUTC().toString(Qt::ISODateWithMs)))
                pendingReadTime = latestRoomTime;
        });
        historyAction = bar->addAction(ClassicArt::uiIcon("glyphs/file-open"), "Load older messages");
        historyAction->setEnabled(false);
        connect(historyAction, &QAction::triggered, this, [this] { requestHistory(); });
        historyTimer.setSingleShot(true);
        paceTimer.setSingleShot(true);
        connect(&paceTimer, &QTimer::timeout, this, [this] { drainPaced(); });
        connect(&historyTimer, &QTimer::timeout, this, [this] {
            history.expire();
            updateHistoryAction();
            statusBar()->showMessage("Channel history request timed out");
        });
        bar->addSeparator();
#ifdef COMIC_CHAT_MULTIMEDIA
        callAction = bar->addAction(ClassicArt::uiIcon("glyphs/sound"), tr("Room call"));
        connect(callAction, &QAction::triggered, this, [this] {
            if (mediaCall) { mediaCall->raise(); mediaCall->activateWindow(); return; }
            if (!canCall(currentChannel)) {
                statusBar()->showMessage(tr("Native calls require a joined Onyx room with verified TLS and a room policy permitting unencrypted media."));
                return;
            }
            const auto room = currentChannel;
            mediaCall = new OnyxCallDialog(room, nickName, QString::fromStdString(registrationServer),
                serverName, socket->peerAddress(), [this](QString line){return sendRaw(line);},
                [this,room]{return canCall(room);}, this);
            mediaCall->setAttribute(Qt::WA_DeleteOnClose);
            mediaCall->show();
        });
#endif
        auto* protectedAction=bar->addAction(ClassicArt::uiIcon("glyphs/rooms"), tr("Protected Onyx room"));
        connect(protectedAction,&QAction::triggered,this,[this]{
            if(canReviewDevices()){protectedRoom->show();protectedRoom->raise();}
            else statusBar()->showMessage(tr("Connect to Onyx over verified TLS and sign in first."));
        });
        auto* reviewDevices=bar->addAction(ClassicArt::uiIcon("glyphs/profile"), tr("Verify Onyx devices"));
        connect(reviewDevices,&QAction::triggered,this,[this] {
            if (!canReviewDevices()) {
                statusBar()->showMessage(tr("Connect to Onyx over TLS and sign in to verify devices.")); return;
            }
            deviceReview->present({serverName.toUtf8(),connectionPort,QByteArray::fromStdString(registrationServer),authAccount},[this](QByteArray command) {
                return canReviewDevices() && (!protectedRoom || !protectedRoom->listing()) && sendRawBytes(command);
            });
        });
        bar->addSeparator();
        auto* fonts=bar->addAction(ClassicArt::uiIcon("glyphs/font"), tr("Comic font"));
        connect(fonts,&QAction::triggered,this,[this] {
            bool ok=false;
            const auto chosen=QFontDialog::getFont(&ok,canvas->font(),this,tr("Comic font"));
            if (ok) forEachCanvas([&](ComicCanvas& comic) { comic.setComicFont(chosen); });
        });
        pdfAction=bar->addAction(ClassicArt::uiIcon("glyphs/save"), tr("Save comic as PDF"));
        connect(pdfAction,&QAction::triggered,this,[this] {
            if (textMode()) {
                const QString name=QFileDialog::getSaveFileName(this,tr("Save transcript as PDF"),{},tr("PDF documents (*.pdf)"));
                if (name.isEmpty()) return;
                QSaveFile file(name);
                int pages=0;
                if (file.open(QIODevice::WriteOnly)) {
                    QPdfWriter writer(&file);
                    writer.setTitle(tr("%1 transcript").arg(currentChannel.isEmpty() ? canvas->documentTitle() : currentChannel));
                    writer.setResolution(300);
                    pages=textView->print(writer);
                }
                if (!pages || !file.commit()) statusBar()->showMessage(tr("Could not save the transcript PDF"));
                else statusBar()->showMessage(tr("Saved %n page(s)",nullptr,pages));
                return;
            }
            const QString name=QFileDialog::getSaveFileName(this,tr("Save comic as PDF"),{},tr("PDF documents (*.pdf)"));
            if (name.isEmpty()) return;
            QSaveFile file(name);
            int pages=0;
            if (file.open(QIODevice::WriteOnly)) {
                QPdfWriter writer(&file);
                writer.setTitle(canvas->documentTitle());
                writer.setResolution(300);
                pages=canvas->printDocument(writer);
            }
            if (!pages || !file.commit()) statusBar()->showMessage(tr("Could not save the comic PDF"));
            else statusBar()->showMessage(tr("Saved %n page(s)",nullptr,pages));
        });
#ifdef COMIC_CHAT_PRINT_DIALOG
        printAction=bar->addAction(ClassicArt::uiIcon("glyphs/printer"), tr("Print comic"));
        printAction->setShortcut(QKeySequence::Print);
        connect(printAction,&QAction::triggered,this,[this] {
            if (textMode()) {
                QPrinter printer(QPrinter::HighResolution);
                printer.setDocName(tr("%1 transcript").arg(currentChannel));
                QPrintDialog dialog(&printer,this);
                if (dialog.exec()!=QDialog::Accepted) return;
                if (!textView->print(printer)) statusBar()->showMessage(tr("The transcript could not be printed"));
                return;
            }
            QPrinter printer(QPrinter::HighResolution);
            printer.setDocName(canvas->documentTitle());
            QPrintDialog dialog(&printer,this);
            dialog.setOption(QAbstractPrintDialog::PrintPageRange,true);
            dialog.setOption(QAbstractPrintDialog::PrintSelection,false);
            dialog.setOption(QAbstractPrintDialog::PrintCurrentPage,false);
            if (dialog.exec()!=QDialog::Accepted) return;
            QPageRanges range;
            if (printer.printRange()==QPrinter::PageRange) {
                range=printer.pageRanges();
                if (range.isEmpty() && printer.fromPage()>0) range.addRange(printer.fromPage(),printer.toPage());
            }
            if (!canvas->printDocument(printer,range,printer.pageOrder()==QPrinter::LastPageFirst))
                statusBar()->showMessage(tr("The comic could not be printed at this paper size"));
        });
#endif
        createMenus({connectAction, joinAction, leaveAction, poseAction, messagesAction, reviewDevices,
                     protectedAction, fonts, styleMenu});
    }
    struct MenuActions {
        QAction *connect, *join, *leave, *pose, *messages, *reviewDevices, *protectedRoom, *fonts;
        QMenu* format;
    };
    // The original's menus: File, Edit, View, Format, Room, Member, Favorites,
    // Window and Help. On a Mac they become the system menu bar.
    void createMenus(const MenuActions& a) {
        auto* bar = menuBar();
        auto add = [this](QMenu* menu, const QString& text, auto handler, QKeySequence keys = {}) {
            auto* action = menu->addAction(text);
            if (!keys.isEmpty()) action->setShortcut(keys);
            connect(action, &QAction::triggered, this, handler);
            return action;
        };

        auto* file = bar->addMenu(tr("&File"));
        add(file, tr("&New Connection..."), [] {
            auto* other = new ChatWindow;
            other->setAttribute(Qt::WA_DeleteOnClose);
            other->show();
            QTimer::singleShot(0, other, [other] { other->showConnectDialog(); });
        }, QKeySequence::New);
        file->addAction(a.connect);
        add(file, tr("&Disconnect"), [this] {
            if (connector) {
                ++connectGeneration;
                std::exchange(connector, nullptr)->deleteLater();
                handshakeTimer.stop();
                authTimer.stop();
                statusBar()->showMessage(tr("Connection cancelled"));
            }
            if (socket && socket->state() != QAbstractSocket::UnconnectedState) closeConnection();
        });
        file->addSeparator();
        if (pdfAction) file->addAction(pdfAction);
        if (printAction) file->addAction(printAction);
        file->addSeparator();
        auto* quit = add(file, tr("E&xit"), [] { QApplication::closeAllWindows(); }, QKeySequence::Quit);
        quit->setMenuRole(QAction::QuitRole);

        auto* edit = bar->addMenu(tr("&Edit"));
        auto forward = [](const char* slot) {
            return [slot] { if (auto* focus = QApplication::focusWidget()) QMetaObject::invokeMethod(focus, slot); };
        };
        add(edit, tr("&Undo"), forward("undo"), QKeySequence::Undo);
        add(edit, tr("&Redo"), forward("redo"), QKeySequence::Redo);
        edit->addSeparator();
        add(edit, tr("Cu&t"), forward("cut"), QKeySequence::Cut);
        add(edit, tr("&Copy"), forward("copy"), QKeySequence::Copy);
        add(edit, tr("&Paste"), forward("paste"), QKeySequence::Paste);
        edit->addSeparator();
        add(edit, tr("Select &All"), forward("selectAll"), QKeySequence::SelectAll);

        auto* view = bar->addMenu(tr("&View"));
        view->addAction(comicViewAction);
        view->addAction(textViewAction);
        view->addSeparator();
        for (auto* toolbar : findChildren<QToolBar*>()) {
            auto* toggle = toolbar->toggleViewAction();
            toggle->setText(tr("&Toolbar"));
            view->addAction(toggle);
        }
        auto* statusToggle = view->addAction(tr("&Status Bar"));
        statusToggle->setCheckable(true);
        statusToggle->setChecked(true);
        connect(statusToggle, &QAction::toggled, statusBar(), &QWidget::setVisible);
        auto* memberToggle = view->addAction(tr("&Member List"));
        memberToggle->setCheckable(true);
        memberToggle->setChecked(true);
        connect(memberToggle, &QAction::toggled, this, [this](bool on) {
            if (auto* pane = findChild<QWidget*>("memberPane")) pane->setVisible(on);
        });
        view->addSeparator();
        auto* theme = view->addMenu(tr("T&heme"));
        auto* themes = new QActionGroup(this);
        const QStringList themeNames{tr("Match &System"), tr("&Light"), tr("&Dark")};
        for (int i = 0; i < themeNames.size(); ++i) {
            auto* choice = theme->addAction(themeNames[i]);
            choice->setCheckable(true);
            choice->setChecked(QSettings().value("theme", 0).toInt() == i);
            themes->addAction(choice);
            connect(choice, &QAction::triggered, this, [i] { QSettings().setValue("theme", i); applyScheme(i); });
        }
        auto* bubbles = view->addMenu(tr("Chat &Bubbles"));
        auto* bubbleGroup = new QActionGroup(this);
        const QStringList bubbleNames{tr("&Classic"), tr("&Rounded"), tr("S&quare"), tr("&Soft")};
        for (int i = 0; i < bubbleNames.size(); ++i) {
            auto* choice = bubbles->addAction(bubbleNames[i]);
            choice->setCheckable(true);
            choice->setChecked(QSettings().value("bubbles", 0).toInt() == i);
            bubbleGroup->addAction(choice);
            connect(choice, &QAction::triggered, this, [this, i] { QSettings().setValue("bubbles", i); forEachCanvas([i](ComicCanvas& comic) { comic.setBubbleStyle(i); }); });
        }
        // Panels per row: automatic (as many as fit, the original rule) or a
        // fixed count; the automatic rule's smallest panel is adjustable.
        auto* columns = view->addMenu(tr("&Panels per Row"));
        auto* columnGroup = new QActionGroup(this);
        for (int i = 0; i <= 6; ++i) {
            auto* choice = columns->addAction(i == 0 ? tr("&Automatic (fit the window)") : tr("&%1 per row").arg(i));
            choice->setCheckable(true);
            choice->setChecked(QSettings().value("panelColumns", 0).toInt() == i);
            columnGroup->addAction(choice);
            connect(choice, &QAction::triggered, this, [this, i] { QSettings().setValue("panelColumns", i); forEachCanvas([i](ComicCanvas& comic) { comic.setPanelColumns(i); }); });
            if (i == 0) columns->addSeparator();
        }
        columns->addSeparator();
        auto* sizeGroup = new QActionGroup(this);
        const QStringList sizeNames{tr("&Small Panels (more per row)"), tr("&Classic Panels"), tr("&Large Panels (fewer per row)")};
        for (int i = 0; i < sizeNames.size(); ++i) {
            auto* choice = columns->addAction(sizeNames[i]);
            choice->setCheckable(true);
            choice->setChecked(QSettings().value("panelSize", 1).toInt() == i);
            choice->setToolTip(tr("How small a panel may get when the row count is automatic"));
            sizeGroup->addAction(choice);
            connect(choice, &QAction::triggered, this, [this, i] {
                QSettings().setValue("panelSize", i);
                forEachCanvas([i](ComicCanvas& comic) { comic.setPanelSize(i); });
                if (canvas->panelColumns() != 0) statusBar()->showMessage(tr("Panel size applies when Panels per Row is Automatic"), 4000);
            });
        }
        view->addAction(a.fonts);

        a.format->setTitle(tr("F&ormat"));
        bar->addMenu(a.format);

        auto* room = bar->addMenu(tr("&Room"));
        room->addAction(a.join);
        room->addAction(a.leave);
        room->addSeparator();
        add(room, tr("Room &List..."), [this] { showRoomList(); }, QKeySequence(tr("Ctrl+L")));
        auto* properties = add(room, tr("Room &Properties..."), [this] { showRoomProperties(); });
        connect(room, &QMenu::aboutToShow, this, [this, properties] { properties->setEnabled(inRoomNow()); });
        room->addSeparator();
        if (markReadAction) room->addAction(markReadAction);
        if (historyAction) room->addAction(historyAction);
        auto* sendBackdrop = add(room, tr("Send &Backdrop to Room"), [this] { syncBackdrop(); });
        sendBackdrop->setToolTip(tr("Give everyone in the room your backdrop (room operators)"));
        connect(room, &QMenu::aboutToShow, this, [this, sendBackdrop] {
            sendBackdrop->setEnabled(registered && joined && session.is_operator(nickName.toStdString()));
        });
        room->addSeparator();
        room->addAction(a.protectedRoom);
        if (callAction) room->addAction(callAction);

        auto* member = bar->addMenu(tr("&Member"));
        add(member, tr("&Whisper..."), [this] { whisperSelected(); });
        auto* getProfile = add(member, tr("Get &Profile"), [this] { requestProfileSelected(); });
        connect(member, &QMenu::aboutToShow, this, [this, getProfile] {
            getProfile->setEnabled(registered && memberList && memberList->currentItem());
        });
        auto* memberMore = new QMenu(this);
        connect(member, &QMenu::aboutToShow, this, [this, member, memberMore] {
            for (auto* action : memberMore->actions()) member->removeAction(action);
            memberMore->clear();
            addMemberActions(*memberMore, selectedMember());
            const auto actions = memberMore->actions();
            if (!actions.isEmpty()) member->insertActions(member->actions().value(2), actions);
        });
        member->addSeparator();
        member->addAction(a.messages);
        member->addAction(a.pose);
        member->addSeparator();
        member->addAction(a.reviewDevices);

        auto* tools = bar->addMenu(tr("&Tools"));
        add(tools, tr("Your &Profile..."), [this] { editProfile(); });
        tools->addSeparator();
        awayAction = add(tools, tr("&Away"), [this] { toggleAway(); });
        awayAction->setCheckable(true);
        add(tools, tr("&Notifications..."), [this] { showNotifications(); });
        tools->addSeparator();
        add(tools, tr("&Flood Protection..."), [this] { showFloodDialog(); });
        add(tools, tr("&Scripts..."), [this] { showScriptsDialog(); });
        auto* commands = tools->addMenu(tr("&Commands"));
        commands->setObjectName("scriptCommands");
        connect(commands, &QMenu::aboutToShow, this, [this, commands] {
            commands->clear();
            if (!addScriptMenu(*commands, "menubar")) commands->addAction(tr("(No script commands)"))->setEnabled(false);
        });

        auto* favorites = bar->addMenu(tr("F&avorites"));
        connect(favorites, &QMenu::aboutToShow, this, [this, favorites] {
            favorites->clear();
            auto* save = favorites->addAction(tr("&Add to Favorites"));
            save->setEnabled(registered && !serverName.isEmpty());
            connect(save, &QAction::triggered, this, [this] {
                auto list = savedServers("favorites");
                list.append({networkLabel(), serverName, int(connectionPort), useTls, currentChannel, unverifiedTls});
                saveServers(list, "favorites");
                statusBar()->showMessage(tr("Added %1 to your favorites").arg(currentChannel.isEmpty() ? serverName : currentChannel));
            });
            const auto list = savedServers("favorites");
            if (!list.isEmpty()) favorites->addSeparator();
            for (int i = 0; i < list.size(); ++i) {
                const auto entry = list[i];
                connect(favorites->addAction(serverLabel(entry)), &QAction::triggered, this, [this, entry] {
                    connectPreset = entry;
                    showConnectDialog();
                });
            }
            if (!list.isEmpty()) {
                favorites->addSeparator();
                connect(favorites->addAction(tr("&Clear Favorites")), &QAction::triggered, this, [] { saveServers({}, "favorites"); });
            }
        });

        auto* window = bar->addMenu(tr("&Window"));
        add(window, tr("&Status"), [this] { roomTabs->setCurrentIndex(0); }, QKeySequence(tr("Ctrl+1")));
        add(window, tr("&Room"), [this] { if (roomTabs->count() > 1) roomTabs->setCurrentIndex(1); }, QKeySequence(tr("Ctrl+2")));
        window->addSeparator();
        add(window, tr("Mi&nimize"), [this] { showMinimized(); }, QKeySequence(tr("Ctrl+M")));

        auto* help = bar->addMenu(tr("&Help"));
        add(help, tr("Comic Chat &Help"), [this] { showHelp(); }, QKeySequence::HelpContents);
        add(help, tr("&Commands"), [this] { serverReply(QString::fromUtf8(comic_help::kCommands)); roomTabs->setCurrentIndex(0); showCurrentTab(); });
        add(help, tr("&Report a Problem"), [] { QDesktopServices::openUrl(QUrl(QStringLiteral(COMIC_CHAT_ISSUES_URL))); });
        help->addSeparator();
        auto* about = add(help, tr("&About %1").arg(COMIC_CHAT_PRODUCT), [this] {
            aboutDialog(this)->open();
        });
        about->setMenuRole(QAction::AboutRole);
    }
    bool eventFilter(QObject *watched, QEvent *event) override {
        if (watched == input && event->type() == QEvent::KeyPress) {
            auto *key = static_cast<QKeyEvent *>(event);
            if (key->key() == Qt::Key_Return && !(key->modifiers() & Qt::ShiftModifier)) {
                sendMessage(transcriptScroll);
                return true;
            }
            if (key->key() == Qt::Key_Escape && (!replyToId.isEmpty() || !editingId.isEmpty())) {
                cancelCompose(true);
                return true;
            }
        }
        return QMainWindow::eventFilter(watched, event);
    }
    void showConnectDialog() {
        if (socket && socket->state() != QAbstractSocket::UnconnectedState) {
            statusBar()->showMessage("Disconnecting from " + serverName + "…");
            reconnectTimer.stop();
            reconnectAttempt = 0;
            closeConnection();
            return;
        }
        if (reconnectTimer.isActive()) {
            // Connect while waiting to connect again: stop waiting first.
            reconnectTimer.stop();
            reconnectAttempt = 0;
            statusBar()->showMessage(tr("Not connecting again"));
        }
        QDialog dialog(this);
        dialog.setWindowTitle(tr("Chat Connection"));
        auto *server = new QLineEdit; server->setObjectName("ircServer");
        server->setPlaceholderText(tr("Server address, such as eshmaki.me"));
        auto *port = new QSpinBox; port->setObjectName("ircPort"); port->setRange(1, 65535); port->setValue(6697);
        auto *nick = new QLineEdit(QSettings().value("nick", "ComicGuest").toString()); nick->setObjectName("ircNickname");
        auto *channel = new QLineEdit; channel->setObjectName("ircChannel");
        channel->setPlaceholderText(tr("Leave empty to just connect"));
        auto *tls = new QCheckBox("Use TLS encryption"); tls->setObjectName("ircTls"); tls->setChecked(true);
        auto *onyx = new QCheckBox("Require Onyx room policy checks"); onyx->setObjectName("ircOnyx");
        auto *auth = new QComboBox; auth->setObjectName("ircAuth");
        auth->addItem("Guest", "");
        auth->addItem("Account password (SASL SCRAM or PLAIN)", "PLAIN");
        auth->addItem("Onyx SASL session token", "SESSION-TOKEN");
        auth->addItem("Client certificate (SASL EXTERNAL)", "EXTERNAL");
        auto *certificate = new QLineEdit(clientCertificatePath); certificate->setObjectName("ircClientCertificate");
        certificate->setPlaceholderText(tr("None"));
        certificate->setToolTip(tr("PEM file with your certificate and its unencrypted private key "
                                   "(Ed25519, ECDSA P-256 or RSA). Sent only when the server asks for it."));
        auto *browse = new QPushButton(tr("Browse…"));
        auto *certificateRow = new QHBoxLayout;
        certificateRow->addWidget(certificate, 1);
        certificateRow->addWidget(browse);
        connect(browse, &QPushButton::clicked, &dialog, [&dialog, certificate] {
            const auto name = QFileDialog::getOpenFileName(&dialog, tr("Client certificate"), certificate->text(),
                                                           tr("PEM files (*.pem *.crt *.key);;All files (*)"));
            if (!name.isEmpty()) certificate->setText(QDir::toNativeSeparators(name));
        });
        auto *insecure = new QCheckBox(tr("Accept invalid server certificates (not verified)"));
        insecure->setObjectName("ircInsecure");
        insecure->setToolTip(tr("Connect even when the server certificate is self-signed, expired or for another name. "
                                "The connection is encrypted but not verified: passwords, session tokens and Onyx "
                                "security features are disabled, and the server fingerprint is shown instead."));
        insecure->setChecked(allowUnverifiedTls);
        auto *pinned = new QLineEdit(pinnedServerText);
        pinned->setObjectName("ircPinnedCertificate");
        pinned->setPlaceholderText(tr("SHA-256 fingerprint (optional)"));
        pinned->setToolTip(tr("For a server that uses its own certificate instead of one from a public CA. "
                              "Comic Chat accepts only the certificate with this SHA-256 fingerprint and treats "
                              "the connection as verified. Get the fingerprint from the server operator."));
        auto *authItems = qobject_cast<QStandardItemModel *>(auth->model());
        auto *attachment = new QComboBox;
        attachment->setObjectName("ircAttachment");
        attachment->addItem(tr("New connection"));
        attachment->addItem(tr("Remember this attachment until exit"));
        if (!attachmentToken.isEmpty()) attachment->addItem(tr("Resume remembered attachment"));
        attachment->setEnabled(false);
        connect(attachment, &QComboBox::currentIndexChanged, &dialog, [=](int mode) {
            channel->setEnabled(mode != int(AttachmentMode::resume));
        });
        auto *account = new QLineEdit; account->setObjectName("ircAccount"); account->setEnabled(false);
        auto *secret = new QLineEdit; secret->setObjectName("ircSecret"); secret->setEnabled(false);
        secret->setEchoMode(QLineEdit::Password);
        connect(auth, &QComboBox::currentIndexChanged, &dialog, [=](int index) {
            const bool required = index != 0;
            const bool secretBased = required && auth->itemData(index).toString() != "EXTERNAL";
            if (secretBased) insecure->setChecked(false);
            attachment->setEnabled(secretBased);
            if (!secretBased) attachment->setCurrentIndex(0);
            account->setEnabled(secretBased);
            secret->clear();
            secret->setEnabled(secretBased);
            if (required || onyx->isChecked()) tls->setChecked(true);
            tls->setEnabled(!required && !onyx->isChecked());
        });
        connect(onyx,&QCheckBox::toggled,&dialog,[=](bool checked) {
            if (checked) { tls->setChecked(true); insecure->setChecked(false); }
            tls->setEnabled(!checked && auth->currentIndex()==0);
        });
        const auto applyInsecure = [=](bool checked) {
            // Unverified TLS cannot protect secrets or Onyx trust decisions.
            if (checked) {
                onyx->setChecked(false);
                const auto current = auth->currentData().toString();
                if (current == "PLAIN" || current == "SESSION-TOKEN") auth->setCurrentIndex(0);
            }
            onyx->setEnabled(!checked);
            for (const auto *data : {"PLAIN", "SESSION-TOKEN"})
                if (authItems) authItems->item(auth->findData(data))->setEnabled(!checked);
        };
        connect(insecure, &QCheckBox::toggled, &dialog, applyInsecure);
        connect(tls, &QCheckBox::toggled, &dialog, [=](bool checked) {
            if (!checked) insecure->setChecked(false);
            insecure->setEnabled(checked);
            certificate->setEnabled(checked);
            browse->setEnabled(checked);
            pinned->setEnabled(checked);
        });
        applyInsecure(insecure->isChecked());

        // Laid out as the original's Connect page: the servers you keep, the
        // one to use, then where to go once connected.
        auto *outer = new QVBoxLayout(&dialog);
        auto *heading = new QLabel(tr("Connect to a chat server"));
        QFont headingFont = heading->font();
        headingFont.setPointSizeF(headingFont.pointSizeF() * 1.4);
        headingFont.setBold(true);
        heading->setFont(headingFont);
        outer->addWidget(heading);
        auto *intro = new QLabel(tr("Pick a server or type an address. Each server opens with its own status tab; "
                                    "use File > New Connection to be on another at the same time."));
        intro->setWordWrap(true);
        outer->addWidget(intro);
        outer->addSpacing(4);
        auto *serversLabel = new QLabel(tr("&Servers")); outer->addWidget(serversLabel);
        auto *listRow = new QHBoxLayout;
        auto *serverList = new QListWidget;
        serverList->setObjectName("ircServerList"); serversLabel->setBuddy(serverList);
        serverList->setMinimumHeight(96);
        serverList->setAlternatingRowColors(true);
        listRow->addWidget(serverList, 1);
        auto *listButtons = new QVBoxLayout;
        auto *addServer = new QPushButton(tr("&Add"));
        addServer->setToolTip(tr("Keep the server below on this list"));
        auto *removeServer = new QPushButton(tr("&Remove"));
        listButtons->addWidget(addServer);
        listButtons->addWidget(removeServer);
        listButtons->addStretch();
        listRow->addLayout(listButtons);
        outer->addLayout(listRow);
        auto servers = savedServers();
        auto fillServers = [=](const QList<SavedServer>& list) {
            serverList->clear();
            for (const auto& entry : list) serverList->addItem(serverLabel(entry));
        };
        fillServers(servers);
        auto useServer = [=](const SavedServer& entry) {
            server->setText(entry.host);
            port->setValue(entry.port);
            if (tls->isEnabled()) tls->setChecked(entry.tls);
            insecure->setChecked(entry.tls && entry.insecure);
            channel->setText(entry.channel);
        };
        connect(serverList, &QListWidget::currentRowChanged, &dialog, [&servers, useServer](int row) {
            if (row >= 0 && row < servers.size()) useServer(servers[row]);
        });
        connect(serverList, &QListWidget::itemDoubleClicked, &dialog, &QDialog::accept);
        connect(addServer, &QPushButton::clicked, &dialog, [&, fillServers] {
            const QString host = server->text().trimmed();
            if (host.isEmpty()) { server->setFocus(); return; }
            bool ok = false;
            const QString network = QInputDialog::getText(&dialog, tr("Add Server"), tr("Network name for %1:").arg(host),
                                                          QLineEdit::Normal, host, &ok).trimmed();
            if (!ok) return;
            servers.prepend({network == host ? QString{} : network, host, port->value(), tls->isChecked(), channel->text().trimmed(), insecure->isChecked()});
            saveServers(servers);
            fillServers(servers);
            serverList->setCurrentRow(0);
        });
        connect(removeServer, &QPushButton::clicked, &dialog, [&, fillServers] {
            const int row = serverList->currentRow();
            if (row < 0 || row >= servers.size()) return;
            servers.removeAt(row);
            saveServers(servers);
            fillServers(servers);
        });

        auto *form = new QFormLayout;
        form->addRow(tr("Ser&ver"), server);
        form->addRow(tr("&Port"), port);
        form->addRow(tr("&Nickname"), nick);
        form->addRow(tr("&Go to room"), channel);
        form->addRow("", tls);
        outer->addLayout(form);

        // Sign-in and certificates, out of the way until wanted.
        auto *more = new QToolButton;
        more->setText(tr("More options"));
        more->setCheckable(true);
        more->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        more->setArrowType(Qt::RightArrow);
        more->setAutoRaise(true);
        outer->addWidget(more);
        auto *advanced = new QWidget;
        auto *advancedForm = new QFormLayout(advanced);
        advancedForm->setContentsMargins(0, 0, 0, 0);
        advancedForm->addRow("", onyx);
        advancedForm->addRow(tr("Authentication"), auth);
        advancedForm->addRow(tr("Account"), account);
        advancedForm->addRow(tr("Password or token"), secret);
        advancedForm->addRow(tr("Onyx session"), attachment);
        advancedForm->addRow(tr("Client certificate"), certificateRow);
        advancedForm->addRow(tr("Trusted server certificate"), pinned);
        advancedForm->addRow("", insecure);
        auto *typing = new QCheckBox(tr("Let others see when I am typing"));
        typing->setObjectName("ircTyping");
        typing->setChecked(shareTyping);
        advancedForm->addRow("", typing);
        outer->addWidget(advanced);
        const bool showAdvanced = !clientCertificatePath.isEmpty() || !pinnedServerText.isEmpty() || allowUnverifiedTls;
        advanced->setVisible(showAdvanced);
        more->setChecked(showAdvanced);
        more->setArrowType(showAdvanced ? Qt::DownArrow : Qt::RightArrow);
        connect(more, &QToolButton::toggled, &dialog, [&dialog, more, advanced](bool on) {
            advanced->setVisible(on);
            more->setArrowType(on ? Qt::DownArrow : Qt::RightArrow);
            dialog.adjustSize();
        });

        auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
        buttons->button(QDialogButtonBox::Ok)->setText(tr("Connect"));
        outer->addWidget(buttons);
        connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
        connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
        if (connectPreset) {
            useServer(*std::exchange(connectPreset, std::nullopt));
        } else if (!servers.isEmpty()) {
            serverList->setCurrentRow(0);
        }
        dialog.resize(dialog.sizeHint().expandedTo(QSize(460, 0)));
        if (dialog.exec() != QDialog::Accepted) return;
        QSettings().setValue("nick", nick->text().trimmed());
        serverName = server->text().trimmed(); nickName = nick->text().trimmed();
        pendingChannel = channel->text().trimmed();
        if (serverName.isEmpty() || nickName.isEmpty()) { statusBar()->showMessage("Server and nickname are required"); return; }
        if (!pendingChannel.isEmpty() && !pendingChannel.startsWith('#') && !pendingChannel.startsWith('&')) pendingChannel.prepend('#');
        useTls = tls->isChecked(); registered = false; joined = false;
        shareTyping = typing->isChecked();
        session.reset(nickName.toStdString());
        profileRequests.clear();
        authMechanism = auth->currentData().toString().toStdString();
        eraseBytes(authSecret);
        authAccount = account->text().trimmed().toUtf8();
        if (!authMechanism.empty() && authMechanism != "EXTERNAL") {
            QString entry = secret->text();
            secret->clear();
            authSecret = entry.toUtf8();
            entry.fill(QChar(0));
            if (!useTls || authAccount.isEmpty() || authAccount.size() > 255 || authAccount.contains('\0') ||
                authSecret.isEmpty() || authSecret.size() > 1024 || authSecret.contains('\0')) {
                eraseBytes(authSecret);
                statusBar()->showMessage("Account login requires TLS, an account and a valid password or session token");
                return;
            }
        }
        clientCertificatePath = certificate->text().trimmed();
        pinnedServerText = pinned->text().trimmed();
        pinnedServerFingerprint = useTls ? parseFingerprint(pinnedServerText) : QByteArray();
        if (useTls && !pinnedServerText.isEmpty() && pinnedServerFingerprint.isEmpty()) {
            eraseBytes(authSecret);
            statusBar()->showMessage(tr("The trusted server certificate must be a SHA-256 fingerprint: 64 hex digits"));
            return;
        }
        // A pinned certificate is verified, so it overrides accepting invalid ones.
        allowUnverifiedTls = useTls && insecure->isChecked() && pinnedServerFingerprint.isEmpty();
        eraseBytes(pendingIdentityPem);
        if (useTls && !clientCertificatePath.isEmpty()) {
            QFile file(clientCertificatePath);
            if (!file.open(QIODevice::ReadOnly) || file.size() > 256 * 1024 ||
                (pendingIdentityPem = file.readAll()).isEmpty()) {
                eraseBytes(pendingIdentityPem);
                eraseBytes(authSecret);
                statusBar()->showMessage(tr("Could not read the client certificate file %1").arg(clientCertificatePath));
                return;
            }
        }
        if (authMechanism == "EXTERNAL" && pendingIdentityPem.isEmpty()) {
            statusBar()->showMessage(tr("SASL EXTERNAL requires TLS and a client certificate"));
            return;
        }
        if (allowUnverifiedTls && (authMechanism == "PLAIN" || authMechanism == "SESSION-TOKEN" || onyx->isChecked())) {
            eraseBytes(authSecret);
            eraseBytes(pendingIdentityPem);
            statusBar()->showMessage(tr("Passwords, session tokens and Onyx policy need a verified server certificate"));
            return;
        }
        attachmentMode = static_cast<AttachmentMode>(attachment->currentIndex());
        connectionPort = quint16(port->value());
        registrationServer.clear();
        if (attachmentMode == AttachmentMode::resume &&
            (serverName.compare(savedHost, Qt::CaseInsensitive) != 0 || connectionPort != savedPort || authAccount != savedAccount)) {
            eraseBytes(authSecret);
            statusBar()->showMessage(tr("Resume requires the same TLS host, port and account as the remembered attachment."));
            return;
        }
        connectOnyx = onyx->isChecked();
        connectAttachment = attachmentMode != AttachmentMode::none;
        // A connection you make yourself ends any plan to remake the old one.
        reconnectTimer.stop();
        reconnectAttempt = 0;
        reconnectRooms.clear();
        startConnection();
    }
    // Opens the connection described by the members the Connect dialog set
    // (and a reconnection reuses).
    void startConnection() {
        lastSocketError.reset();
        serverEnded = false;
        currentChannel.clear(); updateTabs();
        setComposerEnabled(false);
        statBytesIn = statBytesOut = statLinesIn = statLinesOut = 0;
        connectedClock.invalidate();
        flood.reset();
        loadFloodSettings();
        pacedLines.clear();
        paceTimer.stop();
        if (!socket) {
            socket = new QTcpSocket(this);
            socket->setReadBufferSize(128 * 1024);
            connect(socket, &QTcpSocket::connected, this, [this] { socketConnected(); });
            connect(socket, &QTcpSocket::readyRead, this, [this] { readServer(); });
            connect(socket,&QTcpSocket::bytesWritten,this,[this](qint64){if(socket && !socket->bytesToWrite())groupQueued=false;});
            connect(socket, &QTcpSocket::disconnected, this, [this] {
                // What a reconnection needs, before the rooms are closed.
                const bool live = registered;
                QStringList open;
                for (const auto& page : pages) if (!page.name.isEmpty()) open.push_back(page.name);
                // closing: this client ended it (Disconnect, or a check that failed).
                const bool dropped = serverEnded || (!closing && lastSocketError &&
                    (*lastSocketError == QAbstractSocket::RemoteHostClosedError || *lastSocketError == QAbstractSocket::NetworkError ||
                     *lastSocketError == QAbstractSocket::SocketTimeoutError));
                if (scripts) scripts->disconnected();
                retireCall();
                const bool truncated = useTls && secureReady && !closing;
                attachmentTimer.stop();
                attachmentMode = AttachmentMode::none;
                armor.reset();
                eraseBytes(plainOut);
                secureReady = handshakePending = false;
                eraseBytes(pendingIdentityPem);
                showTlsIdentity();
                handshakeTimer.stop();
                authTimer.stop();
                eraseBytes(authSecret);
                closeAllRooms();
                registered = joined = false; currentChannel.clear(); updateTabs(); setComposerEnabled(false); roomPolicy.reset();
                session.reset(nickName.toStdString());
                profileRequests.clear(); backdropPairs.reset(); canvas->clearRoomBackdrop(); showBackdropChoice();
                latestRoomTime = pendingReadTime = QDateTime{};
                authenticatedDeviceReview=false; deviceReview->reset();
                groupQueued=false;if(protectedRoom)protectedRoom->reset();clearPrivateTranscript();clearProtectedDraft();
                privateInbox->clearSession();
                historyTimer.stop();
                history = {};
                clearRedactionOwner();
                updateHistoryAction();
                statusBar()->showMessage(truncated ? "ArmorTLS connection ended without close notification"
                                                   : "Disconnected from " + serverName);
                if (closeRequested) QTimer::singleShot(0, this, &QWidget::close);
                else if (dropped && (live || reconnectAttempt > 0)) scheduleReconnect(open);
            });
            connect(socket, &QTcpSocket::errorOccurred, this, [this](QAbstractSocket::SocketError error) {
                lastSocketError = error;
                authTimer.stop();
                eraseBytes(authSecret);
                statusBar()->showMessage("IRC connection error: " + socket->errorString());
            });
        }
        socket->abort();
        queuedRoom.clear();
        roomPolicy.reset(connectOnyx || authMechanism=="SESSION-TOKEN" || attachmentMode != AttachmentMode::none);
        armor = useTls ? std::make_shared<ArmorSession>() : nullptr;
        handshakePending = secureReady = false;
        unverifiedTls = allowUnverifiedTls;
        closing = false;
        closeRequested = false;
        framer.reset();
        eraseBytes(plainOut);
        historyTimer.stop();
        history = {};
        clearRedactionOwner();
        updateHistoryAction();
        statusBar()->showMessage(QString("Resolving %1:%2 (%3)…").arg(serverName).arg(connectionPort).arg(useTls ? "TLS" : "plaintext"));
        // Happy Eyeballs over IPv6 and IPv4, then the socket is adopted.
        if (connector) connector->deleteLater();
        const quint64 attempt = ++connectGeneration;
        connector = new FastConnect(this, serverName, quint16(connectionPort), [this, attempt](qintptr fd, const QString& error) {
            if (attempt != connectGeneration) { if (fd >= 0) QTcpSocket().setSocketDescriptor(fd); return; }
            auto* finished = std::exchange(connector, nullptr);
            const QString route = finished ? finished->route() : QString{};
            if (finished) finished->deleteLater();
            if (fd < 0) {
                handshakeTimer.stop();
                authTimer.stop();
                eraseBytes(authSecret);
                statusBar()->showMessage(tr("IRC connection error: %1").arg(error));
                if (reconnectAttempt > 0) scheduleReconnect({});
                return;
            }
            if (!socket->setSocketDescriptor(fd, QAbstractSocket::ConnectedState)) {
                statusBar()->showMessage(tr("IRC connection error: %1").arg(socket->errorString()));
                return;
            }
            connectionRoute = route;
            socketConnected();
        });
        if (useTls) handshakeTimer.start(30000);
        if (!authMechanism.empty() && connector) authTimer.start(30000);
    }
    // --- making a dropped connection again: after 2, 4, 8 … up to 120
    // seconds, to the rooms that were open. Only a connection the server or
    // the network ended is made again, never one this client closed.
    QTimer reconnectTimer;
    int reconnectAttempt = 0;
    QStringList reconnectRooms;
    bool connectOnyx = false, connectAttachment = false, serverEnded = false;
    std::optional<QAbstractSocket::SocketError> lastSocketError;
    void scheduleReconnect(QStringList rooms) {
        if (closeRequested || reconnectTimer.isActive() || serverName.isEmpty()) return;
        if (connectAttachment || authMechanism == "SESSION-TOKEN") {
            statusBar()->showMessage(tr("Disconnected from %1. Connect again from the Connect button.").arg(serverName));
            return;
        }
        if (!rooms.isEmpty()) reconnectRooms = std::move(rooms);
        const int delay = std::min(120, 2 << std::min(reconnectAttempt, 6));
        ++reconnectAttempt;
        statusBar()->showMessage(tr("Connection to %1 lost; connecting again in %2 seconds").arg(serverName).arg(delay));
        reconnectTimer.start(delay * 1000);
    }
    void reconnect() {
        if (closeRequested || (socket && socket->state() != QAbstractSocket::UnconnectedState)) return;
        if (!authMechanism.empty() && authMechanism != "EXTERNAL") {
            // The password is never kept: ask for it again.
            bool ok = false;
            QString entry = QInputDialog::getText(this, tr("Sign In Again"),
                tr("The connection to %1 was lost. Enter the password for %2 to connect again.")
                    .arg(serverName, QString::fromUtf8(authAccount)), QLineEdit::Password, {}, &ok);
            if (!ok || entry.isEmpty() || reconnectTimer.isActive() ||
                (socket && socket->state() != QAbstractSocket::UnconnectedState)) {
                entry.fill(QChar(0));
                if (!ok || entry.isEmpty()) { reconnectAttempt = 0; statusBar()->showMessage(tr("Not connecting again")); }
                return;
            }
            eraseBytes(authSecret);
            authSecret = entry.toUtf8();
            entry.fill(QChar(0));
        }
        eraseBytes(pendingIdentityPem);
        if (useTls && !clientCertificatePath.isEmpty()) {
            QFile file(clientCertificatePath);
            if (!file.open(QIODevice::ReadOnly) || file.size() > 256 * 1024 || (pendingIdentityPem = file.readAll()).isEmpty()) {
                eraseBytes(pendingIdentityPem);
                eraseBytes(authSecret);
                statusBar()->showMessage(tr("Could not read the client certificate file %1").arg(clientCertificatePath));
                return;
            }
        }
        registered = joined = false;
        session.reset(nickName.toStdString());
        profileRequests.clear();
        registrationServer.clear();
        attachmentMode = AttachmentMode::none;
        startConnection();
    }
    // Binds account features and joins once the account is proven, either at
    // registration or after the two-factor code.
    bool finishRegistration(bool secondFactor) {
        using Auth = ircv3::Capabilities::Auth;
        if (secondFactor)
            authenticatedDeviceReview = capabilities.auth()==Auth::authenticated && verifiedTls() &&
                !registrationServer.empty() && registrationServer.find_first_of("!@ ")==std::string::npos;
        if(protectedRoom && authenticatedDeviceReview)protectedRoom->bind({serverName.toUtf8(),connectionPort,QByteArray::fromStdString(registrationServer),authAccount},nickName.toUtf8());
        QString status = "Registered on " + serverName + " as " + nickName;
        if (capabilities.auth() == Auth::authenticated)
            status += " (account " + QString::fromUtf8(authAccount) + (secondFactor ? ", two-factor)" : ")");
        statusBar()->showMessage(status);
        if (attachmentMode != AttachmentMode::none) {
            if (!beginAttachment(welcomeMessage)) return false;
        } else {
            if (!pendingChannel.isEmpty()) sendRaw("JOIN " + pendingChannel);
            // A connection made again goes back to every room that was open.
            for (const auto& room : std::exchange(reconnectRooms, {}))
                if (room.compare(pendingChannel, Qt::CaseInsensitive) != 0) sendRaw("JOIN " + room);
        }
        reconnectAttempt = 0;
        updateComposerReadiness();
        return true;
    }
    bool canReviewDevices() const {
        return authenticatedDeviceReview && registered && verifiedTls() && roomPolicy.active() && !registrationServer.empty() &&
            capabilities.auth()==ircv3::Capabilities::Auth::authenticated && !authAccount.isEmpty();
    }
    void beginRegistration() {
        if (!socket || registered) return;
        statusBar()->showMessage("Connected to " + serverName + "; registering nickname " + nickName + "…");
        // chghost: a cloak or vhost change arrives as CHGHOST, not as a
        // fake QUIT and JOIN that would walk the character out of the room.
        std::set<std::string> wanted{"batch", "chghost", "draft/chathistory", "draft/message-editing", "echo-message",
                                     "labeled-response", "message-tags", "multi-prefix", "server-time"};
        nickAttempts = 0;
        if (verifiedTls() && !authMechanism.empty())
            wanted.insert({"account-tag", "draft/message-redaction", "draft/read-marker", "onyx/bouncer", "onyx/session-sync"});
        // Passwords try SCRAM first. PLAIN stays as the fallback because Onyx only
        // holds a SCRAM verifier after the account has signed in since a restart.
        const std::string mechanisms = authMechanism == "PLAIN" ? "SCRAM-SHA-512,SCRAM-SHA-256,PLAIN" : authMechanism;
        scram.reset();
        scramFinalAck = identifyPending = false;
        sendRaw(QString::fromStdString(capabilities.begin(std::move(wanted), mechanisms)));
        sendRaw("NICK " + nickName);
        sendRaw("USER " + nickName + " 0 * :" COMIC_CHAT_PRODUCT);
    }
    void failAuthentication(const QString &reason) {
        attachmentTimer.stop();
        authTimer.stop();
        eraseBytes(authSecret);
        if (socket) socket->abort();
        statusBar()->showMessage(reason);
    }
    // Sends one SASL response in 400-byte AUTHENTICATE chunks and wipes it.
    bool sendAuthenticate(QByteArray& raw) {
        QByteArray encoded = raw.toBase64();
        eraseBytes(raw);
        bool ok = true;
        for (qsizetype pos = 0; ok && pos < encoded.size(); pos += 400) {
            QByteArray frame;
            frame.reserve(415);
            frame.append("AUTHENTICATE ").append(encoded.constData() + pos, std::min<qsizetype>(400, encoded.size() - pos));
            frame.append("\r\n");
            ok = writeIrc(frame);
            eraseBytes(frame);
        }
        if (ok && encoded.size() % 400 == 0) ok = sendRaw("AUTHENTICATE +");
        eraseBytes(encoded);
        return ok;
    }
    bool sendAuthPayload() {
        if (!socket || !useTls || !secureReady) return false;
        const std::string& mechanism = capabilities.mechanism();
        if (mechanism == "EXTERNAL")  // the TLS client certificate is the credential
            return armor && !armor->clientFingerprint().isEmpty() && sendRaw("AUTHENTICATE +");
        if (unverifiedTls) return false;
        if (ircv3::Scram::supported(mechanism)) {
            const auto challenge = capabilities.server_data();
            if (!challenge) return false;
            QByteArray raw;
            if (challenge->empty()) {
                if (authSecret.isEmpty()) return false;
                quint32 random[6];
                QRandomGenerator::system()->fillRange(random);
                const QByteArray nonce = QByteArray(reinterpret_cast<const char*>(random), sizeof random).toBase64();
                try {
                    scram = std::make_unique<ircv3::Scram>(mechanism, authAccount.toStdString(),
                        std::string_view(authSecret.constData(), size_t(authSecret.size())), nonce.toStdString());
                } catch (const std::invalid_argument&) { return false; }
                scramAnswered = false;
                raw = QByteArray::fromStdString(scram->client_first());
            } else if (scram && !scramAnswered) {
                auto reply = scram->respond(*challenge);
                if (!reply) return false;
                scramAnswered = true;
                raw = QByteArray::fromStdString(*reply);
            } else {
                // The server must prove it holds this account's verifier.
                const bool proven = scram && scram->verify(*challenge);
                scram.reset();
                if (!proven) return false;
                scramFinalAck = true;
                return sendRaw("AUTHENTICATE +");
            }
            return sendAuthenticate(raw);
        }
        if (authSecret.isEmpty()) return false;
        QByteArray raw;
        raw.reserve(authAccount.size() + authSecret.size() + 2);
        if (mechanism == "PLAIN") raw.append('\0');
        raw.append(authAccount).append('\0').append(authSecret);
        return sendAuthenticate(raw);
    }
    // Onyx accounts with two-factor sign-in finish with IDENTIFY after
    // registration. The prompt runs from the event loop, not inside a read.
    void requestSecondFactor() {
        const auto auth = capabilities.auth();
        if (!socket || socket->state() != QAbstractSocket::ConnectedState || !registered ||
            auth != ircv3::Capabilities::Auth::second_factor || identifyPending) return;
        authTimer.stop();
        if (authSecret.contains(' ')) {
            failAuthentication(tr("Two-factor sign-in sends the password with IDENTIFY, which cannot carry spaces."));
            return;
        }
        const QPointer<QTcpSocket> connection(socket);
        bool ok = false;
        QString code = QInputDialog::getText(this, tr("Two-factor sign-in"),
            tr("Enter the code from your authenticator app for %1:").arg(QString::fromUtf8(authAccount)),
            QLineEdit::Normal, {}, &ok).trimmed();
        if (!connection || connection != socket || socket->state() != QAbstractSocket::ConnectedState ||
            capabilities.auth() != ircv3::Capabilities::Auth::second_factor) return;
        static const QRegularExpression digits(QStringLiteral("^[0-9]{6,8}$"));
        if (!ok || !digits.match(code).hasMatch() || authSecret.isEmpty()) {
            failAuthentication(tr("Two-factor sign-in was cancelled"));
            return;
        }
        QByteArray frame("IDENTIFY ");
        frame.append(authAccount).append(' ').append(authSecret).append(' ').append(code.toLatin1()).append("\r\n");
        eraseBytes(authSecret);
        const bool sent = writeIrc(frame);
        eraseBytes(frame);
        if (!sent) {
            failAuthentication(tr("Could not send the two-factor code"));
            return;
        }
        identifyPending = true;
        authTimer.start(30000);
        statusBar()->showMessage(tr("Checking the two-factor code…"));
    }
    // Only the registration server's own reply to IDENTIFY completes 2FA.
    bool handleSecondFactor(const ircv3::Message& m) {
        if (registrationServer.empty() || m.prefix != registrationServer ||
            m.tags.contains("batch") || m.tags.contains("label")) return false;
        const auto& p = m.parameters;
        const bool toMe = !p.empty() && QString::fromStdString(p[0]).compare(nickName, Qt::CaseInsensitive) == 0;
        if (m.command == "NOTICE" && toMe && p.size() == 2) {
            constexpr std::string_view identified = "You are now identified as ";
            if (p[1].starts_with(identified)) {
                const auto account = QByteArray::fromStdString(p[1].substr(identified.size()));
                if (account.compare(authAccount, Qt::CaseInsensitive) != 0) {
                    failAuthentication(tr("The server signed in a different account"));
                    return true;
                }
                identifyPending = false;
                authTimer.stop();
                capabilities.second_factor_passed();
                finishRegistration(true);
                return true;
            }
            if (p[1].starts_with("FAIL IDENTIFY ")) {
                failAuthentication(tr("The two-factor code was not accepted"));
                return true;
            }
        }
        if ((m.command == "FAIL" && !p.empty() && p[0] == "IDENTIFY") || (m.command == "464" && toMe)) {
            failAuthentication(tr("The two-factor code was not accepted"));
            return true;
        }
        return false;
    }
    enum class AttachmentMode { none, remember, resume };

    static bool validLocalCredential(std::string_view value) {
        const auto validId = [](std::string_view id) {
            return id.size() == 32 && id.find_first_not_of("0123456789abcdef") == id.npos &&
                   id.find_first_not_of('0') != id.npos;
        };
        return validId(value) || (value.size() == 71 && value.starts_with("srm2l.") &&
               value[38] == '.' && validId(value.substr(6, 32)) && validId(value.substr(39)));
    }

    bool beginAttachment(const ircv3::Message& welcome) {
        if (!verifiedTls() || capabilities.auth() != ircv3::Capabilities::Auth::authenticated ||
            welcome.prefix.empty() || welcome.prefix.find_first_of("!@") != welcome.prefix.npos ||
            welcome.parameters.empty() || QString::fromStdString(welcome.parameters.front()).compare(nickName, Qt::CaseInsensitive) != 0) {
            failAuthentication(tr("Onyx session requires authenticated TLS registration."));
            return false;
        }
        attachmentTimer.start(15000);
        if (attachmentMode == AttachmentMode::remember) {
            if (sendRaw("SESSION TOKEN")) return true;
        } else if (registrationServer == savedServer && !attachmentToken.isEmpty()) {
            QByteArray frame("SESSION RESUME ");
            frame.append(attachmentToken).append("\r\n");
            const bool sent = writeIrc(frame);
            eraseBytes(frame);
            if (sent) return true;
        }
        failAuthentication(tr("Could not start the Onyx session request on this server."));
        return false;
    }

    bool handleAttachment(const ircv3::Message& message) {
        if (attachmentMode == AttachmentMode::none || !attachmentTimer.isActive()) return false;
        if ((message.prefix.empty() || message.prefix == registrationServer) &&
            (message.command == "FAIL" || message.command == "WARN") &&
            message.parameters.size() >= 2 && message.parameters.front() == "SESSION") {
            failAuthentication(tr("Onyx declined the session request. Reconnect to retry or start a new connection."));
            return true;
        }
        if (message.prefix != registrationServer || message.command != "NOTICE" || message.parameters.size() != 2 ||
            QString::fromStdString(message.parameters.front()).compare(nickName, Qt::CaseInsensitive) != 0) return false;
        const std::string_view body = message.parameters[1];
        if (body.starts_with("FAIL SESSION ") || body.starts_with("WARN SESSION ") ||
            body.starts_with("SESSION:")) {
            failAuthentication(tr("Onyx declined the session request. Reconnect to retry or start a new connection."));
            return true;
        }
        if (attachmentMode == AttachmentMode::remember && body.starts_with("SESSION TOKEN ")) {
            const auto value = body.substr(14);
            if (!validLocalCredential(value)) {
                failAuthentication(tr("Onyx returned an invalid local attachment credential."));
                return true;
            }
            eraseBytes(attachmentToken);
            attachmentToken = QByteArray(value.data(), qsizetype(value.size()));
            savedHost = serverName;
            savedPort = connectionPort;
            savedAccount = authAccount;
            savedServer = registrationServer;
            attachmentMode = AttachmentMode::none;
            attachmentTimer.stop();
            statusBar()->showMessage(tr("Onyx attachment remembered until exit."));
            if (!pendingChannel.isEmpty()) sendRaw("JOIN " + pendingChannel);
            return true;
        }
        if (attachmentMode != AttachmentMode::resume || !body.starts_with("SESSION RESUME: ")) return false;
        const auto result = body.substr(16);
        if (result != "already attached to this exact session" && result != "already attached to this session" &&
            result != "exact session restored" && result != "exact session reclaimed" &&
            result != "attached to live session" && result != "legacy session state cloned into a new attachment" &&
            result != "legacy session attached as a new attachment") {
            failAuthentication(tr("Onyx returned an unrecognized session result."));
            return true;
        }
        attachmentTimer.stop();
        attachmentMode = AttachmentMode::none;
        updateComposerReadiness();
        statusBar()->showMessage(joined ? tr("Onyx attachment resumed in %1").arg(currentChannel) : tr("Onyx attachment resumed"));
        return true;
    }

    void setComposerEnabled(bool enabled) {
        input->setEnabled(enabled);
        sendButton->setEnabled(enabled);
    }

    void updateComposerReadiness() {
        const bool ready = registered && joined && attachmentMode != AttachmentMode::resume &&
            (roomPolicy.allows_message(currentChannel.toStdString()) || groupRequired());
        setComposerEnabled(ready);
    }

    bool maySendTo(std::string_view channel) {
        if (attachmentMode == AttachmentMode::resume) return false;
        if (roomPolicy.allows_message(channel)) return true;
        const auto reason = !verifiedTls() ? tr("A verified TLS connection is required to send to Onyx rooms") :
            roomPolicy.encryption()==ircv3::RoomEncryption::required ? tr("This room requires end-to-end encryption. Sending is unavailable.") :
            tr("Waiting for the server to verify the room encryption policy");
        statusBar()->showMessage(reason);
        return false;
    }
    bool groupCapable() const {
        return canReviewDevices() && capabilities.enabled("onyx/e2ee") && capabilities.enabled("account-notify") &&
               capabilities.enabled("account-tag") && capabilities.enabled("message-tags");
    }
    bool groupRequired() const {
        return joined && canReviewDevices() && roomPolicy.encryption()==ircv3::RoomEncryption::required;
    }
    bool writeProtected(const QByteArray& line) {
        if(!protectedRoom || !groupCapable() || !groupRequired() || line.size()>8192 ||
           line.contains('\r') || line.contains('\n') || line.contains('\0'))return false;
        const auto parsed=ircv3::parse(line.toStdString());
        if(!parsed || parsed->parameters.empty() || !parsed->prefix.empty() ||
           !protectedRoom->matches(QByteArray::fromStdString(parsed->parameters[0])))return false;
        const bool control=parsed->command=="E2EEGROUP" && parsed->tags.empty() && parsed->parameters.size()>=4 &&
            (parsed->parameters[1]=="commit" || parsed->parameters[1]=="welcome");
        const bool sealed=parsed->command=="PRIVMSG" && parsed->parameters.size()==2 && parsed->parameters[1].starts_with("ONYXROOM1 ") &&
            parsed->tags.size()==1 && parsed->tags.contains("+onyx/e2ee") && parsed->tags.at("+onyx/e2ee")=="mls";
        if(!control&&!sealed)return false;
        if(!writeIrc(line+"\r\n"))return false;
        groupQueued=queuedBytes()>0;return true;
    }
    void clearProtectedDraft(){
        if(!protectedDraft)return;
        input->setPlainText({});input->document()->clearUndoRedoStacks();protectedDraft=false;
    }
    void clearHistoricalTranscript(){
        if(historicalTranscript){delete historicalTranscript;historicalTranscript=nullptr;historicalCanvas=nullptr;}
    }
    void clearPrivateTranscript(){
        clearHistoricalTranscript();
        if(privateTranscript){delete privateTranscript;privateTranscript=nullptr;privateCanvas=nullptr;}
    }
    void displayProtected(const QString& sender,QByteArray& body,const QDateTime& time,const QString& id,bool historical=false){
        auto& view=historical?historicalTranscript:privateTranscript;
        auto& rendered=historical?historicalCanvas:privateCanvas;
        if(!view){
            view=new QDialog(this);view->setAttribute(Qt::WA_DeleteOnClose);view->setWindowTitle((historical?tr("Recovered room history — %1"):tr("Protected conversation — %1")).arg(currentChannel));
            view->resize(720,520);auto* layout=new QVBoxLayout(view);
            auto* scroller=new QScrollArea;rendered=new ComicCanvas;rendered->setObjectName(historical?"historicalCanvas":"protectedCanvas");
            rendered->setAttribute(Qt::WA_TransparentForMouseEvents);rendered->setContextMenuPolicy(Qt::NoContextMenu);
            rendered->beginChannel(nickName);scroller->setWidgetResizable(true);scroller->setWidget(rendered);layout->addWidget(scroller);
        }
        rendered->addWireMessage(sender,{body.constData(),size_t(body.size())},time,id);
        eraseBytes(body);view->show();
    }
    bool sendRaw(const QString &line) { return sendRawBytes(line.toUtf8()); }
    bool sendRawBytes(const QByteArray& bytes) {
        if (!socket || socket->state() != QAbstractSocket::ConnectedState || (useTls && !secureReady)) {
            statusBar()->showMessage("Not connected to an IRC server"); return false;
        }
        if (bytes.contains('\r') || bytes.contains('\n') || bytes.contains('\0') || bytes.size() > 510) {
            statusBar()->showMessage("IRC command is invalid or exceeds the 510-byte line limit"); return false;
        }
        bool roomContent=false;
        if (roomPolicy.active()) {
            std::string_view raw(bytes.constData(),size_t(bytes.size()));
            auto word=[&]() {
                const auto split=raw.find(' ');
                const auto token=raw.substr(0,split);
                if (split==raw.npos) raw={};
                else raw.remove_prefix(split+1);
                return token;
            };
            auto command=word();
            if (command.starts_with('@')) command=word();
            roomContent=command=="PRIVMSG" || command=="NOTICE" || command=="DATA" || command=="WHISPER";
            if (roomContent && !maySendTo(word())) return false;
        }
        // Protected (Onyx) rooms keep their own strict ordering and are not paced.
        const bool paced = pacedCommand(bytes);
        if (paced && flood.settings().pace && !roomPolicy.active() &&
            (!pacedLines.empty() || flood.sendDelay(std::size_t(bytes.size()) + 2).count() > 0)) {
            if (pacedLines.size() >= 200) { statusBar()->showMessage(tr("Too many lines are waiting to be sent")); return false; }
            // No status message: the status bar carries sign-in and room state,
            // and paced lines show up as they go out.
            pacedLines.push_back(bytes);
            if (!paceTimer.isActive()) drainPaced();
            return true;
        }
        // Only what you send uses the allowance; protocol replies do not.
        if (paced) flood.sent(std::size_t(bytes.size()) + 2);
        if (!queuedBytes()) queuedRoom.clear();
        const bool sent=writeIrc(bytes + "\r\n");
        if (sent) ++statLinesOut;
        if (sent && roomContent && queuedBytes()) queuedRoom=currentChannel;
        return sent;
    }
    // Protocol replies and the client's own bookkeeping go at once; what you
    // type (messages, joins, nick changes, /quote) is paced like the server's
    // own flood limit, about one line every two seconds after a short burst.
    static bool pacedCommand(const QByteArray& bytes) {
        QByteArray verb = bytes;
        if (verb.startsWith('@')) verb = verb.mid(verb.indexOf(' ') + 1);
        verb = verb.left(verb.indexOf(' ')).toUpper();
        static const QList<QByteArray> immediate{"PONG", "PING", "CAP", "AUTHENTICATE", "PASS", "USER", "QUIT",
            "CHATHISTORY", "MARKREAD", "TAGMSG", "BATCH", "SESSION", "E2EEKEY", "E2EE", "MLS", "IRCX", "PROP"};
        return !immediate.contains(verb);
    }
    void drainPaced() {
        while (!pacedLines.empty()) {
            const std::size_t bytes = std::size_t(pacedLines.front().size()) + 2;
            const auto wait = flood.sendDelay(bytes);
            if (wait.count() > 0) { paceTimer.start(int(wait.count()) + 5); return; }
            if (!socket || closing || socket->state() != QAbstractSocket::ConnectedState) { pacedLines.clear(); return; }
            const QByteArray line = pacedLines.front();
            pacedLines.pop_front();
            flood.sent(bytes);
            if (writeIrc(line + "\r\n")) ++statLinesOut;
        }
    }
    // Incoming flood protection. Joins, parts and nick changes are counted
    // (the room still tracks them); flooded messages and CTCP are dropped.
    bool floodBlocked(const ircv3::Message& message) {
        const auto bang = message.prefix.find('!');
        if (bang == std::string::npos || ircv3::encrypted_room_message(message)) return false;
        const std::string who = message.prefix.substr(0, bang);
        if (QString::fromStdString(who).compare(nickName, Qt::CaseInsensitive) == 0) return false;
        const std::string userhost = message.prefix.substr(bang + 1);
        const auto& verb = message.command;
        comic_flood::Event event;
        std::string text;
        if ((verb == "PRIVMSG" || verb == "NOTICE") && message.parameters.size() >= 2) {
            text = message.parameters.back();
            event = text.starts_with('\001') && !text.starts_with("\001ACTION ") ? comic_flood::Event::ctcp
                                                                                    : comic_flood::Event::message;
        } else if (verb == "JOIN") event = comic_flood::Event::join;
        else if (verb == "PART" || verb == "QUIT") event = comic_flood::Event::part;
        else if (verb == "NICK" && !message.parameters.empty()) { event = comic_flood::Event::nick; text = message.parameters[0]; }
        else return false;
        const auto verdict = flood.incoming(event, who, userhost, text);
        if (verdict.ignoredNow)
            serverReply(tr("Flood protection: ignoring %1 (%2) for %3 minutes for flooding with %4. /unignore %2 lets them back.")
                            .arg(QString::fromStdString(verdict.mask), QString::fromStdString(who))
                            .arg(flood.settings().ignoreMinutes).arg(QString::fromStdString(verdict.reason)));
        return verdict.drop && (event == comic_flood::Event::message || event == comic_flood::Event::ctcp);
    }
    bool floodCommand(const QString& name, const QString& rest) {
        for (const auto& reply : comic_flood::command(flood, name.toStdString(), rest.toStdString()))
            serverReply(QString::fromStdString(reply));
        saveFloodSettings();
        input->clear();
        return true;
    }
    // Flood settings live in one line ("chat/flood"); before there was one,
    // only on or off was kept.
    void loadFloodSettings() {
        QSettings stored;
        if (stored.contains("chat/flood")) {
            flood.settings() = comic_flood::load(stored.value("chat/flood").toString().toStdString());
        } else {
            flood.settings() = {};
            flood.settings().enabled = stored.value("chat/floodProtection", true).toBool();
        }
    }
    void showFloodDialog() {
        FloodDialog dialog(this, flood);
        if (dialog.exec() == QDialog::Accepted) saveFloodSettings();
    }
    void showScriptsDialog() {
        if (!scripts) return;
        ScriptsDialog dialog(this, *scripts);
        dialog.exec();
    }
    void saveFloodSettings() {
        QSettings stored;
        stored.setValue("chat/flood", QString::fromStdString(comic_flood::save(flood.settings())));
        stored.remove("chat/floodProtection");
    }
    bool queueArmor(const ArmorSession::Result &result) {
        if (result.error.isEmpty()) return queueWire(result.wire);
        socket->abort();
        statusBar()->showMessage("ArmorTLS failed: " + result.error);
        return false;
    }
    bool queueWire(QByteArrayView data) {
        if (data.empty()) return true;
        constexpr qint64 maxPending = 256 * 1024;
        const bool full = data.size() > maxPending - socket->bytesToWrite();
        if (!full && socket->write(data.data(), data.size()) == data.size()) {
            statBytesOut += std::uint64_t(data.size());
            return true;
        }
        socket->abort();
        statusBar()->showMessage(full ? "IRC output queue limit exceeded" : "Could not queue IRC data: " + socket->errorString());
        return false;
    }
    bool writeIrc(QByteArrayView data) {
        if (closing) return false;
        if (useTls && outBatch > 0) {
            // While handling a read, lines wait here and are sealed together.
            if (!secureReady) return false;
            if (plainOut.size() + data.size() > 64 * 1024 && !flushOut()) return false;
            plainOut.append(data.data(), data.size());
            return true;
        }
        if (useTls) return secureReady && queueArmor(armor->send(data));
        return queueWire(data);
    }
    // Seals the waiting lines as one TLS batch and hands it to the socket.
    bool flushOut() {
        if (plainOut.isEmpty()) return true;
        QByteArray batch;
        batch.swap(plainOut);
        const bool live = !closing && secureReady && armor && socket && socket->state() == QAbstractSocket::ConnectedState;
        const bool ok = live && queueArmor(armor->send(batch));
        eraseBytes(batch);
        return ok;
    }
    // What is waiting to go out, counting lines not yet sealed: the room
    // policy and protected-room checks see the same queue as without batching.
    qint64 queuedBytes() {
        flushOut();
        return socket ? socket->bytesToWrite() : 0;
    }
    struct OutputBatch {
        explicit OutputBatch(ChatWindow* window) : window(window) { ++window->outBatch; }
        ~OutputBatch() { if (--window->outBatch == 0) window->flushOut(); }
        OutputBatch(const OutputBatch&) = delete;
        OutputBatch& operator=(const OutputBatch&) = delete;
        ChatWindow* window;
    };
    void closeConnection() {
        if (closing) return;
        flushOut();  // lines already written go before close_notify
        retireCall();
        resetMessaging();
        closing = true;
        if (useTls && secureReady && !queueArmor(armor->close())) return;
        socket->disconnectFromHost();
        const auto closingSession = ++closeSerial;
        QTimer::singleShot(3000, this, [this, closingSession] {
            if (!socket || !closing || closeSerial != closingSession) return;
            if (socket->state() != QAbstractSocket::UnconnectedState) socket->abort();
            if (closeRequested) close();
        });
    }
    bool historyAvailable() const {
        return registered && joined && capabilities.enabled("batch") &&
               capabilities.enabled("server-time") && capabilities.enabled("message-tags") &&
               capabilities.enabled("draft/chathistory");
    }
    bool sendPrivate(const QString& recipient, const QString& words) {
        const auto target = recipient.trimmed();
        const auto nick = target.toUtf8();
        if (!isPrivateTarget(std::string_view(nick.constData(), size_t(nick.size())))) {
            privateInbox->showFeedback(tr("Enter one IRC nickname."));
            return false;
        }
        if (!registered || closing || !socket || socket->state() != QAbstractSocket::ConnectedState ||
            attachmentMode == AttachmentMode::resume || (roomPolicy.active() && !verifiedTls())) {
            privateInbox->showFeedback(tr("Connect before sending a private message. Onyx requires verified TLS."));
            return false;
        }
        const auto body = words.toUtf8();
        if (body.trimmed().isEmpty() || body.contains('\0') || body.contains('\r') || body.contains('\n') ||
            nick.size() + body.size() + 10 > 510) {
            privateInbox->showFeedback(tr("Enter a message that fits on one IRC line (510 bytes)."));
            return false;
        }
        // This writer accepts exactly one validated nickname. Room and status targets
        // continue through sendRawBytes and its independent room-encryption policy.
        if (!writeIrc("PRIVMSG " + nick + " :" + body + "\r\n")) {
            privateInbox->showFeedback(tr("Could not queue the private message."));
            return false;
        }
        if (!capabilities.enabled("echo-message") && target.compare(nickName, Qt::CaseInsensitive) != 0) {
            QString display = words;
            comic_text::parse(display);
            privateInbox->append(nickName, target, display, target, {}, {}, false);
        }
        privateInbox->showFeedback(tr("Queued private message for %1").arg(target));
        return true;
    }

    static bool isPrivateTarget(std::string_view nick) {
        constexpr std::string_view nickStart = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ[]\\`_^{}|";
        return !nick.empty() && nickStart.find(nick.front()) != nickStart.npos &&
            std::all_of(nick.begin() + 1, nick.end(), [&](char c) {
                return nickStart.find(c) != nickStart.npos || (c >= '0' && c <= '9') || c == '-';
            });
    }
    bool accountCapability(std::string_view name) const {
        return verifiedTls() && capabilities.auth() == ircv3::Capabilities::Auth::authenticated && capabilities.enabled(name);
    }
    void clearRedactionOwner() {
        history.clear_redactions();
        redactionCache.clear();
        redactionBound=redactionReadError=confirmedRedactionLogin=false;
        redactionServer.clear();
        redactionAccount.clear();
    }
    void observeRedactionLogin(const ircv3::Message& m) {
        if (registered || !verifiedTls() || capabilities.auth()!=ircv3::Capabilities::Auth::result ||
            m.tags.contains("batch") || m.tags.contains("label") || m.prefix.empty() ||
            m.prefix.find_first_of("!@ ")!=std::string::npos || m.parameters.empty()) return;
        if (m.command=="900") {
            redactionServer.clear();
            redactionAccount.clear();
            confirmedRedactionLogin=false;
        }
        const auto target=QByteArray::fromStdString(m.parameters.front());
        if (target!="*" && target.compare(nickName.toUtf8(),Qt::CaseInsensitive)!=0) return;
        if (m.command=="900" && m.parameters.size()>=3) {
            const auto account=QByteArray::fromStdString(m.parameters[2]);
            if (!account.isEmpty() && account.compare(authAccount,Qt::CaseInsensitive)==0) {
                redactionServer=m.prefix;
                redactionAccount=account;
            }
        } else if (m.command=="903" && m.prefix==redactionServer) confirmedRedactionLogin=true;
    }
    bool canMarkRead() const {
        return registered && joined && latestRoomTime.isValid() && accountCapability("draft/read-marker");
    }
    void recordRoomTime(const QDateTime& when) {
        if (when.isValid() && (!latestRoomTime.isValid() || when > latestRoomTime)) latestRoomTime = when;
        markReadAction->setEnabled(canMarkRead());
    }
    void updateHistoryAction() {
        markReadAction->setEnabled(canMarkRead());
        historyAction->setEnabled(historyAvailable() && history.can_request());
    }
    void requestHistory() {
        if (!historyAvailable()) return;
        const auto request = history.request(capabilities.enabled("labeled-response"));
        if (!request) return;
        if (sendRaw(QString::fromStdString(*request))) historyTimer.start(15000);
        else history.cancel();
        updateHistoryAction();
    }
    void startHandshakeWork(QByteArray bytes) {
        handshakePending = true;
        const auto session = armor;
        auto promise = std::make_shared<QPromise<ArmorSession::Result>>();
        auto *watcher = new QFutureWatcher<ArmorSession::Result>(this);
        connect(watcher, &QFutureWatcher<ArmorSession::Result>::finished, this, [this, watcher, session] {
            watcher->deleteLater();
            if (armor != session || !socket || socket->state() != QAbstractSocket::ConnectedState) return;
            handshakePending = false;
            if (consumeArmor(watcher->result())) readServer();
        });
        promise->start();
        watcher->setFuture(promise->future());
        static ArmorHandshakePool workers;
        auto options = std::make_shared<ArmorSession::Options>();
        if (bytes.isEmpty()) {
            options->identityPem = std::exchange(pendingIdentityPem, {});
            // A pin replaces the CA check; consumeArmor compares the fingerprint.
            options->allowUnverified = unverifiedTls || !pinnedServerFingerprint.isEmpty();
        }
        workers.start([session, promise, options, bytes = std::move(bytes), host = serverName] {
            promise->addResult(bytes.isEmpty() ? session->start(host, *options) : session->receive(bytes));
            eraseBytes(options->identityPem);
            promise->finish();
        });
    }
    static QString hexFingerprint(const QByteArray &digest) {
        return QString::fromLatin1(digest.toHex(':').toUpper());
    }
    // Accepts 64 hex digits, optionally separated by colons, spaces or dashes.
    static QByteArray parseFingerprint(QString text) {
        text.remove(QRegularExpression(QStringLiteral("[\\s:-]")));
        if (text.size() != 64 || text.contains(QRegularExpression(QStringLiteral("[^0-9A-Fa-f]")))) return {};
        return QByteArray::fromHex(text.toLatin1());
    }
    void showTlsIdentity() {
        if (!tlsIdentity) {
            tlsIdentity = new QLabel(this);
            tlsIdentity->setObjectName("tlsIdentity");
            tlsIdentity->setTextInteractionFlags(Qt::TextSelectableByMouse);
            statusBar()->addPermanentWidget(tlsIdentity);
        }
        if (!armor || !secureReady) { tlsIdentity->clear(); tlsIdentity->setToolTip({}); tlsIdentity->hide(); return; }
        QStringList tip;
        const auto peer = armor->peerFingerprint();
        const auto client = armor->clientFingerprint();
        if (unverifiedTls) {
            tlsIdentity->setText(tr("<b style='color:#b00020'>TLS not verified</b>"));
            tip << tr("The server certificate was NOT checked. Anyone on the network path could be "
                      "impersonating this server. Compare this SHA-256 fingerprint with one the server "
                      "operator gave you:") << hexFingerprint(peer);
        } else if (!pinnedServerFingerprint.isEmpty()) {
            tlsIdentity->setText(tr("TLS verified (trusted certificate)"));
            tip << tr("The server presented the trusted certificate with SHA-256:") << hexFingerprint(peer);
        } else {
            tlsIdentity->setText(tr("TLS verified"));
            if (!peer.isEmpty()) tip << tr("Server certificate SHA-256:") << hexFingerprint(peer);
        }
        if (armor->postQuantum()) tlsIdentity->setText(tlsIdentity->text() + tr(" · post-quantum"));
        if (const auto protection = armor->protection(); !protection.isEmpty()) tip.prepend(protection);
        if (!client.isEmpty()) {
            tlsIdentity->setText(tlsIdentity->text() + tr(" · client certificate"));
            tip << tr("Client certificate SHA-256 (CertFP):") << hexFingerprint(client);
        }
        tlsIdentity->setToolTip(tip.join('\n'));
        tlsIdentity->show();
        if (unverifiedTls)
            statusBar()->showMessage(tr("Warning: %1 presented a certificate that was not verified (SHA-256 %2). "
                                        "Onyx security features are off for this connection. To trust this server, "
                                        "enter the fingerprint under Trusted server certificate.")
                                         .arg(serverName, hexFingerprint(peer)), 15000);
    }
    bool consumeArmor(const ArmorSession::Result &result) {
        if (!queueArmor(result)) return false;
        if (!secureReady && result.ready) {
            if (!pinnedServerFingerprint.isEmpty() && armor->peerFingerprint() != pinnedServerFingerprint) {
                const auto presented = hexFingerprint(armor->peerFingerprint());
                socket->abort();
                statusBar()->showMessage(tr("%1 presented a different certificate than the trusted one (SHA-256 %2). "
                                            "The connection was closed.").arg(serverName, presented));
                return false;
            }
            secureReady = true;
            handshakeTimer.stop();
            if (!result.peerClosed && !closing) beginRegistration();
            showTlsIdentity();
        }
        if (!result.plain.isEmpty() && !consumeIrc(result.plain)) return false;
        if (result.peerClosed) { serverEnded = true; closeConnection(); return false; }
        return socket->state() == QAbstractSocket::ConnectedState;
    }
    bool consumeIrc(QByteArrayView bytes) {
        std::vector<std::string> lines;
        if (!framer.append({bytes.data(), std::size_t(bytes.size())}, lines)) {
            socket->abort();
            statusBar()->showMessage("Invalid IRC line framing");
            return false;
        }
        processLines(lines);
        return socket->state() == QAbstractSocket::ConnectedState;
    }
    void readServer() {
        // Replies to everything in this read leave as one TLS batch.
        OutputBatch batch(this);
        while (!handshakePending && socket->bytesAvailable() > 0) {
            // Large reads: one decrypt call and one framing pass for a busy burst.
            auto bytes = socket->read(64 * 1024);
            if (bytes.isEmpty()) return;
            statBytesIn += std::uint64_t(bytes.size());
            if (useTls && !secureReady) {
                if (armor && !closing) startHandshakeWork(std::move(bytes));
                return;
            }
            if (useTls ? !consumeArmor(armor->receive(bytes)) : !consumeIrc(bytes)) return;
        }
    }
    void processLines(const std::vector<std::string> &lines) {
        statLinesIn += lines.size();
        for (const auto &line : lines) {
            const auto parsed = ircv3::parse(line);
            if (!parsed) continue;
            const auto &message = *parsed;
            if (capabilities.absorbs(message)) continue;
            if (identifyPending && handleSecondFactor(message)) {
                if (!socket || socket->state() == QAbstractSocket::UnconnectedState) return;
                continue;
            }
            observeRedactionLogin(message);
            if (message.command=="005" && (!registered || message.prefix!=registrationServer ||
                message.tags.contains("batch") || message.tags.contains("label"))) continue;
            if (message.command=="005")
                for (const auto& token : message.parameters)
                    if (token.starts_with("NETWORK=")) { networkName = QString::fromStdString(token.substr(8)); updateTabs(); }
            const bool bouncer = accountCapability("onyx/bouncer") && capabilities.enabled("batch") &&
                                 capabilities.enabled("message-tags") && capabilities.enabled("server-time");
            const auto replay = history.receive(message, bouncer);
            using Kind = ircv3::HistoryResult::Kind;
            if (replay.kind != Kind::live) {
                if (replay.kind == Kind::invalid) {
                    socket->abort();
                    statusBar()->showMessage("Invalid IRC batch framing");
                    return;
                }
                if (replay.kind == Kind::page || replay.kind == Kind::rewind || replay.kind == Kind::failed) {
                    if (replay.kind != Kind::rewind) historyTimer.stop();
                    if (redactionReadError && replay.kind!=Kind::failed) {
                        statusBar()->showMessage(tr("History hidden because the local moderation cache could not be read."));
                        updateHistoryAction();
                        continue;
                    }
                    if (replay.kind == Kind::failed) statusBar()->showMessage(QString::fromStdString(replay.detail));
                    else {
                        canvas->prependHistory(replay.entries);
                        if(protectedRoom){
                            for(const auto& entry:replay.entries)if(entry.sealed)protectedRoom->remember(*entry.sealed,true);
                            protectedRoom->openStored();
                        }
                        for (const auto& entry : replay.entries)
                            recordRoomTime(QDateTime::fromString(QString::fromStdString(entry.time), Qt::ISODateWithMs));
                        if (replay.kind == Kind::rewind && !replay.entries.empty())
                            statusBar()->showMessage(tr("Received missed messages for %1").arg(currentChannel));
                    }
                    updateHistoryAction();
                }
                continue;
            }
            if (joined && authenticatedDeviceReview && accountCapability("draft/message-redaction") && capabilities.enabled("message-tags") &&
                history.accept_redaction(message, registrationServer)) {
                const auto& id=message.parameters[1];
                if (redactionBound && !redactionCache.remember(QByteArray::fromStdString(history.redaction_room_key()),
                        QByteArray::fromStdString(id)))
                    statusBar()->showMessage(tr("Message removed for this connection. The local moderation cache could not be updated."));
                const auto key=QString::fromStdString(id);
                canvas->redactMessage(key);
                if(privateCanvas)privateCanvas->redactMessage(key);
                if(historicalCanvas)historicalCanvas->redactMessage(key);
                if(protectedRoom)protectedRoom->discardMessage(id);
                continue;
            }
            if (registered && (((message.command=="901" || message.command=="900") && message.prefix==registrationServer) ||
                (message.command=="ACCOUNT" && QString::fromStdString(message.prefix).section('!',0,0).compare(nickName,Qt::CaseInsensitive)==0))) {
                authenticatedDeviceReview=false; deviceReview->reset();
                clearRedactionOwner();
                if(protectedRoom)protectedRoom->reset();clearPrivateTranscript();clearProtectedDraft();
            } else if (canReviewDevices() && (!protectedRoom || !protectedRoom->listing())) deviceReview->receive(message,nickName.toStdString());
            if(registered && message.command=="CAP" && message.prefix!=registrationServer)continue;
            const bool hadHistory = historyAvailable();
            for (const auto& reply : capabilities.receive(message)) {
                if (!sendRaw(QString::fromStdString(reply))) {
                    socket->abort();
                    return;
                }
            }
            const auto oldPolicy=roomPolicy.encryption();
            const auto policyReply=roomPolicy.receive(message,useTls && verifiedTls(),nickName.toStdString());
            if (!queuedBytes()) queuedRoom.clear();
            if (!queuedRoom.isEmpty() && !roomPolicy.allows_message(queuedRoom.toStdString())) {
                socket->abort();
                statusBar()->showMessage(tr("Room policy changed while a message was waiting to send. Disconnected."));
                return;
            }
            if (policyReply) sendRaw(QString::fromStdString(*policyReply));
            if (oldPolicy != roomPolicy.encryption()) {
                if (roomPolicy.encryption() == ircv3::RoomEncryption::required && !input->document()->isEmpty())
                    protectedDraft = true;
                if (protectedDraft && input->document()->isEmpty() && roomPolicy.allows_message(currentChannel.toStdString()))
                    clearProtectedDraft();
            }
            updateComposerReadiness();
            if (joined && announcedSelf.isEmpty()) announceCharacter(currentChannel);  // once the room allows it
            if(protectedRoom){
                if(!queuedBytes())groupQueued=false;
                if(oldPolicy!=roomPolicy.encryption()){protectedRoom->policyChanged();if(!groupRequired())clearPrivateTranscript();}
                protectedRoom->observe(message);
                if(socket->state()==QAbstractSocket::UnconnectedState)return;
            }
#ifdef COMIC_CHAT_MULTIMEDIA
            if (mediaCall) {
                const auto owner = QString::fromStdString(message.prefix).section('!',0,0);
                const bool changedAccount = ((message.command=="900" || message.command=="901") && message.prefix==registrationServer) ||
                    (message.command=="ACCOUNT" && owner.compare(nickName,Qt::CaseInsensitive)==0);
                if (!canCall(currentChannel) || changedAccount) retireCall();
                else mediaCall->receive(message);
            }
#endif
            using Auth = ircv3::Capabilities::Auth;
            if (capabilities.auth() == Auth::failed) {
                failAuthentication("Account authentication failed");
                return;
            }
            if (capabilities.auth() == Auth::payload) {
                if (!sendAuthPayload()) {
                    failAuthentication("Could not send account authentication over TLS");
                    return;
                }
                capabilities.payload_sent(std::exchange(scramFinalAck, false));
            }
            if (capabilities.auth() == Auth::authenticated && !identifyPending) {
                authTimer.stop();
                eraseBytes(authSecret);
            }
            if (hadHistory && !historyAvailable()) {
                history.cancel();
                historyTimer.stop();
            }
            if (hadHistory != historyAvailable() || message.command == "CAP") updateHistoryAction();
            auto parameter = [&message](size_t index) {
                if (index >= message.parameters.size()) return QString();
                const auto &value = message.parameters[index];
                return QString::fromUtf8(value.data(), qsizetype(value.size()));
            };
            const QString command = QString::fromLatin1(message.command.data(), qsizetype(message.command.size())).toUpper();
            if (handleAttachment(message)) {
                if (socket->state() == QAbstractSocket::UnconnectedState) return;
                continue;
            }
            // Membership and naming transitions come from the portable session;
            // this window only renders them.
            using SessionKind = ircv3::Session::Change::Kind;
            const auto change = session.receive(message);
            const auto who = QString::fromStdString(change.who);
            if (floodBlocked(message)) continue;
            // Scripts see every line; a ^ handler can keep a message off screen.
            if (scripts && scripts->incoming(line)) continue;
            if (!socket || socket->state() == QAbstractSocket::UnconnectedState) return;
            if (command == "PING") {
                if (!message.parameters.empty()) sendRaw("PONG :" + parameter(message.parameters.size() - 1));
            } else if (command == "001" && !registered) {
                registered = true;
                monitorSupported = monitorSent = false;
                watchOnline.clear();
                awayNow = false;
                if (awayAction) awayAction->setChecked(false);
                // Sign-in lines are not counted against the sending allowance:
                // the burst is yours for joining and talking.
                flood.restartPacing();
                connectedClock.start();
                if (change.kind == SessionKind::registered) nickName = QString::fromStdString(session.nick());
                registrationServer = message.prefix;
                welcomeMessage = message;
                authenticatedDeviceReview = capabilities.auth()==Auth::authenticated && verifiedTls() &&
                    !registrationServer.empty() && registrationServer.find_first_of("!@ ")==std::string::npos;
                if (authenticatedDeviceReview && confirmedRedactionLogin && registrationServer==redactionServer &&
                    !message.tags.contains("label") && !message.tags.contains("batch") &&
                    parameter(0).compare(nickName,Qt::CaseInsensitive)==0) {
                    redactionBound=true;
                    redactionReadError=!redactionCache.bind(serverName.toUtf8(),connectionPort,
                        QByteArray::fromStdString(registrationServer),redactionAccount);
                    history.set_redaction_lookup([this](const std::string& room,std::string_view id) {
                        return redactionCache.contains(QByteArray::fromStdString(room),QByteArray::fromRawData(id.data(),qsizetype(id.size())));
                    });
                }
                if (capabilities.auth() == Auth::second_factor) {
                    statusBar()->showMessage(tr("Registered on %1 as %2; waiting for the two-factor code").arg(serverName, nickName));
                    QMetaObject::invokeMethod(this, [this] { requestSecondFactor(); }, Qt::QueuedConnection);
                } else if (!finishRegistration(false)) return;
            } else if (command == "MARKREAD" && accountCapability("draft/read-marker") &&
                       (message.prefix.empty() || message.prefix == registrationServer) && message.parameters.size() == 2 &&
                       isPrivateTarget(message.parameters[0]) && parameter(1).startsWith("timestamp=")) {
                const auto marker = QDateTime::fromString(parameter(1).mid(10), Qt::ISODateWithMs);
                if (marker.isValid()) privateInbox->markThrough(parameter(0), marker);
            } else if (command == "MARKREAD" && pendingReadTime.isValid() && accountCapability("draft/read-marker") &&
                       (message.prefix.empty() || message.prefix == registrationServer) && message.parameters.size() == 2 &&
                       parameter(0).compare(currentChannel, Qt::CaseInsensitive) == 0 && parameter(1).startsWith("timestamp=")) {
                const auto marker = QDateTime::fromString(parameter(1).mid(10), Qt::ISODateWithMs);
                if (marker.isValid() && marker >= pendingReadTime) {
                    pendingReadTime = {};
                    statusBar()->showMessage(tr("Marked %1 as read").arg(currentChannel));
                }
            } else if (command == "DATA" && message.parameters.size()==3 && parameter(1)=="CCUDI1") {
                if (auto* view = roomView(parameter(0)))
                    view->canvas->displayData(QString::fromStdString(message.prefix).section('!',0,0),message.parameters[2]);
            } else if ((command == "PRIVMSG" || command == "NOTICE") && message.parameters.size() == 2 &&
                       message.prefix.find('!') != std::string::npos && message.prefix.find('@') != std::string::npos &&
                       isPrivateTarget(message.parameters[0])) {
                const QString sender = QString::fromStdString(message.prefix).section('!', 0, 0);
                const QString target = parameter(0);
                const bool fromMe = sender.compare(nickName, Qt::CaseInsensitive) == 0;
                const bool toMe = target.compare(nickName, Qt::CaseInsensitive) == 0;
                if (!fromMe && !toMe && !accountCapability("onyx/session-sync")) continue;

                const bool accountTags = capabilities.enabled("account-tag");
                const auto senderAccount = message.tags.find("account");
                const bool fromSibling = accountTags && senderAccount != message.tags.end() && senderAccount->second &&
                    QString::fromStdString(*senderAccount->second).compare(QString::fromUtf8(authAccount), Qt::CaseInsensitive) == 0;
                const bool outgoing = fromMe || fromSibling;
                QString peer;
                if (outgoing) peer = target;
                else if (toMe || accountTags) peer = sender;
                if (command == "PRIVMSG" && privateComicData(sender, message.parameters[1], !outgoing && toMe)) continue;
                QString text = QString::fromStdString(ircv3::display_room_message(message));
                comic_text::parse(text);
                const auto id = message.tags.find("msgid");
                const auto time = message.tags.find("time");
                privateInbox->append(sender, target, text, peer,
                    id != message.tags.end() && id->second ? QString::fromStdString(*id->second) : QString{},
                    time != message.tags.end() && time->second ? QDateTime::fromString(QString::fromStdString(*time->second), Qt::ISODateWithMs) : QDateTime{},
                    !outgoing);
                if (!outgoing) {
                    statusBar()->showMessage(tr("Private message from %1").arg(sender));
                    if (QSettings().value("notify/private", true).toBool())
                        alertUser(tr("Private message from %1").arg(sender), text);
                }
            } else if (command == "PRIVMSG") {
                if (message.parameters.size() < 2) continue;
                // STATUSMSG: PRIVMSG @#room reaches the room's operators.
                const QString target = QString::fromStdString(std::string(session.syntax().status_target(message.parameters[0])));
                const QString who = QString::fromUtf8(message.prefix.data(), qsizetype(message.prefix.size())).section('!', 0, 0);
                if (!currentChannel.isEmpty() && (target.compare(currentChannel, Qt::CaseInsensitive) == 0 || (protectedRoom && protectedRoom->matches(target.toUtf8())))) {
                    QDateTime timestamp;
                    const auto time = message.tags.find("time");
                    if (capabilities.enabled("server-time") && time != message.tags.end() && time->second)
                        timestamp = QDateTime::fromString(QString::fromStdString(*time->second), Qt::ISODateWithMs);
                    recordRoomTime(timestamp);
                    const auto id = message.tags.find("msgid");
                    noteTyping(who, QStringLiteral("done"));
                    // Onyx delivers an edit as the new text under the original msgid.
                    const auto editOf = message.tags.find("+draft/edit");
                    if (editOf != message.tags.end() && editOf->second && capabilities.enabled("message-tags")) {
                        if (!ircv3::encrypted_room_message(message) && !groupRequired())
                            canvas->editMessage(QString::fromStdString(*editOf->second), who, message.parameters[1]);
                        continue;
                    }
                    if(id!=message.tags.end() && id->second && history.redacted(*id->second))continue;
                    const QString msgid = capabilities.enabled("message-tags") && id != message.tags.end() && id->second
                        ? QString::fromStdString(*id->second) : QString{};
                    QString edition;
                    if (who.compare(nickName,Qt::CaseInsensitive)==0 && !poseEchoes.empty()) {
                        const auto& payload=message.parameters[1];
                        const auto digest=QCryptographicHash::hash(QByteArrayView(payload.data(),qsizetype(payload.size())),QCryptographicHash::Sha256);
                        const auto found=std::find_if(poseEchoes.begin(),poseEchoes.end(),[&](const auto& pending){return pending.first==digest;});
                        if (found!=poseEchoes.end()) {edition=found->second; poseEchoes.erase(found);}
                    }
                    if(protectedRoom && ircv3::encrypted_room_message(message)){
#ifdef COMIC_CHAT_GROUP_ACCEPTANCE
                        if(std::exchange(simulateMissedDelivery,false))continue;
                        if(beforeProtectedDelivery){auto callback=std::exchange(beforeProtectedDelivery,{});callback();}
#endif
                        auto decoded=protectedRoom->open(message);
                        if(!decoded.isEmpty())displayProtected(who,decoded,timestamp,msgid);
                    }
                    const auto displayed=groupRequired()?std::string("[Encrypted room message]"):ircv3::display_room_message(message);
                    if (comic_data::is_backdrop(displayed)) {
                        const auto backdrop=comic_data::backdrop_of(displayed);
                        if (backdrop && !backdrop->empty() && who.compare(nickName,Qt::CaseInsensitive)!=0 &&
                            session.is_operator(who.toStdString()) &&
                            backdropPairs.fresh(who.toCaseFolded().toStdString(),displayed,*backdrop))
                            applyRoomBackdrop(activePage,who,QString::fromStdString(*backdrop));
                        continue;
                    }
                    if (displayed.starts_with("# Appears as ") && who.compare(nickName,Qt::CaseInsensitive)!=0 &&
                        !comicPeers.contains(who.toCaseFolded()) && comicPeers.size()<4096) {
                        comicPeers.insert(who.toCaseFolded());
                        announceCharacter(who);
                    }
                    canvas->addWireMessage(who,displayed,timestamp,msgid,edition);
                    if (who.compare(nickName, Qt::CaseInsensitive) != 0 && !message.tags.contains("batch") &&
                        QSettings().value("notify/mentions", true).toBool()) {
                        const QString said = QString::fromStdString(displayed);
                        if (mentionsMe(said)) alertUser(tr("%1 in %2").arg(who, currentChannel), said);
                    }
                    const auto replyTo = message.tags.find("+draft/reply");
                    if (!msgid.isEmpty() && replyTo != message.tags.end() && replyTo->second)
                        textView->setReply(msgid, QString::fromStdString(*replyTo->second));
                    scrollTranscript();
                } else if (const int at = pageOf(target); at >= 0) {
                    backgroundMessage(at, who, message);
                }
            } else if (command == "TAGMSG") {
                if (message.parameters.empty() || currentChannel.isEmpty() || !capabilities.enabled("message-tags") ||
                    parameter(0).compare(currentChannel, Qt::CaseInsensitive) != 0) continue;
                receiveRoomTags(QString::fromStdString(message.prefix).section('!', 0, 0), message);
            } else if (command == "JOIN") {
                // Each room joined gets a tab; joining one brings it to the front.
                if (change.kind == SessionKind::joined) {
                    const QString channel = QString::fromStdString(change.room);
                    if (change.changed) {
                        openRoom(channel);
                        comicPeers.clear();
                        announceCharacter(channel);
                    } else if (const int at = pageOf(channel); at >= 0) {
                        activateRoom(at);
                    }
                    statusBar()->showMessage("Joined " + channel + " on " + serverName);
                    updateComposerReadiness();
                } else if (change.kind == SessionKind::member_joined) {
                    if (const int at = pageOf(QString::fromStdString(change.room)); at >= 0) {
                        auto& page = pages[at];
                        page.canvas->joinUser(who);
                        page.canvas->addMessage(who, "joined " + page.name);
                        page.text->event(TextTranscript::Kind::join, who, {}, page.name);
                        if (at == activePage) scrollTranscript();
                    }
                }
            } else if (command=="353") {
                if (auto* view = roomView(QString::fromStdString(change.room)))
                    for (const auto& member : change.members) view->canvas->joinUser(QString::fromStdString(member));
            } else if (command=="NICK" && change.kind == SessionKind::renamed) {
                const QString renamed = QString::fromStdString(change.name);
                for (auto& page : pages) page.canvas->renameUser(who, renamed);
                for (const auto& room : change.rooms)
                    if (auto* view = roomView(QString::fromStdString(room)))
                        view->text->event(TextTranscript::Kind::nick, who, {}, renamed);
                if (change.self) {
                    retireCall();
                    nickName=QString::fromStdString(session.nick());
                    for (auto& page : pages) page.text->setSelf(nickName);
                }
            } else if (command=="QUIT" && change.kind == SessionKind::quit) {
                for (const auto& room : change.rooms)
                    if (auto* view = roomView(QString::fromStdString(room))) {
                        view->canvas->forgetUser(who);
                        view->text->event(TextTranscript::Kind::quit, who, parameter(0));
                    }
            } else if (change.kind == SessionKind::member_left || change.kind == SessionKind::left) {
                const int at = pageOf(QString::fromStdString(change.room));
                if (at >= 0) {
                    auto& page = pages[at];
                    page.canvas->forgetUser(who);
                    const QString actor = QString::fromUtf8(message.prefix.data(), qsizetype(message.prefix.size())).section('!', 0, 0);
                    if (change.kind == SessionKind::left)
                        page.text->event(TextTranscript::Kind::info, {}, command == "KICK"
                            ? tr("You were removed from %1 by %2%3").arg(page.name, actor,
                                  parameter(2).isEmpty() ? QString{} : " (" + parameter(2) + ")")
                            : tr("You left %1").arg(page.name));
                    else if (change.changed && command == "KICK")
                        page.text->event(TextTranscript::Kind::kick, actor, parameter(2), who);
                    else if (change.changed)
                        page.text->event(TextTranscript::Kind::leave, who, parameter(1), page.name);
                    if (change.kind == SessionKind::left) {
                        if (command == "KICK" && at != activePage)
                            statusBar()->showMessage(tr("You were removed from %1 by %2").arg(page.name, actor));
                        closeRoom(at);
                    }
                }
            } else if (command == "TOPIC" && message.parameters.size() >= 2 && pageOf(parameter(0)) >= 0) {
                const QString setter = QString::fromUtf8(message.prefix.data(), qsizetype(message.prefix.size())).section('!', 0, 0);
                showTopic(pageOf(parameter(0)), setter, parameter(1));
            } else if (command == "332" && message.parameters.size() >= 3 && pageOf(parameter(1)) >= 0) {
                showTopic(pageOf(parameter(1)), {}, parameter(2));
            } else if (command == "NOTICE" && registered && message.parameters.size() == 2 &&
                       message.prefix.find('!') == std::string::npos &&
                       parameter(0).compare(nickName, Qt::CaseInsensitive) == 0) {
                serverReply(parameter(1));
            } else if (command == "NOTICE" && message.parameters.size() == 2 &&
                       roomView(QString::fromStdString(std::string(session.syntax().status_target(message.parameters[0]))))) {
                // A notice to a room, or to its operators (NOTICE @#room).
                const QString sender = QString::fromStdString(message.prefix).section('!', 0, 0);
                const int at = pageOf(QString::fromStdString(std::string(session.syntax().status_target(message.parameters[0]))));
                pages[at].text->event(TextTranscript::Kind::info, {}, QStringLiteral("-%1:%2- %3").arg(sender, parameter(0), parameter(1)).left(1000));
                markUnread(at);
            } else if (command == "INVITE" && registered && message.parameters.size() >= 2 &&
                       session.same(message.parameters[0], session.nick())) {
                serverReply(tr("%1 invites you to %2").arg(QString::fromStdString(message.prefix).section('!', 0, 0), parameter(1)));
            } else if ((command == "PROP" && message.parameters.size() >= 3 && pageOf(parameter(0)) >= 0 &&
                        parameter(1).compare("bk", Qt::CaseInsensitive) == 0) ||
                       (command == "818" && message.parameters.size() >= 4 && pageOf(parameter(1)) >= 0 &&
                        parameter(2).compare("bk", Qt::CaseInsensitive) == 0)) {
                const auto backdrop = comic_data::backdrop_of_property(message.parameters.back());
                const int at = pageOf(command == "PROP" ? parameter(0) : parameter(1));
                if (!backdrop.empty()) applyRoomBackdrop(at, {}, QString::fromStdString(backdrop));
            } else if (command == "MODE" && message.parameters.size() >= 2 && pageOf(parameter(0)) >= 0) {
                // Channel modes, extbans included (~account:name, $a:name, account:name).
                QStringList words;
                for (size_t i = 1; i < message.parameters.size(); ++i) words << parameter(i);
                const QString setter = QString::fromStdString(message.prefix).section('!', 0, 0);
                pages[pageOf(parameter(0))].text->event(TextTranscript::Kind::info, {}, tr("%1 sets mode %2").arg(setter, words.join(' ')).left(1000));
            } else if ((command == "FAIL" || command == "WARN" || command == "NOTE") && registered &&
                       message.parameters.size() >= 3 && message.prefix.find('!') == std::string::npos) {
                serverReply(command + " " + parameter(0) + ": " + parameter(message.parameters.size() - 1));
            } else if (command == "321" && registered) {
                if (roomListDialog) roomListDialog->begin();
            } else if (command == "322" && registered && message.parameters.size() >= 3) {
                if (roomListDialog) roomListDialog->add(parameter(1), parameter(2).toInt(), message.parameters.size() > 3 ? parameter(3) : QString{});
            } else if (command == "323" && registered) {
                if (roomListDialog) roomListDialog->finish();
            } else if (command == "324" && roomPropertiesDialog && message.parameters.size() >= 3 &&
                       parameter(1).compare(roomPropertiesDialog->room(), Qt::CaseInsensitive) == 0) {
                QStringList arguments;
                for (size_t i = 3; i < message.parameters.size(); ++i) arguments << parameter(i);
                roomPropertiesDialog->setModes(parameter(2), arguments);
            } else if (command.size() == 3 && command[0].isDigit()) {
                if (command == "005") {
                    for (size_t i = 1; i < message.parameters.size(); ++i)
                        if (parameter(i) == "MONITOR" || parameter(i).startsWith("MONITOR=")) monitorSupported = true;
                    startWatching();
                }
                if (command == "305" || command == "306") setAway(command == "306");
                if ((command == "730" || command == "731") && message.parameters.size() >= 2)
                    watchReply(command == "730", parameter(message.parameters.size() - 1));
                // Replies to commands typed by hand: WHOIS, channel modes and
                // their lists (bans, exceptions, invites, Solanum quiets 728),
                // the displayed host (396), help (704-706), knocks, MONITOR.
                static const QSet<QString> results{"301", "305", "306", "307", "311", "312", "313", "317", "319", "320",
                    "324", "330", "338", "346", "347", "348", "349", "367", "368", "378", "379", "396", "671", "276",
                    "341", "381", "704", "705", "706", "710", "711", "712", "713", "714", "715", "716", "717", "723",
                    "728", "729", "730", "731", "732", "734", "742"};
                // 900-908 belong to SASL; later 9xx numerics are server errors
                // and lists (InspIRCd 910/911, UnrealIRCd 972-974).
                const bool late = command.startsWith('9') && command > QStringLiteral("908");
                if ((command == "432" || command == "433" || command == "437") && !registered) {
                    const auto next = ircv3::alternate_nick(message.parameters.size() > 1 ? message.parameters[1] : nickName.toStdString(),
                                                            command.toStdString(), nickAttempts++);
                    if (next) {
                        statusBar()->showMessage(tr("%1 refused %2; trying %3").arg(serverName, parameter(1), QString::fromStdString(*next)));
                        nickName = QString::fromStdString(*next);
                        sendRaw("NICK " + nickName);
                        continue;
                    }
                }
                if (registered && message.parameters.size() > 1 &&
                    (results.contains(command) || late || command.startsWith('4') || command.startsWith('5'))) {
                    QStringList words;
                    for (size_t i = 1; i < message.parameters.size(); ++i) words << parameter(i);
                    serverReply(words.join(' '));
                } else if ((command.startsWith('4') || command.startsWith('5')) && message.parameters.size() > 1)
                    statusBar()->showMessage("IRC " + command + ": " + parameter(message.parameters.size() - 1));
                if (command == "433" && !registered) {
                    registered = joined = false;
                    currentChannel.clear(); updateTabs();
                    setComposerEnabled(false);
                }
            } else if (command == "ERROR" && !message.parameters.empty())
                statusBar()->showMessage("IRC server error: " + parameter(message.parameters.size() - 1));
        }
    }
    // A room's topic, on joining (setter empty) and when someone changes it.
    void showTopic(int at, const QString& setter, QString topic) {
        if (at < 0 || at >= pages.size()) return;
        auto& page = pages[at];
        page.topic = topic;
        if (roomTabs) roomTabs->setTabToolTip(at + 1, topic);
        if (at == activePage) {
            roomTopic = topic;
            if (roomPropertiesDialog && roomPropertiesDialog->room().compare(currentChannel, Qt::CaseInsensitive) == 0)
                roomPropertiesDialog->setTopic(topic);
        }
        auto formats = comic_text::parse(topic);
        TextTranscript::Entry entry{TextTranscript::Kind::topic, setter, topic, {}, QDateTime::currentDateTime()};
        entry.formats = std::move(formats);
        page.text->addEntry(std::move(entry));
    }
    // A message to a room that is not in front: its own comic and
    // transcript get it, and its tab shows there is news.
    void backgroundMessage(int at, const QString& who, const ircv3::Message& message) {
        auto& page = pages[at];
        QDateTime timestamp;
        const auto time = message.tags.find("time");
        if (capabilities.enabled("server-time") && time != message.tags.end() && time->second)
            timestamp = QDateTime::fromString(QString::fromStdString(*time->second), Qt::ISODateWithMs);
        if (timestamp.isValid() && (!page.latest.isValid() || timestamp > page.latest)) page.latest = timestamp;
        const auto id = message.tags.find("msgid");
        const QString msgid = capabilities.enabled("message-tags") && id != message.tags.end() && id->second
            ? QString::fromStdString(*id->second) : QString{};
        // The room's encryption is only read for the room in front, so an
        // encrypted message elsewhere stays sealed until you open its tab.
        const bool sealed = ircv3::encrypted_room_message(message);
        const auto editOf = message.tags.find("+draft/edit");
        if (editOf != message.tags.end() && editOf->second && capabilities.enabled("message-tags")) {
            if (!sealed) page.canvas->editMessage(QString::fromStdString(*editOf->second), who, message.parameters[1]);
            return;
        }
        const auto displayed = sealed ? std::string("[Encrypted room message]") : ircv3::display_room_message(message);
        if (comic_data::is_backdrop(displayed)) {
            const auto backdrop = comic_data::backdrop_of(displayed);
            if (backdrop && !backdrop->empty() && who.compare(nickName, Qt::CaseInsensitive) != 0 &&
                session.is_operator(page.name.toStdString(), who.toStdString()) &&
                page.backdrops.fresh(who.toCaseFolded().toStdString(), displayed, *backdrop))
                applyRoomBackdrop(at, who, QString::fromStdString(*backdrop));
            return;
        }
        if (displayed.starts_with("# Appears as ") && who.compare(nickName, Qt::CaseInsensitive) != 0 &&
            !comicPeers.contains(who.toCaseFolded()) && comicPeers.size() < 4096) {
            comicPeers.insert(who.toCaseFolded());
            announceCharacter(who);
        }
        page.canvas->addWireMessage(who, displayed, timestamp, msgid);
        if (who.compare(nickName, Qt::CaseInsensitive) == 0) return;
        markUnread(at);
        if (!message.tags.contains("batch") && QSettings().value("notify/mentions", true).toBool()) {
            const QString said = QString::fromStdString(displayed);
            if (mentionsMe(said)) alertUser(tr("%1 in %2").arg(who, page.name), said);
        }
    }
    bool textMode() const { return textModeOn; }
    // View > Comic Strip / Plain Text. Both views keep receiving the room.
    void showTextView(bool text) {
        textModeOn = text;
        if (roomTabs && activePage >= 0) roomTabs->setCurrentIndex(activePage + 1);
        showCurrentTab();
        if (memberList) {
            memberList->setViewMode(text ? QListView::ListMode : QListView::IconMode);
            memberList->setIconSize(text ? QSize(20, 20) : QSize(40, 40));
            memberList->setGridSize(text ? QSize() : QSize(92, 70));
            refreshMembers();
        }
        if (comicViewAction) comicViewAction->setChecked(!text);
        if (textViewAction) textViewAction->setChecked(text);
        if (pdfAction) pdfAction->setText(text ? tr("Save transcript as PDF") : tr("Save comic as PDF"));
        if (printAction) printAction->setText(text ? tr("Print transcript") : tr("Print comic"));
        if (text) textView->browser()->verticalScrollBar()->setValue(textView->browser()->verticalScrollBar()->maximum());
        else scrollTranscript();
        input->setFocus();
    }
    void scrollTranscript() {
        if (transcriptScroll) transcriptScroll->verticalScrollBar()->setValue(transcriptScroll->verticalScrollBar()->maximum());
    }
    void sendPose() {
        if (!registered || !joined || currentChannel.isEmpty()) {
            statusBar()->showMessage("Join a channel before sending a pose"); return;
        }
        if (!maySendTo(currentChannel.toStdString())) return;
        const auto& art=canvas->artwork();
        if (!art.ready()) return;
        QDialog dialog(this);
        dialog.setWindowTitle("Send a comic pose");
        QFormLayout form(&dialog);
        QComboBox character,face,gesture,mode;
        character.setObjectName("poseCharacter");face.setObjectName("poseExpression");
        gesture.setObjectName("poseGesture");mode.setObjectName("poseMode");
        for (const auto& name:art.avatars) character.addItem(name,name);
        for (const auto& id:art.alternateAvatars)
            character.addItem(tr("%1 (Art Pack 1)").arg(art.avatarPack(id)->wireName),id);
        character.setCurrentIndex(character.findData(lastPoseAvatar.isEmpty() ? QStringLiteral("bolo") : lastPoseAvatar));
        mode.addItem("Reaction");
        mode.addItem("Say");mode.addItem("Think");
        if (!input->toPlainText().trimmed().isEmpty()) mode.setCurrentIndex(1);
        form.addRow("Character",&character);form.addRow("Expression",&face);
        form.addRow("Gesture",&gesture);form.addRow("Send as",&mode);
        QLineEdit words(input->toPlainText().trimmed());
        words.setObjectName("poseWords");
        form.addRow("Words",&words);
        auto setWords=[&]{words.setEnabled(mode.currentIndex()!=0);};
        connect(&mode,&QComboBox::currentIndexChanged,&dialog,setWords);
        setWords();
        auto populate=[&] {
            const auto* pack=art.avatarPack(character.currentData().toString());
            face.clear(); gesture.clear();
            if (!pack) return;
            static constexpr const char* names[]={"Neutral","Happy","Coy","Bored","Scared","Sad","Angry",
                "Shout","Laugh","Neutral","Wave","Point","Point to self","Double point","Shrug","Walk back","Walk sideways","Walk forward"};
            auto fill=[&](QComboBox& combo,const QVector<ArtPose>& poses) {
                for(int i=0;i<poses.size() && i<128;++i) {
                    const int e=poses[i].wireEmotion;
                    const QString label=e>=0 && e<18 ? QString::fromLatin1(names[e]) : QStringLiteral("Pose");
                    combo.addItem(QString("%1 — %2 (%3%)").arg(i).arg(label).arg(qRound(100*poses[i].intensity)));
                }
            };
            fill(face,pack->faces);fill(gesture,pack->bodies);
            face.setEnabled(!pack->faces.empty());
            if (character.currentData().toString()==lastPoseAvatar) {
                if(lastFace>=0 && lastFace<face.count()) face.setCurrentIndex(lastFace);
                if(lastGesture>=0 && lastGesture<gesture.count()) gesture.setCurrentIndex(lastGesture);
            }
        };
        connect(&character,&QComboBox::currentTextChanged,&dialog,populate);
        populate();
        QDialogButtonBox buttons(QDialogButtonBox::Ok|QDialogButtonBox::Cancel);
        form.addRow(&buttons);
        connect(&buttons,&QDialogButtonBox::accepted,&dialog,&QDialog::accept);
        connect(&buttons,&QDialogButtonBox::rejected,&dialog,&QDialog::reject);
        const auto channel=currentChannel;
        const auto connection=socket;
        if (dialog.exec()!=QDialog::Accepted || !joined || socket!=connection || currentChannel!=channel || !maySendTo(channel.toStdString())) return;
        const auto avatar=character.currentData().toString();
        const auto* pack=art.avatarPack(avatar);
        const int bodyIndex=gesture.currentIndex(),faceIndex=face.currentIndex();
        if(!pack || bodyIndex<0 || bodyIndex>=pack->bodies.size())return;
        const bool single=pack->faces.empty();
        if (!single && (faceIndex<0 || faceIndex>=pack->faces.size()))return;
        auto wirePose=[](const ArtPose& pose,int index) {
            // EmotionToBytes takes the first matching emFloats entry and
            // writes intensity in tenths. Neutral/happy share a wheel angle.
            const int emotion=pose.wireEmotion==0 || pose.wireEmotion==9 ? 1 : pose.wireEmotion;
            return classic_wire::Pose{index,emotion,int(pose.intensity*10)};
        };
        classic_wire::Display info;
        info.requested=true;
        info.mode=mode.currentIndex()==2 ? classic_wire::Mode::think : classic_wire::Mode::say;
        info.gesture=single?classic_wire::Pose{bodyIndex,1,0}:wirePose(pack->bodies[bodyIndex],bodyIndex);
        info.expression=single?wirePose(pack->bodies[bodyIndex],0):wirePose(pack->faces[faceIndex],faceIndex);
        QString body=mode.currentIndex()==0?QStringLiteral("<Chr>"):words.text().trimmed();
        if(body.isEmpty())return;
        if (mode.currentIndex()!=0) {
            const auto draft=input->toPlainText();
            if (body==draft.trimmed()) body=comic_text::encode(*input->document(),draft,int(draft.indexOf(body)),int(body.size()));
        }
        const auto encoded=QByteArray::fromStdString(classic_wire::encode(info,true))+body.toUtf8();
        const auto prefix=QByteArray("PRIVMSG ")+channel.toUtf8()+" :";
        if(prefix.size()+encoded.size()>510 || encoded.contains('\r') || encoded.contains('\n') || encoded.contains('\0')) {
            statusBar()->showMessage("The pose and words must fit on one IRC line");return;
        }
        const bool expectEcho=capabilities.enabled("echo-message");
        if (expectEcho && poseEchoes.size()>=128) {
            statusBar()->showMessage(tr("Waiting for the server to echo earlier poses"));
            return;
        }
        if(pack->wireName!=announcedSelf) {
            const auto announcement=QByteArray("# Appears as ")+pack->wireName.toUtf8();
            if(!sendRawBytes(prefix+announcement))return;
            canvas->displayData(nickName,announcement.toStdString());
            announcedSelf=pack->wireName;
        }
        if(!sendRawBytes(prefix+encoded))return;
        canvas->selectLocalAvatar(avatar);
        if (expectEcho) {
            poseEchoes.append({QCryptographicHash::hash(encoded,QCryptographicHash::Sha256),avatar});
        }
        lastPoseAvatar=avatar;lastFace=faceIndex;lastGesture=bodyIndex;
        if (!capabilities.enabled("echo-message")) canvas->addWireMessage(nickName,encoded.toStdString());
        if (mode.currentIndex()!=0) input->clear();
        scrollTranscript();
    }
    // IRCv3 typing, replies, reactions and edits for the current room. None of
    // them is offered where the room requires end-to-end encryption.
    static bool tagSafeId(const QString& id) {
        return !id.isEmpty() && id.size() <= 256 && std::all_of(id.begin(), id.end(), [](QChar c) {
            return c.unicode() > 0x20 && c.unicode() < 0x7f && c != ';' && c != '\\';
        });
    }
    bool roomTagsAvailable() {
        return registered && joined && !currentChannel.isEmpty() && capabilities.enabled("message-tags") &&
               attachmentMode != AttachmentMode::resume && !groupRequired() &&
               roomPolicy.allows_message(currentChannel.toStdString());
    }
    bool canRemoveMessages() const {
        return joined && authenticatedDeviceReview && accountCapability("draft/message-redaction") &&
               capabilities.enabled("message-tags");
    }
    // A script's "menu" block as menu entries; true when it added any.
    bool addScriptMenu(QMenu& menu, const std::string& kind, const std::vector<std::string>& selection = {}) {
        if (!scripts) return false;
        const auto items = scripts->menu(kind, selection, joined ? currentChannel.toStdString() : std::string());
        if (items.empty()) return false;
        if (!menu.isEmpty()) menu.addSeparator();
        std::function<void(QMenu&, const std::vector<comic_script::MenuItem>&)> fill =
            [&](QMenu& into, const std::vector<comic_script::MenuItem>& list) {
                for (const auto& item : list) {
                    if (item.separator) { into.addSeparator(); continue; }
                    const QString label = QString::fromStdString(item.label);
                    if (item.id == 0) { fill(*into.addMenu(label), item.children); continue; }
                    const int id = item.id;
                    connect(into.addAction(label), &QAction::triggered, this, [this, id] { if (scripts) scripts->runMenu(id); });
                }
            };
        fill(menu, items);
        return true;
    }
    void messageMenu(QMenu& menu, const TextTranscript::Entry& entry) {
        messageTagMenu(menu, entry);
        addScriptMenu(menu, joined ? "channel" : "status");
    }
    void messageTagMenu(QMenu& menu, const TextTranscript::Entry& entry) {
        if (!roomTagsAvailable() || !tagSafeId(entry.id)) return;
        const QString id = entry.id;
        connect(menu.addAction(tr("Reply")), &QAction::triggered, this, [this, id] { startReply(id); });
        auto* react = menu.addMenu(tr("React"));
        for (const char* utf8 : {"\xF0\x9F\x91\x8D", "\xE2\x9D\xA4\xEF\xB8\x8F", "\xF0\x9F\x98\x82", "\xF0\x9F\x98\xAE", "\xF0\x9F\x98\xA2", "\xF0\x9F\x8E\x89"}) {
            const QString emoji = QString::fromUtf8(utf8);
            const bool mine = entry.reactions.value(emoji).contains(nickName, Qt::CaseInsensitive);
            connect(react->addAction(mine ? tr("Remove %1").arg(emoji) : emoji), &QAction::triggered, this,
                    [this, id, emoji, mine] { sendReaction(id, emoji, !mine); });
        }
        const bool own = entry.who.compare(nickName, Qt::CaseInsensitive) == 0;
        if (own && capabilities.enabled("draft/message-editing") && entry.mode == classic_wire::Mode::say)
            connect(menu.addAction(tr("Edit")), &QAction::triggered, this, [this, id] { startEdit(id); });
        if (canRemoveMessages())
            connect(menu.addAction(tr("Remove for everyone…")), &QAction::triggered, this, [this, id] { removeMessage(id); });
    }
    void showComposeContext(const QString& text) {
        composeContext->setText(text);
        composeContext->setVisible(!text.isEmpty());
        sendButton->setText(editingId.isEmpty() ? tr("Send") : tr("Save"));
    }
    void startReply(const QString& id) {
        if (!roomTagsAvailable() || !tagSafeId(id)) return;
        if (!editingId.isEmpty()) cancelCompose(true);
        replyToId = id;
        showComposeContext(tr("Replying to %1 · Esc cancels").arg(textView->quoteOf(id)));
        input->setFocus();
    }
    void startEdit(const QString& id) {
        const auto* entry = textView->entryFor(id);
        if (!entry || !tagSafeId(id) || !roomTagsAvailable() || !capabilities.enabled("draft/message-editing")) return;
        replyToId.clear();
        editingId = id;
        input->setPlainText(entry->text);
        input->moveCursor(QTextCursor::End);
        showComposeContext(tr("Editing your message · Esc cancels"));
        input->setFocus();
    }
    void cancelCompose(bool clearEdit) {
        const bool wasEditing = !editingId.isEmpty();
        replyToId.clear();
        editingId.clear();
        showComposeContext({});
        if (wasEditing && clearEdit) input->clear();
    }
    void sendReaction(const QString& id, const QString& emoji, bool add) {
        if (!roomTagsAvailable() || !tagSafeId(id)) return;
        const QString line = QStringLiteral("@%1=%2;+draft/reply=%3 TAGMSG %4")
            .arg(add ? QStringLiteral("+draft/react") : QStringLiteral("+draft/unreact"), emoji, id, currentChannel);
        if (sendRaw(line) && !capabilities.enabled("echo-message")) textView->react(id, nickName, emoji, add);
    }
    void removeMessage(const QString& id) {
        if (!canRemoveMessages() || !tagSafeId(id)) return;
        if (QMessageBox::question(this, tr("Remove message"),
                tr("Remove this message for everyone in %1? Only channel operators can remove messages.").arg(currentChannel))
            != QMessageBox::Yes) return;
        if (canRemoveMessages()) sendRaw("REDACT " + currentChannel + " " + id);
    }
    void receiveRoomTags(const QString& sender, const ircv3::Message& message) {
        auto tag = [&](const char* name) -> std::optional<QString> {
            const auto it = message.tags.find(name);
            if (it == message.tags.end()) return std::nullopt;
            return it->second ? QString::fromStdString(*it->second) : QString{};
        };
        auto typing = tag("+typing");
        if (!typing) typing = tag("+draft/typing");
        if (typing) noteTyping(sender, *typing);
        const auto parent = tag("+draft/reply");
        const auto added = tag("+draft/react"), removed = tag("+draft/unreact");
        if (!parent || !(added || removed)) return;
        const QString emoji = (added ? *added : *removed).trimmed();
        if (emoji.isEmpty() || emoji.size() > 32) return;
        if (textView->react(*parent, sender, emoji, bool(added)) && added &&
            sender.compare(nickName, Qt::CaseInsensitive) != 0)
            statusBar()->showMessage(tr("%1 reacted %2 to %3").arg(sender, emoji, textView->quoteOf(*parent)));
    }
    void noteTyping(const QString& who, const QString& state) {
        const auto key = who.toCaseFolded();
        if (who.isEmpty() || key == nickName.toCaseFolded()) return;
        if (state == "active") {
            if (typists.size() < 64 || typists.contains(key))
                typists.insert(key, {QDateTime::currentDateTimeUtc().addSecs(6), who});
        } else if (!typists.remove(key)) return;
        refreshTyping();
    }
    void refreshTyping() {
        const auto now = QDateTime::currentDateTimeUtc();
        for (auto it = typists.begin(); it != typists.end();) {
            if (it->first < now) it = typists.erase(it); else ++it;
        }
        QStringList names;
        for (const auto& item : std::as_const(typists)) names << item.second;
        names.sort(Qt::CaseInsensitive);
        typingLabel->setText(names.isEmpty() ? QString{}
            : names.size() == 1 ? tr("%1 is typing…").arg(names[0])
            : names.size() == 2 ? tr("%1 and %2 are typing…").arg(names[0], names[1])
            : tr("Several people are typing…"));
        if (names.isEmpty()) typingTimer.stop();
        else if (!typingTimer.isActive()) typingTimer.start(1000);
    }
    // Tells the room when this user starts or stops writing, at most every 3 seconds.
    void updateTyping() {
        if (!shareTyping || !roomTagsAvailable()) { typingActive = false; return; }
        const QString draft = input->toPlainText().trimmed();
        const bool typing = !draft.isEmpty() && (!draft.startsWith('/') || draft.startsWith(QStringLiteral("/me "), Qt::CaseInsensitive));
        if (typing && (!typingActive || typingSent.hasExpired(3000))) {
            if (sendRaw("@+typing=active TAGMSG " + currentChannel)) { typingActive = true; typingSent.start(); }
        } else if (!typing && typingActive) {
            typingActive = false;
            sendRaw("@+typing=done TAGMSG " + currentChannel);
        }
    }
    void resetMessaging() {
        cancelCompose(true);
        typists.clear();
        refreshTyping();
        typingActive = false;
    }
    QString replyToId, editingId;
    QLabel* composeContext = nullptr;
    QLabel* typingLabel = nullptr;
    QHash<QString, std::pair<QDateTime, QString>> typists;
    QTimer typingTimer;
    QElapsedTimer typingSent;
    bool typingActive{}, shareTyping{true};
    // Slash commands typed in the composer. "/me" stays a room action, and an
    // unknown command goes to the server as typed, like /quote.
    bool runCommand() {
        const QString text = input->toPlainText().trimmed();
        if (!text.startsWith('/') || text.startsWith(QStringLiteral("/me "), Qt::CaseInsensitive) || !editingId.isEmpty())
            return false;
        const QString name = text.section(' ', 0, 0).mid(1).toLower();
        const QString rest = text.section(' ', 1).trimmed();
        const QString first = rest.section(' ', 0, 0), tail = rest.section(' ', 1).trimmed();
        auto usage = [this](const QString& how) { statusBar()->showMessage(tr("Usage: %1").arg(how)); return true; };
        if (text.contains('\n') || text.contains('\r') || text.contains(QChar(0))) {
            statusBar()->showMessage(tr("A command must fit on one line"));
            return true;
        }
        if (name.isEmpty() || name == "help") {
            serverReply(QString::fromUtf8(comic_help::kCommands));
            input->clear();
            return true;
        }
        if (comic_sysinfo::isCommand(name.toStdString())) return systemInfo(name, rest);
        // /flood [on|off|list|clear], /ignore [nick-or-mask [minutes]], /unignore nick|mask|all
        if (comic_flood::isCommand(name.toStdString())) return floodCommand(name, rest);
        if (!registered || closing || attachmentMode == AttachmentMode::resume) {
            statusBar()->showMessage(tr("Connect before using /%1").arg(name));
            return true;
        }
        auto sent = [this](bool ok) {
            if (ok) { input->clear(); typingActive = false; }
            return true;
        };
        auto line = [this](const QString& command) { return sendRaw(command); };
        const bool inRoom = joined && !currentChannel.isEmpty();
        if (name == "msg" || name == "query" || name == "notice") {
            if (first.isEmpty() || tail.isEmpty()) return usage(QStringLiteral("/%1 nickname-or-#channel message").arg(name));
            const bool room = first.startsWith('#') || first.startsWith('&');
            if (name != "notice" && !room) {
                const bool ok = sendPrivate(first, tail);
                statusBar()->showMessage(ok ? tr("Sent a private message to %1").arg(first) : tr("Could not send to %1").arg(first));
                return sent(ok);
            }
            if (room && !maySendTo(first.toStdString())) return true;
            return sent(line((name == "notice" ? "NOTICE " : "PRIVMSG ") + first + " :" + tail));
        }
        if (name == "join" || name == "j") {
            if (first.isEmpty()) return usage(QStringLiteral("/join #channel"));
            QString channel = first;
            if (!channel.startsWith('#') && !channel.startsWith('&')) channel.prepend('#');
            if (const int at = pageOf(channel); at >= 0) { activateRoom(at); return sent(true); }
            if (!line("JOIN " + channel + (tail.isEmpty() ? QString{} : " " + tail.section(' ', 0, 0)))) return true;
            pendingChannel = channel;
            statusBar()->showMessage(tr("Joining %1…").arg(channel));
            return sent(true);
        }
        if (name == "part" || name == "leave") {
            // "/part #other [reason]" leaves another open room; otherwise the one in front.
            if (pageOf(first) >= 0) return sent(line("PART " + pages[pageOf(first)].name + (tail.isEmpty() ? QString{} : " :" + tail)));
            if (!inRoom) { statusBar()->showMessage(tr("You are not in a channel")); return true; }
            return sent(line("PART " + currentChannel + (rest.isEmpty() ? QString{} : " :" + rest)));
        }
        if (name == "nick") {
            if (first.isEmpty() || !tail.isEmpty()) return usage(QStringLiteral("/nick new-nickname"));
            return sent(line("NICK " + first));
        }
        if (name == "topic") {
            if (!inRoom) { statusBar()->showMessage(tr("You are not in a channel")); return true; }
            return sent(line("TOPIC " + currentChannel + (rest.isEmpty() ? QString{} : " :" + rest)));
        }
        if (name == "away") return sent(line(rest.isEmpty() ? QStringLiteral("AWAY") : "AWAY :" + rest));
        if (name == "back") return sent(line(QStringLiteral("AWAY")));
        if (name == "whois") {
            if (first.isEmpty()) return usage(QStringLiteral("/whois nickname"));
            return sent(line("WHOIS " + first));
        }
        if (name == "invite") {
            const QString channel = tail.isEmpty() ? currentChannel : tail.section(' ', 0, 0);
            if (first.isEmpty() || channel.isEmpty()) return usage(QStringLiteral("/invite nickname [#channel]"));
            return sent(line("INVITE " + first + " " + channel));
        }
        if (name == "kick") {
            if (first.isEmpty() || !inRoom) return usage(QStringLiteral("/kick nickname [reason]"));
            return sent(line("KICK " + currentChannel + " " + first + (tail.isEmpty() ? QString{} : " :" + tail)));
        }
        if (name == "memo" && first.compare("SEND", Qt::CaseInsensitive) == 0) {
            const QString account = tail.section(' ', 0, 0), words = tail.section(' ', 1).trimmed();
            if (account.isEmpty() || words.isEmpty()) return usage(QStringLiteral("/memo send account message"));
            return sent(line("MEMO SEND " + account + " :" + words));
        }
        QString raw = name == "quote" || name == "raw" ? rest : name.toUpper() + (rest.isEmpty() ? QString{} : " " + rest);
        const QString verb = raw.section(' ', 0, 0).toUpper();
        // The client runs these itself; sending them by hand would confuse its state.
        static const QStringList owned{"CAP", "AUTHENTICATE", "PASS", "USER", "SESSION", "BATCH", "PING", "PONG",
                                       "CHATHISTORY", "E2EEKEY", "E2EE", "MLS", "QUIT"};
        if (raw.isEmpty()) return usage(QStringLiteral("/quote COMMAND parameters"));
        if (raw.startsWith('@') || owned.contains(verb)) {
            statusBar()->showMessage(verb == "QUIT" ? tr("Use Connect to disconnect") : tr("The client sends %1 itself").arg(verb));
            return true;
        }
        if (raw.toUtf8().size() > 510) { statusBar()->showMessage(tr("A command must fit on one IRC line")); return true; }
        return sent(line(raw));
    }
    // /sysinfo [section] [-l] and /uptime: system and client statistics, said
    // in the room like mIRC's moo.dll, or shown only to you with -l.
    std::uint64_t statBytesIn{}, statBytesOut{}, statLinesIn{}, statLinesOut{};
    QElapsedTimer connectedClock;
    bool systemInfo(const QString& name, const QString& rest) {
        const auto request = comic_sysinfo::parse(name.toStdString(), rest.toStdString());
        if (!request.valid) {
            serverReply(QString::fromStdString(comic_sysinfo::usage()));
            input->clear();
            return true;
        }
        QApplication::setOverrideCursor(Qt::WaitCursor);
        auto system = comic_sysinfo::collect();
        QApplication::restoreOverrideCursor();
        if (const QScreen* screen = QGuiApplication::primaryScreen(); screen && !system.screenWidth) {
            const QSize pixels = screen->size() * screen->devicePixelRatio();
            system.screenWidth = pixels.width();
            system.screenHeight = pixels.height();
            system.refreshHz = int(std::lround(screen->refreshRate()));
            system.screens = int(QGuiApplication::screens().size());
        }
        comic_sysinfo::ClientStats client;
        client.client = COMIC_CHAT_PRODUCT_VERSION " (Qt " + std::string(qVersion()) + ")";
        if (registered) {
            client.network = (networkName.isEmpty() ? serverName : networkName).toStdString();
            if (!useTls) client.security = "not encrypted";
            else if (armor && !armor->protection().isEmpty())
                client.security = armor->protection().toStdString() + (armor->postQuantum() ? ", post-quantum" : "");
            else client.security = "TLS";
            if (connectedClock.isValid()) client.connectedSeconds = connectedClock.elapsed() / 1000;
            client.bytesIn = statBytesIn;
            client.bytesOut = statBytesOut;
            client.linesIn = statLinesIn;
            client.linesOut = statLinesOut;
            client.rooms = joined && !currentChannel.isEmpty() ? 1 : 0;
            client.people = memberList && client.rooms ? memberList->count() : 0;
        }
        const bool inRoom = registered && joined && !currentChannel.isEmpty() && !closing;
        const bool encryptedRoom = protectedRoom && groupRequired();
        if (request.local || !inRoom || encryptedRoom) {
            for (const auto& line : comic_sysinfo::format(system, &client, request.section, false))
                serverReply(QString::fromStdString(line));
            if (!request.local)
                statusBar()->showMessage(encryptedRoom ? tr("System information is not sent into encrypted rooms; shown here only")
                                                       : tr("Not in a room: system information shown here only"));
            input->clear();
            return true;
        }
        if (!maySendTo(currentChannel.toStdString())) return true;
        const QByteArray head = "PRIVMSG " + currentChannel.toUtf8() + " :";
        for (const auto& line : comic_sysinfo::format(system, &client, request.section, true)) {
            if (!sendRawBytes(head + QByteArray::fromStdString(line))) return true;
            if (!capabilities.enabled("echo-message")) canvas->addWireMessage(nickName, line);
        }
        input->clear();
        typingActive = false;
        return true;
    }
    // Shows server notices, standard replies and command results in the transcript.
    void serverReply(const QString& text) {
        if (text.trimmed().isEmpty()) return;
        textView->event(TextTranscript::Kind::info, {}, text.left(1000));
        statusBar()->showMessage(text.left(300));
    }
    QString lastPoseAvatar,announcedSelf;
    QSet<QString> comicPeers;  // case-folded nicks whose "# Appears as" we have answered
    QHash<QString, int> profileRequests;  // case-folded nick -> profile answers still expected
    comic_data::BackdropPairs backdropPairs;  // one change per backdrop sent, not per copy
    QComboBox* backdropBox = nullptr;
    QList<std::pair<QByteArray,QString>> poseEchoes;
    int lastFace{},lastGesture{};
    QByteArray composerPayload() const {
        const QString plain=input->toPlainText(),text=plain.trimmed();
        if(text.isEmpty())return {};
        const bool action=text.startsWith("/me ",Qt::CaseInsensitive);
        const int skip=action?4:0;
        QString payload=comic_text::encode(*input->document(),plain,int(plain.indexOf(text))+skip,int(text.size())-skip);
        if (action) payload=QStringLiteral("\001ACTION ")+payload+QChar(1);
        return payload.toUtf8();
    }
    void sendVerified(const QByteArray& digest){
        auto encoded=composerPayload();
        if(QCryptographicHash::hash(encoded,QCryptographicHash::Sha256)!=digest){eraseBytes(encoded);return;}
        const auto sealed=protectedRoom->sealValidated(encoded);
        eraseBytes(encoded);
        if(!sealed.isEmpty() && writeProtected("@+onyx/e2ee=mls PRIVMSG "+currentChannel.toUtf8()+" :"+sealed))input->clear();
    }
    void sendAs(classic_wire::Mode mode) {
        composeMode = mode;
        sendMessage(transcriptScroll);
        composeMode = classic_wire::Mode::say;
    }
    // The original's comic data: "# Appears as <character>" to the room when
    // joining, and privately to each new Comic Chat user, and the answers to
    // "# GetCharInfo" and "# GetInfo" (protsupp.cpp in the 2.5 source).
    void announceCharacter(const QString& target) {
        if (!registered || target.isEmpty()) return;
        const auto* pack = canvas->artwork().avatarPack(canvas->localAvatarName());
        if (!pack || pack->wireName.isEmpty()) return;
        const bool room = target.compare(currentChannel, Qt::CaseInsensitive) == 0;
        // An Onyx room gets nothing in the clear until its policy allows it;
        // an encrypted room hears the character with the first line instead.
        if (room && (groupRequired() || !roomPolicy.allows_message(target.toStdString()))) return;
        const auto announcement = QByteArray("# Appears as ") + pack->wireName.toUtf8();
        if (!sendRawBytes("PRIVMSG " + target.toUtf8() + " :" + announcement)) return;
        if (room) {
            canvas->displayData(nickName, announcement.toStdString());
            announcedSelf = pack->wireName;
        }
    }
    // A comic data message ("# ...") sent privately. True when it was one,
    // so it stays out of the private messages.
    bool privateComicData(const QString& sender, const std::string& text, bool incoming) {
        static constexpr std::string_view appears = "# Appears as ", getChar = "# GetCharInfo",
                                          getInfo = "# GetInfo", heresInfo = "# HeresInfo: ";
        const std::string_view body(text);
        const bool isAppears = body.starts_with(appears), isGetChar = body.starts_with(getChar),
                   isGetInfo = !isGetChar && body.starts_with(getInfo), isHeres = body.starts_with(heresInfo);
        if (!isAppears && !isGetChar && !isGetInfo && !isHeres) return false;
        if (!incoming) return true;
        if (isAppears) {
            comicPeers.insert(sender.toCaseFolded());
            if (joined) canvas->displayData(sender, text);
        } else if (isGetChar) {
            announceCharacter(sender);
        } else if (isGetInfo) {
            const auto reply = std::string(comic_data::heres_info) + ownProfile().toStdString();
            sendRawBytes("PRIVMSG " + sender.toUtf8() + " :" + QByteArray::fromStdString(reply));
        } else if (isHeres) {
            // Only answers to a request of ours are shown (the original's Beta1 fix).
            const auto key = sender.toCaseFolded();
            const auto asked = profileRequests.find(key);
            if (asked == profileRequests.end()) return true;
            if (--asked.value() <= 0) profileRequests.erase(asked);
            showProfile(sender, QString::fromStdString(comic_data::profile_of(text).value_or(std::string())));
        }
        return true;
    }
    void showProfile(const QString& nick, const QString& profile) {
        const auto shown = tr("%1's profile:  %2").arg(nick, profile);
        textView->event(TextTranscript::Kind::info, {}, shown);
        statusBar()->showMessage(shown, 10000);
    }
    QString ownProfile() const {
        return QString::fromStdString(comic_data::clean_profile(QSettings().value("profile").toString().toStdString()));
    }
    // Member > Get Profile: asks the selected member ("# GetInfo").
    // The member chosen in the member list, or empty.
    QString selectedMember() const {
        auto* item = memberList ? memberList->currentItem() : nullptr;
        return item ? item->text() : QString{};
    }
    bool inRoomNow() const { return registered && joined && !currentChannel.isEmpty() && !closing; }
    bool operatorNow() const { return inRoomNow() && session.is_operator(nickName.toStdString()); }
    static QStringList watchedPeople() { return QSettings().value("notify/people").toStringList(); }
    // Member menu and member-list actions, the original's Member menu.
    void memberAction(const QString& what, QString nick = {}) {
        if (nick.isEmpty()) nick = selectedMember();
        if (nick.isEmpty() || !registered) return;
        if (what == "whois") { sendRaw("WHOIS " + nick + " " + nick); statusBar()->showMessage(tr("Asking about %1…").arg(nick), 4000); return; }
        if (what == "ignore") {
            const QString key = nick.toCaseFolded();
            if (const auto found = menuIgnores.constFind(key); found != menuIgnores.cend()) {
                flood.unignore(found.value().toStdString());
                menuIgnores.erase(found);
                statusBar()->showMessage(tr("You are no longer ignoring %1").arg(nick), 5000);
            } else if (nick.compare(nickName, Qt::CaseInsensitive) != 0) {
                const auto mask = QString::fromStdString(flood.ignore(nick.toStdString(), 0, "by you"));
                menuIgnores.insert(key, mask.isEmpty() ? nick : mask);
                statusBar()->showMessage(tr("Ignoring %1").arg(nick), 5000);
            }
            return;
        }
        if (what == "invite") {
            bool ok = false;
            const QString room = QInputDialog::getText(this, tr("Invite"), tr("Invite %1 to the room:").arg(nick),
                                                       QLineEdit::Normal, currentChannel, &ok).trimmed();
            if (ok && !room.isEmpty()) sendRaw("INVITE " + nick + " " + room.section(' ', 0, 0));
            return;
        }
        if (!operatorNow()) { statusBar()->showMessage(tr("Only a room operator can do that"), 5000); return; }
        const QString room = currentChannel;
        if (what == "kick" || what == "ban") {
            bool ok = false;
            const QString reason = QInputDialog::getText(this, what == "kick" ? tr("Kick") : tr("Ban"),
                what == "kick" ? tr("Remove %1 from %2. Reason (optional):").arg(nick, room)
                               : tr("Ban %1 from %2 and remove them. Reason (optional):").arg(nick, room),
                QLineEdit::Normal, {}, &ok).simplified();
            if (!ok || room != currentChannel) return;
            if (what == "ban") sendRaw("MODE " + room + " +b " + nick + "!*@*");
            sendRaw("KICK " + room + " " + nick + (reason.isEmpty() ? QString{} : " :" + reason.left(300)));
            return;
        }
        static const QHash<QString, QString> modes{{"op", "+o"}, {"deop", "-o"}, {"voice", "+v"}, {"devoice", "-v"}};
        if (modes.contains(what)) sendRaw("MODE " + room + " " + modes.value(what) + " " + nick);
    }
    // Fills a member menu (the Member menu or the member list's).
    void addMemberActions(QMenu& menu, const QString& nick) {
        const bool ready = registered && !nick.isEmpty();
        const bool self = nick.compare(nickName, Qt::CaseInsensitive) == 0;
        auto item = [&](const QString& label, const QString& what, bool enabled) {
            auto* action = menu.addAction(label);
            action->setEnabled(enabled);
            connect(action, &QAction::triggered, this, [this, what, nick] { memberAction(what, nick); });
            return action;
        };
        item(tr("&Identity (Whois)"), "whois", ready);
        auto* ignore = item(tr("I&gnore"), "ignore", ready && !self);
        ignore->setCheckable(true);
        ignore->setChecked(menuIgnores.contains(nick.toCaseFolded()));
        item(tr("In&vite to Room..."), "invite", ready);
        menu.addSeparator();
        const bool op = ready && operatorNow();
        const bool theyOp = op && session.is_operator(nick.toStdString());
        item(theyOp ? tr("Take &Operator") : tr("Make &Operator"), theyOp ? "deop" : "op", op);
        item(tr("Give &Voice"), "voice", op && !self);
        item(tr("Take V&oice"), "devoice", op && !self);
        item(tr("&Kick..."), "kick", op && !self);
        item(tr("&Ban..."), "ban", op && !self);
    }
    void showRoomList() {
        if (!registered || closing) { statusBar()->showMessage(tr("Connect to a server first")); return; }
        if (!roomListDialog) {
            roomListDialog = new RoomListDialog(this, [this] { if (registered && roomListDialog) { roomListDialog->begin(); sendRaw("LIST"); } },
                [this](const QString& room) {
                    if (registered) joinRoom(room);
                });
            roomListDialog->setAttribute(Qt::WA_DeleteOnClose);
            roomListDialog->begin();
            sendRaw("LIST");
        }
        roomListDialog->show();
        roomListDialog->raise();
    }
    void showRoomProperties() {
        if (!inRoomNow()) { statusBar()->showMessage(tr("Join a room first")); return; }
        if (roomPropertiesDialog) roomPropertiesDialog->close();
        roomPropertiesDialog = new RoomPropertiesDialog(this, currentChannel, operatorNow(),
            [this](const QString& line) { if (inRoomNow()) sendRaw(line); });
        roomPropertiesDialog->setAttribute(Qt::WA_DeleteOnClose);
        roomPropertiesDialog->setTopic(roomTopic);
        sendRaw("MODE " + currentChannel);
        roomPropertiesDialog->show();
    }
    // Tools > Away: asks for a message, or comes back.
    void toggleAway() {
        if (!registered || closing) { if (awayAction) awayAction->setChecked(false); return; }
        if (awayNow) { sendRaw(QStringLiteral("AWAY")); return; }
        bool ok = false;
        const QString reason = QInputDialog::getText(this, tr("Away"), tr("Message for people who talk to you:"),
            QLineEdit::Normal, QSettings().value("awayMessage", tr("I am away from my computer")).toString(), &ok).simplified();
        if (!ok || reason.isEmpty()) { if (awayAction) awayAction->setChecked(awayNow); return; }
        QSettings().setValue("awayMessage", reason);
        sendRaw("AWAY :" + reason.left(300));
    }
    void setAway(bool away) {
        awayNow = away;
        if (awayAction) awayAction->setChecked(away);
        statusBar()->showMessage(away ? tr("You are marked as away") : tr("You are back"), 5000);
    }
    // MONITOR the people in Tools > Notifications, in lines that fit.
    void sendWatchList(const QStringList& people, char sign) {
        QString line;
        for (const QString& nick : people) {
            if (line.size() + nick.size() > 400) { sendRaw(QStringLiteral("MONITOR %1 %2").arg(QChar(sign), line)); line.clear(); }
            line += (line.isEmpty() ? QString{} : QStringLiteral(",")) + nick;
        }
        if (!line.isEmpty()) sendRaw(QStringLiteral("MONITOR %1 %2").arg(QChar(sign), line));
    }
    void startWatching() {
        if (!registered || !monitorSupported || monitorSent) return;
        monitorSent = true;
        sendWatchList(watchedPeople(), '+');
    }
    void showNotifications() {
        QStringList online;
        for (const QString& nick : watchedPeople()) if (watchOnline.contains(nick.toCaseFolded())) online << nick;
        NotificationsDialog dialog(this, watchedPeople(), online, QSettings().value("notify/mentions", true).toBool(),
                                   QSettings().value("notify/private", true).toBool());
        if (dialog.exec() != QDialog::Accepted) return;
        const QStringList before = watchedPeople(), after = dialog.people();
        QSettings().setValue("notify/people", after);
        QSettings().setValue("notify/mentions", dialog.mentions());
        QSettings().setValue("notify/private", dialog.privateMessages());
        if (!registered || !monitorSupported) {
            if (registered && !after.isEmpty()) statusBar()->showMessage(tr("This server cannot tell you when people come online"), 6000);
            return;
        }
        QStringList added, removed;
        for (const QString& nick : after) if (!before.contains(nick, Qt::CaseInsensitive)) added << nick;
        for (const QString& nick : before) if (!after.contains(nick, Qt::CaseInsensitive)) { removed << nick; watchOnline.remove(nick.toCaseFolded()); }
        if (!removed.isEmpty()) sendWatchList(removed, '-');
        if (!added.isEmpty()) sendWatchList(added, '+');
    }
    // MONITOR replies: 730 online, 731 offline, each a list of targets.
    void watchReply(bool online, const QString& targets) {
        const QStringList people = watchedPeople();
        for (const QString& target : targets.split(',', Qt::SkipEmptyParts)) {
            const QString nick = target.section('!', 0, 0);
            if (!people.contains(nick, Qt::CaseInsensitive)) continue;
            const bool was = watchOnline.contains(nick.toCaseFolded());
            if (online) watchOnline.insert(nick.toCaseFolded()); else watchOnline.remove(nick.toCaseFolded());
            if (was == online) continue;
            const QString text = online ? tr("%1 is online").arg(nick) : tr("%1 went offline").arg(nick);
            statusBar()->showMessage(text, 8000);
            alertUser(tr("Comic Chat"), text, true);
        }
    }
    // A mention, private message or watched person, while the window is not
    // in front: flash the taskbar entry and show a desktop notification.
    void alertUser(const QString& title, const QString& text, bool always = false) {
        if (!always && isActiveWindow()) return;
        QApplication::alert(this);
        if (isActiveWindow() || !QSystemTrayIcon::isSystemTrayAvailable() || !QSystemTrayIcon::supportsMessages()) return;
        if (!alertIcon) {
            alertIcon = new QSystemTrayIcon(windowIcon().isNull() ? QApplication::windowIcon() : windowIcon(), this);
            alertIcon->setToolTip(QStringLiteral(COMIC_CHAT_PRODUCT));
            connect(alertIcon, &QSystemTrayIcon::messageClicked, this, [this] { showNormal(); raise(); activateWindow(); });
            connect(alertIcon, &QSystemTrayIcon::activated, this, [this] { showNormal(); raise(); activateWindow(); });
        }
        alertIcon->show();
        alertIcon->showMessage(title, text.left(200), QSystemTrayIcon::Information, 6000);
    }
    bool mentionsMe(const QString& text) const {
        if (nickName.isEmpty()) return false;
        for (qsizetype at = text.indexOf(nickName, 0, Qt::CaseInsensitive); at >= 0;
             at = text.indexOf(nickName, at + 1, Qt::CaseInsensitive)) {
            const qsizetype end = at + nickName.size();
            const bool before = at == 0 || !text[at - 1].isLetterOrNumber();
            const bool after = end >= text.size() || !text[end].isLetterOrNumber();
            if (before && after) return true;
        }
        return false;
    }
    // Help > Comic Chat Help: the guide, built in, so it works offline.
    void showHelp() {
        if (!helpWindow) {
            helpWindow = new QDialog(this);
            helpWindow->setAttribute(Qt::WA_DeleteOnClose);
            helpWindow->setWindowTitle(tr("Comic Chat Help"));
            helpWindow->resize(720, 620);
            auto* layout = new QVBoxLayout(helpWindow);
            auto* text = new QTextBrowser;
            text->setObjectName("helpText");
            text->setOpenExternalLinks(true);
            text->setMarkdown(QString::fromUtf8(comic_help::kGuide));
            layout->addWidget(text);
            auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close);
            connect(buttons, &QDialogButtonBox::rejected, helpWindow, &QDialog::close);
            layout->addWidget(buttons);
        }
        helpWindow->show();
        helpWindow->raise();
    }
    void requestProfileSelected() {
        auto* item = memberList ? memberList->currentItem() : nullptr;
        if (!item || !registered) return;
        const QString nick = item->text();
        if (nick.compare(nickName, Qt::CaseInsensitive) == 0) { showProfile(nickName, ownProfile()); return; }
        const QString key = nick.toCaseFolded();
        const auto found = profileRequests.constFind(key);
        if (found == profileRequests.cend() ? profileRequests.size() >= 256 : found.value() >= 4) {
            statusBar()->showMessage(tr("Still waiting for %1's profile").arg(nick), 5000);
            return;
        }
        if (!sendRawBytes("PRIVMSG " + nick.toUtf8() + " :" + QByteArray(comic_data::get_info.data(), qsizetype(comic_data::get_info.size())))) return;
        ++profileRequests[key];
        statusBar()->showMessage(tr("Asked %1 for their profile. Only Comic Chat users answer.").arg(nick), 8000);
    }
    // Tools > Your Profile: what others see when they ask for it.
    void editProfile() {
        QDialog dialog(this);
        dialog.setWindowTitle(tr("Your Profile"));
        auto* layout = new QVBoxLayout(&dialog);
        auto* note = new QLabel(tr("People see this when they choose Get Profile on you. Leave it empty for "
                                   "Comic Chat's usual line."));
        note->setWordWrap(true);
        layout->addWidget(note);
        auto* text = new QLineEdit(QSettings().value("profile").toString());
        text->setObjectName("profileText");
        text->setMaxLength(int(comic_data::max_profile));
        text->setPlaceholderText(QString::fromUtf8(comic_data::default_profile.data(), qsizetype(comic_data::default_profile.size())));
        text->setMinimumWidth(380);
        layout->addWidget(text);
        auto* count = new QLabel;
        count->setAlignment(Qt::AlignRight);
        count->setEnabled(false);
        const auto counted = [count, text] {
            count->setText(tr("%1 of %2").arg(text->text().toUtf8().size()).arg(comic_data::max_profile));
        };
        connect(text, &QLineEdit::textChanged, count, counted);
        counted();
        layout->addWidget(count);
        auto* buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel);
        connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
        connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
        layout->addWidget(buttons);
        if (dialog.exec() != QDialog::Accepted) return;
        QSettings().setValue("profile", text->text().trimmed());
        statusBar()->showMessage(tr("Profile saved"), 4000);
    }
    // A room operator, or the room's property, set the room's backdrop.
    void applyRoomBackdrop(int at, const QString& who, const QString& backdrop) {
        if (at < 0 || at >= pages.size()) return;
        auto& page = pages[at];
        const QString title = QString::fromStdString(comic_data::backdrop_title(backdrop.toStdString()));
        if (!page.canvas->setRoomBackdrop(backdrop)) {
            statusBar()->showMessage(tr("%1 uses the backdrop %2, which your art doesn't have")
                .arg(who.isEmpty() ? page.name : who, title), 8000);
            return;
        }
        if (at == activePage) showBackdropChoice();
        if (!who.isEmpty()) page.text->event(TextTranscript::Kind::info, {}, tr("%1 changed the room's backdrop to %2").arg(who, title));
    }
    // The toolbar's backdrop list shows the backdrop on the page.
    void showBackdropChoice() {
        if (!backdropBox) return;
        const QSignalBlocker quiet(backdropBox);
        backdropBox->setCurrentText(canvas->currentBackdrop());
    }
    // Room > Send Backdrop to Room: the original's operator backdrop sync
    // (ChatSyncBackDrop), newest message form first.
    void syncBackdrop() {
        if (!registered || !joined || currentChannel.isEmpty()) { statusBar()->showMessage(tr("Join a room first")); return; }
        if (!session.is_operator(nickName.toStdString())) {
            statusBar()->showMessage(tr("Only room operators can set the room's backdrop"), 6000);
            return;
        }
        if (!maySendTo(currentChannel.toStdString())) return;
        const auto key = comic_data::backdrop_key(canvas->currentBackdrop().toStdString());
        if (key.empty()) return;
        for (const auto& line : comic_data::backdrop_messages(key))
            if (!sendRawBytes("PRIVMSG " + currentChannel.toUtf8() + " :" + QByteArray::fromStdString(line))) return;
        const QString title = QString::fromStdString(comic_data::backdrop_title(key));
        textView->event(TextTranscript::Kind::info, {}, tr("You gave %1 the backdrop %2").arg(currentChannel, title));
        statusBar()->showMessage(tr("Sent the backdrop %1 to %2").arg(title, currentChannel), 6000);
    }
    void sendMessage(QScrollArea *scroll) {
        if (scripts && editingId.isEmpty()) {
            const QString typed = input->toPlainText().trimmed();
            if (!typed.isEmpty() && !typed.contains('\n') && scripts->input(typed.toStdString())) {
                input->clear();
                typingActive = false;
                return;
            }
        }
        if (runCommand()) return;
        if (!registered || !joined || currentChannel.isEmpty()) { statusBar()->showMessage("Join an IRC channel before sending messages"); return; }
        auto encoded=composerPayload();if(encoded.isEmpty())return;
        if(protectedRoom && groupRequired()){
            const bool requested=protectedRoom->submit(encoded);eraseBytes(encoded);
            statusBar()->showMessage(requested?tr("Checking current room membership before encrypted send."):tr("Review the protected room and its confirmed epoch before sending."));
            return;
        }
        if(!maySendTo(currentChannel.toStdString()))return;
        if (protectedDraft) {
            statusBar()->showMessage(tr("This draft was written for an encrypted room. Clear it before sending an unencrypted message."));
            return;
        }
        const bool editing = !editingId.isEmpty();
        if (editing && !capabilities.enabled("draft/message-editing")) {
            cancelCompose(false);
            statusBar()->showMessage(tr("This server does not accept message edits"));
            return;
        }
        const QByteArray head = editing ? "EDIT " + currentChannel.toUtf8() + " " + editingId.toUtf8() + " :"
                                        : "PRIVMSG " + currentChannel.toUtf8() + " :";
        // Think balloons and the emotion wheel's expression ride in the
        // original's pose annotation, ahead of the words.
        const auto mode = std::exchange(composeMode, classic_wire::Mode::say);
        const int emotion = wheel ? wheel->emotion() : -1;
        if (!editing && !encoded.startsWith("\001ACTION") && (!textMode() || mode != classic_wire::Mode::say || emotion >= 0)) {
            const auto& art = canvas->artwork();
            const QString avatar = canvas->localAvatarName();
            if (const auto* pack = art.avatarPack(avatar)) {
                std::vector<ClassicExpression> wanted;
                if (emotion >= 0) wanted.push_back({static_cast<comic_pose::Emotion>(emotion), 1});
                const auto actor = art.select(avatar, wanted);
                auto wirePose = [](const ArtPose& pose, int index) {
                    const int code = pose.wireEmotion == 0 || pose.wireEmotion == 9 ? 1 : pose.wireEmotion;
                    return classic_wire::Pose{index, code, int(pose.intensity * 10)};
                };
                classic_wire::Display info;
                info.requested = emotion >= 0;
                info.mode = mode;
                if (actor.body >= 0 && actor.body < pack->bodies.size()) {
                    const bool single = pack->faces.empty();
                    info.gesture = single ? classic_wire::Pose{actor.body, 1, 0} : wirePose(pack->bodies[actor.body], actor.body);
                    info.expression = single ? wirePose(pack->bodies[actor.body], 0)
                                    : actor.face >= 0 && actor.face < pack->faces.size() ? wirePose(pack->faces[actor.face], actor.face)
                                    : classic_wire::Pose{0, 1, 0};
                    if (pack->wireName != announcedSelf) {
                        const auto announcement = QByteArray("# Appears as ") + pack->wireName.toUtf8();
                        if (!sendRawBytes(head + announcement)) return;
                        canvas->displayData(nickName, announcement.toStdString());
                        announcedSelf = pack->wireName;
                    }
                    encoded.prepend(QByteArray::fromStdString(classic_wire::encode(info, true)));
                }
            }
        }
        if (encoded.contains('\r') || encoded.contains('\n') || encoded.size() > 510 - head.size()) {
            statusBar()->showMessage("Message must fit on one IRC line (510 bytes maximum)"); return;
        }
        QByteArray line = head + encoded;
        if (!editing && !replyToId.isEmpty() && capabilities.enabled("message-tags"))
            line.prepend("@+draft/reply=" + replyToId.toUtf8() + " ");
        if (!sendRawBytes(line)) return;
        typingActive = false;
        if (!editing && !capabilities.enabled("echo-message")) canvas->addWireMessage(nickName,encoded.toStdString());
        cancelCompose(false);
        input->clear();
        scroll->verticalScrollBar()->setValue(scroll->verticalScrollBar()->maximum());
    }
    ComicCanvas *canvas = nullptr;
    QTabBar *roomTabs = nullptr;
    QTextBrowser *statusLog = nullptr;
    QString lastStatus, networkName;
    QListWidget *memberList = nullptr;
    QLabel *membersLabel = nullptr;
    CharacterPreview *preview = nullptr;
    EmotionWheel *wheel = nullptr;
    QHBoxLayout *composeTools = nullptr;
    QAction *callAction = nullptr;
    bool textModeOn = false;
    classic_wire::Mode composeMode = classic_wire::Mode::say;
    std::optional<SavedServer> connectPreset;
    QTextEdit *input = nullptr;
    QPushButton *sendButton = nullptr;
    QScrollArea *transcriptScroll = nullptr;
    QStackedWidget* views = nullptr;
    TextTranscript* textView = nullptr;
    QAction* comicViewAction = nullptr;
    QAction* textViewAction = nullptr;
    QAction* pdfAction = nullptr;
    QAction* printAction = nullptr;
    QTcpSocket *socket = nullptr;
    QByteArray plainOut;  // lines written while handling a read, sealed together
    int outBatch = 0;
    FastConnect *connector = nullptr;
    quint64 connectGeneration = 0;
    QString connectionRoute;
    void socketConnected() {
        if (!useTls) { beginRegistration(); return; }
        statusBar()->showMessage(tr("ArmorTLS handshake with %1 over %2…").arg(serverName, connectionRoute.isEmpty() ? tr("TCP") : connectionRoute));
        startHandshakeWork({});
    }
    std::shared_ptr<ArmorSession> armor;
    bool secureReady = false;
    /// The server certificate was not verified ("Accept invalid server
    /// certificates"). Such a connection is encrypted but not authenticated, so
    /// it never counts as verified TLS for Onyx trust features or secrets.
    bool unverifiedTls = false;
    bool verifiedTls() const { return secureReady && !unverifiedTls; }
    bool allowUnverifiedTls = false;
    // SHA-256 of the one server certificate to accept, for servers with their
    // own certificate. A match counts as verified TLS; anything else is refused.
    QByteArray pinnedServerFingerprint;
    QString pinnedServerText;
    QString clientCertificatePath;
    QByteArray pendingIdentityPem; // handed to the next ArmorTLS start, then wiped
    QLabel *tlsIdentity = nullptr;
    bool handshakePending = false;
    bool closing = false;
    bool closeRequested = false;
    quint64 closeSerial = 0;
    ircv3::Capabilities capabilities;
    ircv3::LineBuffer framer;
    ircv3::ChannelHistory history;
    ircv3::Session session;
    RedactionCache redactionCache;
    QByteArray redactionAccount;
    std::string redactionServer;
    bool redactionBound=false,redactionReadError=false,confirmedRedactionLogin=false;
    ircv3::RoomPolicy roomPolicy;
    QString queuedRoom;
    QAction *historyAction = nullptr, *markReadAction = nullptr;
    PrivateInbox *privateInbox = nullptr;
    DeviceReviewDialog *deviceReview = nullptr;
    QString backupLocation;
    ProtectedRoom* protectedRoom=nullptr;
    QPointer<QDialog> privateTranscript;
    // Room > Room List and Room Properties, while open.
    QPointer<RoomListDialog> roomListDialog;
    QPointer<RoomPropertiesDialog> roomPropertiesDialog;
    QPointer<QDialog> helpWindow;
    QString roomTopic;
    // Tools > Away, as the server last confirmed it (305/306).
    bool awayNow = false;
    QAction* awayAction = nullptr;
    // Tools > Notifications: people watched with MONITOR, and who is online.
    bool monitorSupported = false, monitorSent = false;
    QSet<QString> watchOnline;  // folded nicknames
    QSystemTrayIcon* alertIcon = nullptr;
    // Member > Ignore: the masks you ignored from the menu, by folded nick.
    QHash<QString, QString> menuIgnores;
    QPointer<ComicCanvas> privateCanvas,historicalCanvas;
    QPointer<QDialog> historicalTranscript;
    bool protectedDraft=false;
    bool groupQueued=false;
    bool authenticatedDeviceReview = false;
    QDateTime latestRoomTime, pendingReadTime;
    QTimer historyTimer;
    QTimer attachmentTimer;
    comic_flood::Guard flood;          // flood protection; ignores outlast a connection
    std::deque<QByteArray> pacedLines; // typed lines waiting for the send allowance
    QTimer paceTimer;
    AttachmentMode attachmentMode = AttachmentMode::none;
    QByteArray attachmentToken, savedAccount;
    std::string registrationServer, savedServer;
    QString savedHost;
    quint16 connectionPort = 0, savedPort = 0;
    QTimer authTimer;
    QTimer handshakeTimer{this};
    std::string authMechanism;
    QByteArray authAccount, authSecret;
    std::unique_ptr<ircv3::Scram> scram;
    bool scramAnswered = false, scramFinalAck = false, identifyPending = false;
    ircv3::Message welcomeMessage;
    QString serverName, nickName, pendingChannel, currentChannel;
    // Scripts: mIRC scripts run inside; Python, JavaScript, Java and Rust
    // scripts run as their own processes. What they send goes through the
    // same pacing and encrypted-room checks as what you type.
    struct ScriptHost final : comic_script::Host {
        explicit ScriptHost(ChatWindow& window) : w(window) {}
        ChatWindow& w;
        bool online() const { return w.registered && !w.closing && w.socket && w.socket->state() == QAbstractSocket::ConnectedState; }
        static bool oneLine(const std::string& text) { return text.find_first_of(std::string("\r\n\0", 3)) == std::string::npos; }
        void say(const std::string& target, const std::string& text, bool action) override {
            if (!online() || target.empty() || !oneLine(target + text)) return;
            const std::string body = action ? "\001ACTION " + text + "\001" : text;
            if (!w.sendRawBytes(QByteArray::fromStdString("PRIVMSG " + target + " :" + body))) return;
            if (!w.capabilities.enabled("echo-message"))
                if (auto* view = w.roomView(QString::fromStdString(target))) view->canvas->addWireMessage(w.nickName, body);
        }
        void notice(const std::string& target, const std::string& text) override {
            if (online() && !target.empty() && oneLine(target + text))
                w.sendRawBytes(QByteArray::fromStdString("NOTICE " + target + " :" + text));
        }
        void raw(const std::string& line) override {
            if (online() && !line.empty() && oneLine(line)) w.sendRawBytes(QByteArray::fromStdString(line));
        }
        void echo(const std::string& text) override { w.serverReply(QString::fromStdString(text)); }
        bool command(const std::string& line) override {
            const QString text = QString::fromStdString(line);
            const QString name = text.section(' ', 0, 0).mid(1).toLower();
            static const QStringList own{"msg", "query", "notice", "join", "j", "part", "leave", "nick", "topic", "away",
                                         "back", "whois", "invite", "kick", "memo", "help"};
            if (!text.startsWith('/') || !(own.contains(name) || comic_sysinfo::isCommand(name.toStdString()) ||
                                           comic_flood::isCommand(name.toStdString())))
                return false;
            // The command reads the composer; keep what the user was typing.
            QSignalBlocker quiet(w.input);
            const QString draft = w.input->toPlainText();
            w.input->setPlainText(text);
            w.runCommand();
            w.input->setPlainText(draft);
            return true;
        }
        std::string me() const override { return w.nickName.toStdString(); }
        std::string network() const override { return (w.networkName.isEmpty() ? w.serverName : w.networkName).toStdString(); }
        std::string server() const override { return w.serverName.toStdString(); }
        std::string activeChannel() const override { return w.joined ? w.currentChannel.toStdString() : std::string(); }
        bool connected() const override { return online(); }
        std::vector<comic_script::Member> members(const std::string& channel) const override {
            std::vector<comic_script::Member> out;
            for (const auto& nick : w.session.members(channel)) out.push_back({nick, {}});
            return out;
        }
        std::string clientVersion() const override { return COMIC_CHAT_PRODUCT_VERSION " (Qt)"; }
    };
    ScriptHost scriptHost{*this};
    std::unique_ptr<comic_script::Manager> scripts;
    QTimer scriptTimer;
    void startScripts() {
        QString folder = qEnvironmentVariable("COMIC_CHAT_SCRIPTS_DIR");
        if (folder.isEmpty()) folder = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation) + "/scripts";
        scripts = std::make_unique<comic_script::Manager>(scriptHost, QDir::toNativeSeparators(folder).toStdString());
        scripts->start();
        connect(&scriptTimer, &QTimer::timeout, this, [this] { if (scripts) scripts->tick(); });
        scriptTimer.start(50);
    }
    bool useTls = true, registered = false, joined = false;
    unsigned nickAttempts = 0;  // nicknames the server refused before registration
};

#ifndef COMIC_CHAT_NO_MAIN
int main(int argc, char **argv) {
    QApplication app(argc, argv);
    // The application name also names the settings store, so it stays.
    QApplication::setApplicationName("Comic Chat Portable Preview");
    QApplication::setApplicationVersion(COMIC_CHAT_VERSION);
    QApplication::setOrganizationName("Microsoft Comic Chat contributors");
    // --about-shot FILE saves a picture of the About box and quits (for CI).
    const QStringList args = QCoreApplication::arguments();
    if (const qsizetype at = args.indexOf(QStringLiteral("--about-shot")); at > 0 && at + 1 < args.size()) {
        QApplication::setWindowIcon(ClassicArt::uiIcon("comic-chat-app"));
        QDialog* about = aboutDialog(nullptr);
        about->show();
        QApplication::processEvents();
        return about->grab().save(args.at(at + 1)) ? 0 : 1;
    }
    ChatWindow window;
    window.show();
    return app.exec();
}
#endif
