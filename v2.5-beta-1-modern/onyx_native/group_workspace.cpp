// SPDX-License-Identifier: AGPL-3.0-or-later
#include "group_workspace.h"
#include "private_pose.h"
#include "private_balloon.h"
#ifdef COMIC_CHAT_NATIVE_PAIR_VIEW
#include "private_pair_panel.h"
#endif
#ifdef COMIC_CHAT_NATIVE_PAIR_ROWS
#include "private_pair_binding.h"
#endif
#include <array>
#include <new>
#include "../comic_wire.h"
#include <QPainter>
#include <QAccessible>
#include <QTimer>
#include <QKeyEvent>
#include <QPushButton>
#include <QHeaderView>
#include <QScrollArea>
#include <QTabWidget>
#include <QScreen>
namespace {
class PrivateMessageTable final : public QTableWidget {
  public:
    using QTableWidget::QTableWidget;

  protected:
    void keyPressEvent(QKeyEvent *e) override {
        if (e->matches(QKeySequence::Copy) || e->matches(QKeySequence::Cut)) {
            e->accept();
            return;
        }
        QTableWidget::keyPressEvent(e);
    }
};
// One owned CPU raster per protected window. No private text goes into a pixmap cache.
struct BalloonRaster {
    std::array<unsigned, classic_private_balloon::width * classic_private_balloon::height> pixels{};
    ~BalloonRaster() {
        volatile unsigned *words = pixels.data();
        for (size_t i = 0; i < pixels.size(); ++i)
            words[i] = 0;
    }
};
#ifdef COMIC_CHAT_NATIVE_PAIR_VIEW
// The latest two distinct speakers, drawn together by the original renderer.
struct PairRaster {
    std::array<unsigned, classic_private_pair_panel::width * classic_private_pair_panel::height> pixels{};
    void wipe() {
        volatile unsigned *words = pixels.data();
        for (size_t i = 0; i < pixels.size(); ++i)
            words[i] = 0;
    }
    ~PairRaster() { wipe(); }
};
class PrivatePairPanel final : public QWidget {
  public:
    explicit PrivatePairPanel(QWidget *parent) : QWidget(parent), raster(new PairRaster) {
        setObjectName("nativePrivatePair");
        setFixedSize(classic_private_pair_panel::width, classic_private_pair_panel::height);
        setAttribute(Qt::WA_TransparentForMouseEvents);
        setContextMenuPolicy(Qt::NoContextMenu);
        setFocusPolicy(Qt::NoFocus);
        setAccessibleName(QObject::tr("Latest two speakers"));
        hide();
    }
    unsigned *pixels() { return raster->pixels.data(); }
    size_t count() const { return raster->pixels.size(); }
    void forget() {
        raster->wipe();
        setAccessibleDescription({});
        hide();
        update();
    }

  protected:
    void paintEvent(QPaintEvent *) override {
        QPainter painter(this);
        constexpr int width = classic_private_pair_panel::width, height = classic_private_pair_panel::height;
        const QImage surface(reinterpret_cast<const uchar *>(raster->pixels.data()), width, height,
                             width * int(sizeof(unsigned)), QImage::Format_RGB32);
        painter.drawImage(0, 0, surface);
    }

  private:
    std::unique_ptr<PairRaster> raster;
};
#endif
class PrivateDraft final : public QLineEdit {
  public:
    using QLineEdit::QLineEdit;
    bool restrictCopy = false;
  protected:
    void keyPressEvent(QKeyEvent *event) override {
        if (restrictCopy && (event->matches(QKeySequence::Copy) || event->matches(QKeySequence::Cut))) {
            event->accept();
            return;
        }
        QLineEdit::keyPressEvent(event);
    }
};
class PrivatePoseCell final : public QWidget {
  public:
    PrivatePoseCell(QImage image, std::unique_ptr<BalloonRaster> balloon, QWidget *parent)
        : QWidget(parent), image(std::move(image)), balloon(std::move(balloon)) {
        setObjectName("nativePrivatePose");
        setFixedSize(this->balloon ? QSize(classic_private_balloon::width, classic_private_balloon::height + classic_pose::side)
                                   : this->image.size());
        setAttribute(Qt::WA_TransparentForMouseEvents);
        setContextMenuPolicy(Qt::NoContextMenu);
        setFocusPolicy(Qt::NoFocus);
    }
    BalloonRaster *surface() const { return balloon.get(); }
    bool forgetBalloon() {
        if (!balloon)
            return false;
        balloon.reset();
        setFixedSize(image.size());
        update();
        return true;
    }
    void forget() {
        forgetBalloon();
        image = {};
        hide();
    }

  protected:
    void paintEvent(QPaintEvent *) override {
        QPainter painter(this);
        if (balloon) {
            constexpr int width = classic_private_balloon::width, height = classic_private_balloon::height;
            const QImage surface(reinterpret_cast<const uchar *>(balloon->pixels.data()), width, height,
                                 width * int(sizeof(unsigned)), QImage::Format_RGB32);
            painter.fillRect(rect(), palette().base());
            painter.drawImage(0, 0, surface);
            painter.drawImage((width - image.width()) / 2, height, image);
        } else {
            painter.drawImage(0, 0, image);
        }
    }

  private:
    QImage image;
    std::unique_ptr<BalloonRaster> balloon;
};
} // namespace

void NativeGroupWorkspace::erase(QByteArray &s) {
    volatile char *ptr = s.data();
    for (qsizetype i = 0; i < s.size(); ++i)
        ptr[i] = 0;
    s.clear();
}
NativeGroupWorkspace::NativeGroupWorkspace(DeviceReviewDialog &d, const onyx::VaultScope &scope,
                                           const QByteArray &nick, const QString &backups, Dispatch fn)
    : devices(d), dispatch(std::move(fn)), server(scope.server) {
    ProtectedRoom::Host host{};
    host.canUse = [this] { return state(group_authenticated); };
    host.capable = [this] { return state(group_capable); };
    host.required = [this] { return state(group_required); };
    host.directoryBusy = [this] { return devices.usingDirectory(); };
    host.channel = [this] { return target; };
    host.trusted = [this](const onyx::Peer &p) { return devices.trusts(p); };
    host.requestCaps = [this] { return call(group_request_caps) != 0; };
    host.sendCommand = [this](const QByteArray &wire) {
        if (!call(group_command, wire))
            return false;
        if (wire.startsWith("CREATE "))
            requestedRoom = wire.mid(7);
        return true;
    };
    host.sendProtected = [this](const QByteArray &wire) { return call(group_sealed, wire) != 0; };
    host.cancelProtectedQueue = [this] { call(group_cancel_queue); };
    host.holdPolicy = [this] { call(group_hold_policy); };
    host.readPolicy = [this] { call(group_read_policy); };
    host.submitVerified = [this](const QByteArray &hash) { completeSend(hash); };
    host.clearTransient = [this] { clear(); };
    host.showDeferred = [this](const ircv3::Message &m, QByteArray &clear, bool identified) {
        display(m, clear, identified);
    };
    host.refreshHistory = [] { return false; };
    host.clearHistorical = [] {};
    host.showHistorical = [](const ircv3::Message &, QByteArray &) {};
    room = std::make_unique<ProtectedRoom>(nullptr, std::move(host), backups);
#ifdef COMIC_CHAT_NATIVE_PAIR_ROWS
    pairBinding=new PrivatePairBinding(*room);
#endif
#ifdef COMIC_CHAT_NATIVE_PAIR_VIEW
    pairBinding->changed = [this] { refreshPair(); };
#endif
    // Original Windows history import is not wired to this view.
    for (const char *id : {"groupHistory", "groupBrowseBackup", "groupPreviewBackup", "groupOpenBackup",
                           "groupBackupFile", "groupRecoveryPassword"}) {
        if (auto *field = room->findChild<QWidget *>(id)) {
            if (auto *label = static_cast<QFormLayout *>(room->layout())->labelForField(field))
                label->hide();
            field->hide();
        }
    }
    auto *form = static_cast<QFormLayout *>(room->layout());
    transcript = new PrivateMessageTable(0, 2, room.get());
    transcript->setObjectName("nativePrivateTranscript");
    transcript->setHorizontalHeaderLabels({QObject::tr("Sender"), QObject::tr("Message")});
    transcript->horizontalHeader()->setStretchLastSection(true);
    transcript->verticalHeader()->hide();
    transcript->setEditTriggers(QAbstractItemView::NoEditTriggers);
#ifdef COMIC_CHAT_NATIVE_PAIR_ROWS
    pairBinding->bindModel(transcript->model());
#endif
    transcript->setSelectionMode(QAbstractItemView::NoSelection);
    transcript->setDragEnabled(false);
    transcript->setFocusPolicy(Qt::NoFocus);
    transcript->setContextMenuPolicy(Qt::NoContextMenu);
    form->addRow(QObject::tr("Private conversation"), transcript);
    draft = new PrivateDraft(room.get());
    draft->setObjectName("nativePrivateDraft");
    draft->setMaxLength(3031);
    draft->setInputMethodHints(Qt::ImhSensitiveData | Qt::ImhNoPredictiveText);
    draft->setDragEnabled(false);
    draft->setAcceptDrops(false);
    form->addRow(QObject::tr("Protected text"), draft);
    auto *send = new QPushButton(QObject::tr("Send protected text"), room.get());
    send->setObjectName("nativePrivateSend");
    form->addRow(send);
    QObject::connect(send, &QPushButton::clicked, room.get(), [this] {
        auto encoded = draft->text().toUtf8();
        if (encoded.size() > 3031) {
            erase(encoded);
            room->findChild<QLabel *>("groupStatus")
                ->setText(QObject::tr("Protected text is limited to 3031 UTF-8 bytes."));
            return;
        }
        if (!room->submit(encoded))
            room->findChild<QLabel *>("groupStatus")
                ->setText(QObject::tr("Verify the current room and its epoch before sending."));
        erase(encoded);
    });
    devices.directoryReviewed = [this](const QByteArray &a, const QList<onyx::Peer> &p, bool complete) {
        room->reviewedDirectory(a, p, complete);
    };
    QObject::connect(room.get(), &QDialog::finished, room.get(), [this] { clear(); });
    room->bind(scope, nick);
}
void NativeGroupWorkspace::enableBalloonView(BalloonRenderer renderer) {
    if (drawBalloon)
        return;
    drawBalloon = std::move(renderer);

    // Admission controls and the live comic each need their own usable viewport.
    auto *form = static_cast<QFormLayout *>(room->layout());
    auto *send = room->findChild<QPushButton *>("nativePrivateSend");
    auto *status = room->findChild<QLabel *>("groupStatus");
    auto detachRow = [form](QWidget *field) {
        auto row = form->takeRow(field);
        if (row.labelItem) {
            delete row.labelItem->widget();
            delete row.labelItem;
        }
        delete row.fieldItem;
    };
    detachRow(transcript);
    detachRow(draft);
    detachRow(send);
    detachRow(status);

    auto *security = new QWidget;
    security->setLayout(form);
    auto *scroll = new QScrollArea;
    scroll->setWidgetResizable(true);
    scroll->setWidget(security);
    auto *conversation = new QWidget;
    auto *chatLayout = new QVBoxLayout(conversation);
    chatLayout->addWidget(transcript, 1);
    auto *composer = new QHBoxLayout;
    composer->addWidget(new QLabel(QObject::tr("Protected text")));
    composer->addWidget(draft, 1);
    composer->addWidget(send);
    chatLayout->addLayout(composer);
    auto *tabs = new QTabWidget;
    tabs->addTab(conversation, QObject::tr("Conversation"));
    tabs->addTab(scroll, QObject::tr("Room security"));
    auto *layout = new QVBoxLayout(room.get());
    layout->addWidget(tabs, 1);
    layout->addWidget(status);
    const QRect available = room->screen()->availableGeometry();
    room->resize(QSize(760, 540).boundedTo(available.size() - QSize(32,48)));
    transcript->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    static_cast<PrivateDraft *>(draft)->restrictCopy = true;
    draft->setContextMenuPolicy(Qt::NoContextMenu);
}
#ifdef COMIC_CHAT_NATIVE_PAIR_VIEW
void NativeGroupWorkspace::enablePairView(PairRenderer renderer) {
    // The pair panel sits above the transcript in the balloon view's conversation tab.
    if (drawPair || !drawBalloon || !renderer || !transcript->parentWidget())
        return;
    auto *chat = qobject_cast<QVBoxLayout *>(transcript->parentWidget()->layout());
    if (!chat)
        return;
    drawPair = std::move(renderer);
    pairPanel = new PrivatePairPanel(transcript->parentWidget());
    chat->insertWidget(0, pairPanel, 0, Qt::AlignHCenter);
}
void NativeGroupWorkspace::refreshPair() {
    if (!pairPanel)
        return;
    auto *panel = static_cast<PrivatePairPanel *>(pairPanel);
    PairSnapshot snapshot{};
    struct Wipe {
        PairSnapshot &s;
        ~Wipe() {
            auto *bytes = reinterpret_cast<volatile unsigned char *>(&s);
            for (size_t i = 0; i < sizeof(s); ++i)
                bytes[i] = 0;
        }
    } wipe{snapshot};
    // The binding rechecks the room epoch, both members, both rows and the
    // digest of each decrypted speech before releasing them.
    const auto revision = pairBinding->revision();
    bool drawn = !revision.isEmpty() && room->isVisible() && pairBinding->snapshot(revision, *transcript, snapshot);
    if (drawn) {
        PairSpeech first{snapshot.speech[0].avatar, snapshot.speech[0].face, snapshot.speech[0].torso,
                         QByteArrayView(snapshot.speech[0].text.data())};
        PairSpeech second{snapshot.speech[1].avatar, snapshot.speech[1].face, snapshot.speech[1].torso,
                          QByteArrayView(snapshot.speech[1].text.data())};
        drawn = drawPair(target, first, second, panel->pixels(), panel->count());
    }
    if (!drawn) {
        panel->forget();
        return;
    }
    panel->show();
    panel->update();
    if (QAccessible::isActive()) {
        QAccessibleEvent event(panel, QAccessible::NameChanged);
        QAccessible::updateAccessibility(&event);
    }
}
#endif
void NativeGroupWorkspace::endNavigation() {
    ++messageRevision;
    pageIndex = 0;
    delete pageBar;
    pageBar = nullptr;
}
void NativeGroupWorkspace::addNavigation(int row, unsigned count, std::string_view original) {
    // Each pair of buttons belongs to one admitted message, even if the next row has identical text.
    const auto revision = messageRevision;
    const auto bodyHash = QCryptographicHash::hash(QByteArrayView(original.data(),qsizetype(original.size())),
                                                   QCryptographicHash::Sha256);
    pageIndex = 0;
    const QPersistentModelIndex body(transcript->model()->index(row,1));
    auto *conversation = transcript->parentWidget();
    auto *bar = pageBar = new QWidget(conversation);
    bar->setObjectName("nativePrivatePageControls");
    bar->setToolTip(QObject::tr("One live speaker, up to eight pages and 512 UTF-8 bytes. The original font must be able to display the text."));
    auto *line = new QHBoxLayout(bar);
    line->setContentsMargins(0,0,0,0);
    auto *previous = new QPushButton(QObject::tr("Previous"),bar);
    auto *next = new QPushButton(QObject::tr("Next"),bar);
    auto *position = new QLabel(bar);
    previous->setObjectName("nativePrivatePreviousPage");
    next->setObjectName("nativePrivateNextPage");
    position->setObjectName("nativePrivatePagePosition");
    previous->setAccessibleName(QObject::tr("Previous protected speech page"));
    next->setAccessibleName(QObject::tr("Next protected speech page"));
    previous->setAutoDefault(false);
    next->setAutoDefault(false);
    QWidget::setTabOrder(previous,next);
    QWidget::setTabOrder(next,draft);
    line->addStretch();
    line->addWidget(previous);
    line->addWidget(position);
    line->addWidget(next);
    line->addStretch();
    static_cast<QVBoxLayout*>(conversation->layout())->insertWidget(1,bar);
    conversation->layout()->activate();
    // Inserting the controls changes the table viewport after its first scroll.
    // Keep the whole current pose and speech together after Qt settles the row.
    QTimer::singleShot(0,bar,[this,revision,body]{
        if (revision==messageRevision && body.isValid())
            transcript->scrollTo(body.sibling(body.row(),2),QAbstractItemView::PositionAtBottom);
    });
    auto setPage = [previous,next,position,count](unsigned page) {
        const bool moveToNext = page==0 && previous->hasFocus();
        const bool moveToPrevious = page+1==count && next->hasFocus();
        previous->setEnabled(page>0);
        next->setEnabled(page+1<count);
        if (moveToNext) next->setFocus(Qt::OtherFocusReason);
        if (moveToPrevious) previous->setFocus(Qt::OtherFocusReason);
        const QString caption = QObject::tr("Page %1 of %2").arg(page+1).arg(count);
        position->setText(caption);
        position->setAccessibleName(caption);
    };
    setPage(0);
    auto turn = [this,bar,body,bodyHash,revision,count,position,setPage](int step) {
        if (bar != pageBar || revision != messageRevision || !body.isValid() ||
            body.row() != transcript->rowCount()-1 || !bar->isVisible()) return;
        auto *cell = static_cast<PrivatePoseCell*>(transcript->cellWidget(body.row(),2));
        auto *surface = cell ? cell->surface() : nullptr;
        if (!surface) return;
        const int desired = int(pageIndex) + step;
        if (desired < 0 || unsigned(desired) >= count) return;
        auto text = body.data(Qt::DisplayRole).toString().toUtf8();
        unsigned total = 0;
        const bool rendered = QCryptographicHash::hash(text,QCryptographicHash::Sha256)==bodyHash &&
                              drawPage(target,{text.constData(),size_t(text.size())},unsigned(desired),
                                       surface->pixels.data(),surface->pixels.size(),total);
        erase(text);
        if (!rendered || total != count) {
            cell->forgetBalloon();
            bar->setEnabled(false);
            bar->hide();
            QTimer::singleShot(0,room.get(),[this,revision]{
                if (revision==messageRevision) endNavigation();
            });
            transcript->viewport()->repaint();
            return;
        }
        pageIndex = unsigned(desired);
        setPage(unsigned(desired));
        cell->update();
        if (QAccessible::isActive()) {
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
            QAccessibleAnnouncementEvent announcement(position,position->text());
#else
            QAccessibleEvent announcement(position,QAccessible::NameChanged);
#endif
            QAccessible::updateAccessibility(&announcement);
        }
    };
    QObject::connect(previous,&QPushButton::clicked,bar,[turn]{turn(-1);});
    QObject::connect(next,&QPushButton::clicked,bar,[turn]{turn(1);});
}
void NativeGroupWorkspace::forgetLastBalloon() {
    endNavigation();
    // Only the latest row can own a private speech raster.
    const int row = transcript->rowCount() - 1;
    if (row >= 0 && transcript->columnCount() > 2)
        if (auto *cell = static_cast<PrivatePoseCell *>(transcript->cellWidget(row, 2)); cell && cell->forgetBalloon()) {
            transcript->setColumnWidth(2, classic_pose::side);
            transcript->resizeRowToContents(row);
            transcript->setRowHeight(row, qMax(transcript->rowHeight(row), classic_pose::side));
        }
}
void NativeGroupWorkspace::clear() {
#ifdef COMIC_CHAT_NATIVE_PAIR_ROWS
    if (pairBinding) pairBinding->clear();
#endif
    endNavigation();
    actors.clear();
    portraits.clear();
    if (draft)
        draft->setText({});
    if (transcript) {
        if (transcript->columnCount() > 2)
            for (int i = 0; i < transcript->rowCount(); ++i)
                if (auto *cell = transcript->cellWidget(i, 2))
                    static_cast<PrivatePoseCell *>(cell)->forget();
        transcript->setRowCount(0);
        if (drawBalloon && transcript->isVisible())
            transcript->viewport()->repaint();
    }
}
void NativeGroupWorkspace::select(QByteArray name) {
    name = room->canonicalTarget(std::move(name));
    if (target == name)
        return;
    target = std::move(name);
    room->select(target);
    required = state(group_required);
    room->setWindowTitle(QObject::tr("Protected Onyx room — %1").arg(QString::fromUtf8(target)));
}
void NativeGroupWorkspace::present(QByteArray name) {
    if (!name.isEmpty())
        select(std::move(name));
    room->show();
    room->raise();
    room->activateWindow();
}
void NativeGroupWorkspace::reset() {
    devices.directoryReviewed = {};
    room->reset();
    requestedRoom.clear();
    target.clear();
}
// Only authenticated, live senders can declare the original local AVB they use.
// The renderer sees catalog and pose indices. It never receives a message or URL.
bool NativeGroupWorkspace::poseMessage(const ircv3::Message &message, std::string_view &wire, QImage &image, bool &singleSpeech) {
    if (!drawPose)
        return false;
    const auto identity = message.tags.find("account");
    if (identity == message.tags.end() || !identity->second || identity->second->empty() ||
        identity->second->size() > 64 || *identity->second == "*")
        return false;
    const auto sender = QByteArray::fromStdString(*identity->second).toLower() + '\0' +
                        QByteArray::fromStdString(message.prefix).split('!').front().toLower();
    constexpr std::string_view prefix = "# Appears as ";
    if (wire.starts_with(prefix)) {
        wire.remove_prefix(prefix.size());
        const auto name = wire.substr(0, wire.find_first_of(".,) "));
        const int id =
            name.size() <= 32
                ? classic_pose::index(QByteArray(name.data(), qsizetype(name.size())).toLower().toStdString())
                : -1;
        if (id < 0)
            actors.remove(sender);
        else if (actors.contains(sender) || actors.size() < 128)
            actors.insert(sender, id);
        return true;
    }
    if (!actors.contains(sender) || !wire.starts_with("(#"))
        return false;
    const auto end = wire.find(") ");
    if (end == wire.npos)
        return false;
    const auto pose = classic_wire::display(wire.substr(1, end - 1));
    if (!pose)
        return false;
    const int id = actors.value(sender), face = pose->expression.index, torso = pose->gesture.index;
    if (face < 0 || face > 127 || torso < 0 || torso > 127)
        return false;
    const quint32 key = (quint32(id) << 16) | (quint32(face) << 8) | quint32(torso);
    if (auto *cached = portraits.object(key))
        image = *cached;
    else {
        QImage created(classic_pose::side, classic_pose::side, QImage::Format_RGB32);
        if (!created.isNull() &&
            drawPose(target, id, face, torso, reinterpret_cast<unsigned *>(created.bits()),
                     size_t(classic_pose::side * classic_pose::side))) {
            image = created;
            portraits.insert(key, new QImage(std::move(created)));
        }
    }
    if (!image.isNull()) {
        // Only the exact original, single normal-speech annotation can get a balloon.
        singleSpeech = pose->mode == classic_wire::Mode::say && pose->addressees.empty() &&
                       wire.substr(0, end + 2) == classic_wire::encode(*pose, true);
        wire.remove_prefix(end + 2);
    }
    return false;
}
void NativeGroupWorkspace::display(const ircv3::Message &m, QByteArray &body, bool identified) {
    if (!state(group_required) || body.isEmpty() || !identified || m.tags.contains("label") ||
        m.tags.contains("batch"))
        return;
    const auto sender =
        identified ? QString::fromStdString(m.prefix).section('!', 0, 0) : QObject::tr("Room history");
    std::string_view wire(body.constData(), size_t(body.size()));
#ifdef COMIC_CHAT_NATIVE_PAIR_ROWS
    const auto originalWire=wire;
    const auto tag=m.tags.find("account");
    const auto account=tag!=m.tags.end() && tag->second ? QByteArray::fromStdString(*tag->second).toLower() : QByteArray{};
    const auto nick=QByteArray::fromStdString(m.prefix).split('!').first();
    pairBinding->replace(account);
#endif
    QImage pose;
    bool singleSpeech = false;
    if (drawBalloon)
        forgetLastBalloon();
    if (identified && poseMessage(m, wire, pose, singleSpeech))
        return;
    if (transcript->rowCount() == 128) {
        if (transcript->columnCount() > 2)
            if (auto *cell = transcript->cellWidget(0, 2))
                static_cast<PrivatePoseCell *>(cell)->forget();
        transcript->removeRow(0);
    }
    const auto row = transcript->rowCount();
    transcript->insertRow(row);
    transcript->setItem(row, 0, new QTableWidgetItem(sender));
    transcript->setItem(row, 1, new QTableWidgetItem(QString::fromUtf8(wire.data(), qsizetype(wire.size()))));
    transcript->resizeRowToContents(row);
    if (!pose.isNull()) {
        if (transcript->columnCount() < 3) {
            transcript->setColumnCount(3);
            transcript->setHorizontalHeaderItem(2, new QTableWidgetItem(QObject::tr("Character")));
            transcript->horizontalHeader()->setStretchLastSection(false);
            transcript->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
            transcript->setColumnWidth(2, classic_pose::side);
        }
        std::unique_ptr<BalloonRaster> raster;
        unsigned pages = 0;
        if (drawBalloon && room->isVisible() && singleSpeech && !wire.empty() &&
            (wire.size() <= 192 || (drawPage && wire.size() <= 512))) {
            raster.reset(new (std::nothrow) BalloonRaster);
            if (raster) {
                const bool single = wire.size() <= 192 &&
                    drawBalloon(target,wire,raster->pixels.data(),raster->pixels.size());
                if (!single && (!drawPage || !drawPage(target,wire,0,raster->pixels.data(),raster->pixels.size(),pages)))
                    raster.reset();
            }
        }
        auto *cell = new PrivatePoseCell(std::move(pose), std::move(raster), transcript);
        transcript->setCellWidget(row, 2, cell);
        if (pages > 1 && pages <= 8)
            addNavigation(row,pages,wire);
        transcript->setColumnWidth(2, cell->width() + 1);
        transcript->setRowHeight(row, qMax(transcript->rowHeight(row), cell->height() + 1));
    }
#ifdef COMIC_CHAT_NATIVE_PAIR_ROWS
    if (singleSpeech && transcript->cellWidget(row,2) && !wire.empty() && wire.size()<=64 &&
        std::all_of(wire.begin(),wire.end(),[](unsigned char c){return c>=32 && c<=126;})) {
        const auto annotation=classic_wire::display(originalWire.substr(1,originalWire.find(") ")-1));
        const int avatar=actors.value(account+'\0'+nick.toLower(),-1);
        if (annotation && avatar>=0)
            pairBinding->record(account,nick,QByteArrayView(wire.data(),qsizetype(wire.size())),
                                transcript->model()->index(row,1),transcript->cellWidget(row,2),avatar,
                                annotation->expression.index,annotation->gesture.index);
    }
#endif
    transcript->scrollToBottom();
}
void NativeGroupWorkspace::completeSend(const QByteArray &digest) {
    auto encoded = draft->text().toUtf8();
    if (QCryptographicHash::hash(encoded, QCryptographicHash::Sha256) != digest) {
        erase(encoded);
        return;
    }
    const auto sealed = room->sealValidated(encoded);
    erase(encoded);
    if (!sealed.isEmpty() && call(group_sealed, "@+onyx/e2ee=mls PRIVMSG " + target + " :" + sealed))
        draft->setText({});

}
#ifdef COMIC_CHAT_NATIVE_PAIR_BINDING
bool NativeGroupWorkspace::snapshotPair(QByteArrayView selected,QByteArrayView revision,PairSnapshot& out) const {
    return pairBinding && room && transcript && !target.isEmpty() &&
           target==room->canonicalTarget(selected.toByteArray()) && room->matches(target) &&
           pairBinding->snapshot(revision,*transcript,out);
}
#endif
void NativeGroupWorkspace::receive(const ircv3::Message &m, const QByteArray &nick) {
    const auto from = QByteArray::fromStdString(m.prefix);
    if (!m.tags.contains("label") && !m.tags.contains("batch") && m.command == "JOIN" &&
        !m.parameters.empty() && from.contains('!') &&
        from.split('!').first().compare(nick, Qt::CaseInsensitive) == 0 &&
        (target.isEmpty() || room->canonicalTarget(QByteArray::fromStdString(m.parameters[0])) ==
                                 room->canonicalTarget(requestedRoom))) {
        select(QByteArray::fromStdString(m.parameters[0]));
        requestedRoom.clear();
    }
    const bool now = state(group_required);
    if (now != required) {
        required = now;
        room->policyChanged();
        if (!required)
            clear();
    }
    // This workspace has no correlated history reader. A tagged ciphertext cannot
    // establish a live actor or be attributed to a live speaker.
    if (m.command == "PRIVMSG" && (m.tags.contains("batch") || m.tags.contains("label")) &&
        ircv3::encrypted_room_message(m))
        return;
    room->observe(m);
    if (required && m.command == "PRIVMSG" && ircv3::encrypted_room_message(m)) {
        auto body = room->open(m);
        if (!body.isEmpty()) {
            display(m, body, true);
            erase(body);
        }
    }
}
