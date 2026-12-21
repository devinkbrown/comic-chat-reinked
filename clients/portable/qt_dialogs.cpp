// SPDX-License-Identifier: MIT
#include "qt_dialogs.h"

#include "floodguard.h"
#include "scripting.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDesktopServices>
#include <QDialogButtonBox>
#include <QDir>
#include <QFormLayout>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPixmap>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRandomGenerator>
#include <QRadioButton>
#include <QScrollBar>
#include <QSpinBox>
#include <QTimer>
#include <QTreeWidget>
#include <QUrl>
#include <QVBoxLayout>

#include <chrono>

namespace {

using comic_flood::Settings;

// The limits, as rows of "count in seconds".
struct LimitRow {
    const char* label;
    const char* name;
    int Settings::*count;
    int Settings::*seconds;
    int most;
};

const LimitRow limits[] = {
    {QT_TRANSLATE_NOOP("FloodDialog", "Lines from one person"), "floodLines", &Settings::lines, &Settings::lineSeconds, 100},
    {QT_TRANSLATE_NOOP("FloodDialog", "Bytes of text from one person"), "floodBytes", &Settings::bytes, &Settings::byteSeconds, 100000},
    {QT_TRANSLATE_NOOP("FloodDialog", "The same line again"), "floodRepeats", &Settings::repeats, &Settings::repeatSeconds, 100},
    {QT_TRANSLATE_NOOP("FloodDialog", "The same line from several people"), "floodSpam", &Settings::spam, &Settings::spamSeconds, 100},
    {QT_TRANSLATE_NOOP("FloodDialog", "CTCP requests from one person"), "floodCtcps", &Settings::ctcps, &Settings::ctcpSeconds, 100},
    {QT_TRANSLATE_NOOP("FloodDialog", "Nick changes"), "floodNicks", &Settings::nicks, &Settings::nickSeconds, 100},
    {QT_TRANSLATE_NOOP("FloodDialog", "Joins and leaves"), "floodCycles", &Settings::cycles, &Settings::cycleSeconds, 100},
    {QT_TRANSLATE_NOOP("FloodDialog", "Lines from everyone in the room"), "floodRoom", &Settings::roomLines, &Settings::roomSeconds, 1000},
};

QSpinBox* spin(const QString& name, int least, int most, const QString& suffix = {}) {
    auto* box = new QSpinBox;
    box->setObjectName(name);
    box->setRange(least, most);
    box->setSuffix(suffix);
    return box;
}

QString timeLeft(const comic_flood::Ignore& ignore) {
    if (!ignore.until) return FloodDialog::tr("until removed");
    const auto left = std::chrono::duration_cast<std::chrono::seconds>(*ignore.until - comic_flood::Clock::now()).count();
    if (left >= 60) return FloodDialog::tr("%1 min left").arg((left + 59) / 60);
    return FloodDialog::tr("%1 s left").arg(std::max<long long>(left, 0));
}

} // namespace

FloodDialog::FloodDialog(QWidget* parent, comic_flood::Guard& guard) : QDialog(parent), guard_(guard) {
    setObjectName("floodDialog");
    setWindowTitle(tr("Flood Protection"));

    enabled_ = new QCheckBox(tr("&Ignore people who flood"));
    enabled_->setObjectName("floodEnabled");
    enabled_->setToolTip(tr("Hides a flood and ignores whoever sent it for a while. Joins, leaves and nick "
                            "changes are still tracked, only not announced."));
    pace_ = new QCheckBox(tr("&Pace what I send, so the server never drops me for flooding"));
    pace_->setObjectName("floodPace");
    pace_->setToolTip(tr("A short burst goes at once, then about a line every two seconds, like the "
                         "server's own limit. Replies the client sends for you are never held."));

    auto* grid = new QGridLayout;
    grid->addWidget(new QLabel(tr("<b>A flood is</b>")), 0, 0);
    int row = 1;
    for (const auto& limit : limits) {
        auto* count = spin(QString(limit.name), 1, limit.most);
        auto* seconds = spin(QString(limit.name) + "Seconds", 1, 3600, tr(" s"));
        auto* label = new QLabel(tr(limit.label));
        label->setBuddy(count);
        grid->addWidget(label, row, 0);
        grid->addWidget(count, row, 1);
        grid->addWidget(new QLabel(tr("in")), row, 2);
        grid->addWidget(seconds, row, 3);
        boxes_ << count << seconds;
        ++row;
    }
    auto* newcomer = spin("floodNewcomer", 0, 3600, tr(" s"));
    newcomer->setToolTip(tr("While the room floods, people who just joined are not shown for this long."));
    auto* minutes = spin("floodIgnoreMinutes", 1, 1440, tr(" min"));
    boxes_ << newcomer << minutes;
    auto* extra = new QFormLayout;
    extra->addRow(tr("Hold back newcomers while the room floods for"), newcomer);
    extra->addRow(tr("Ignore a flooder for"), minutes);

    auto* limitsBox = new QGroupBox(tr("Limits"));
    auto* limitsLayout = new QVBoxLayout(limitsBox);
    limitsLayout->addLayout(grid);
    limitsLayout->addLayout(extra);

    ignores_ = new QListWidget;
    ignores_->setObjectName("floodIgnores");
    ignores_->setSelectionMode(QAbstractItemView::ExtendedSelection);
    auto* remove = new QPushButton(tr("&Remove"));
    remove->setObjectName("floodRemove");
    auto* clear = new QPushButton(tr("Remove &All"));
    clear->setObjectName("floodClear");
    auto* ignoreButtons = new QVBoxLayout;
    ignoreButtons->addWidget(remove);
    ignoreButtons->addWidget(clear);
    ignoreButtons->addStretch();
    auto* ignoreBox = new QGroupBox(tr("Ignored now"));
    auto* ignoreLayout = new QHBoxLayout(ignoreBox);
    ignoreLayout->addWidget(ignores_, 1);
    ignoreLayout->addLayout(ignoreButtons);
    connect(remove, &QPushButton::clicked, this, [this] {
        for (auto* item : ignores_->selectedItems()) guard_.unignore(item->data(Qt::UserRole).toString().toStdString());
        refreshIgnores();
    });
    connect(clear, &QPushButton::clicked, this, [this] {
        guard_.clearIgnores();
        refreshIgnores();
    });
    connect(ignores_, &QListWidget::itemSelectionChanged, this,
            [this, remove] { remove->setEnabled(!ignores_->selectedItems().isEmpty()); });
    remove->setEnabled(false);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel | QDialogButtonBox::RestoreDefaults);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(buttons->button(QDialogButtonBox::RestoreDefaults), &QPushButton::clicked, this, [this] { fill(Settings{}); });
    connect(enabled_, &QCheckBox::toggled, limitsBox, &QWidget::setEnabled);

    auto* layout = new QVBoxLayout(this);
    layout->addWidget(enabled_);
    layout->addWidget(limitsBox);
    layout->addWidget(pace_);
    layout->addWidget(ignoreBox, 1);
    layout->addWidget(buttons);

    fill(guard_.settings());
    refreshIgnores();
    auto* ticker = new QTimer(this);
    connect(ticker, &QTimer::timeout, this, &FloodDialog::refreshIgnores);
    ticker->start(1000);
}

void FloodDialog::fill(const Settings& settings) {
    enabled_->setChecked(settings.enabled);
    pace_->setChecked(settings.pace);
    int box = 0;
    for (const auto& limit : limits) {
        boxes_[box++]->setValue(settings.*limit.count);
        boxes_[box++]->setValue(settings.*limit.seconds);
    }
    boxes_[box++]->setValue(settings.newcomerSeconds);
    boxes_[box++]->setValue(settings.ignoreMinutes);
}

void FloodDialog::refreshIgnores() {
    QStringList chosen;
    for (auto* item : ignores_->selectedItems()) chosen << item->data(Qt::UserRole).toString();
    ignores_->clear();
    for (const auto& ignore : guard_.ignores()) {
        const QString mask = QString::fromStdString(ignore.mask);
        auto* item = new QListWidgetItem(tr("%1 — %2 (%3)").arg(mask, QString::fromStdString(ignore.reason), timeLeft(ignore)));
        item->setData(Qt::UserRole, mask);
        ignores_->addItem(item);
        item->setSelected(chosen.contains(mask));
    }
    if (ignores_->count() == 0) {
        auto* none = new QListWidgetItem(tr("Nobody is ignored."));
        none->setFlags(Qt::NoItemFlags);
        ignores_->addItem(none);
    }
}

void FloodDialog::accept() {
    Settings settings = guard_.settings();
    settings.enabled = enabled_->isChecked();
    settings.pace = pace_->isChecked();
    int box = 0;
    for (const auto& limit : limits) {
        settings.*limit.count = boxes_[box++]->value();
        settings.*limit.seconds = boxes_[box++]->value();
    }
    settings.newcomerSeconds = boxes_[box++]->value();
    settings.ignoreMinutes = boxes_[box++]->value();
    // Through save and load, so the guard gets the same limits a restart would.
    guard_.settings() = comic_flood::load(comic_flood::save(settings));
    QDialog::accept();
}

ScriptsDialog::ScriptsDialog(QWidget* parent, comic_script::Manager& scripts) : QDialog(parent), scripts_(scripts) {
    setObjectName("scriptsDialog");
    setWindowTitle(tr("Scripts"));
    resize(640, 480);

    list_ = new QTreeWidget;
    list_->setObjectName("scriptList");
    list_->setRootIsDecorated(false);
    list_->setHeaderLabels({tr("Script"), tr("Language"), tr("Status")});
    list_->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    connect(list_, &QTreeWidget::itemChanged, this, [this](QTreeWidgetItem* item, int column) {
        if (filling_ || column != 0) return;
        scripts_.setEnabled(item->data(0, Qt::UserRole).toString().toStdString(), item->checkState(0) == Qt::Checked);
        refresh();
    });

    auto button = [](const QString& text, const char* name) {
        auto* b = new QPushButton(text);
        b->setObjectName(name);
        return b;
    };
    auto* create = button(tr("&New…"), "scriptNew");
    auto* edit = button(tr("&Edit"), "scriptEdit");
    auto* reload = button(tr("&Reload"), "scriptReload");
    auto* reloadAll = button(tr("Reload A&ll"), "scriptReloadAll");
    auto* remove = button(tr("Re&move…"), "scriptRemove");
    auto* folder = button(tr("Open &Folder"), "scriptFolder");
    auto* side = new QVBoxLayout;
    for (auto* b : {create, edit, reload, reloadAll, remove}) side->addWidget(b);
    side->addStretch();
    side->addWidget(folder);

    connect(create, &QPushButton::clicked, this, [this] {
        QDialog ask(this);
        ask.setWindowTitle(tr("New Script"));
        auto* name = new QLineEdit;
        name->setObjectName("scriptName");
        name->setPlaceholderText(tr("such as greeter"));
        auto* language = new QComboBox;
        language->setObjectName("scriptLanguage");
        for (const auto& l : comic_script::languages()) language->addItem(QString::fromStdString(l));
        auto* form = new QFormLayout(&ask);
        form->addRow(tr("&Name"), name);
        form->addRow(tr("&Language"), language);
        form->addRow(new QLabel(tr("mIRC scripts run inside Comic Chat. Python, JavaScript, Java and Rust\n"
                                   "scripts run with the language installed on this computer.")));
        auto* ok = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
        form->addRow(ok);
        connect(ok, &QDialogButtonBox::accepted, &ask, &QDialog::accept);
        connect(ok, &QDialogButtonBox::rejected, &ask, &QDialog::reject);
        if (ask.exec() != QDialog::Accepted || name->text().trimmed().isEmpty()) return;
        std::string error;
        const std::string made = scripts_.create(name->text().trimmed().toStdString(), language->currentText().toStdString(), error);
        if (made.empty()) {
            QMessageBox::warning(this, tr("New Script"), QString::fromStdString(error));
            return;
        }
        refresh();
        for (int i = 0; i < list_->topLevelItemCount(); ++i)
            if (list_->topLevelItem(i)->data(0, Qt::UserRole).toString() == QString::fromStdString(made))
                list_->setCurrentItem(list_->topLevelItem(i));
        QDesktopServices::openUrl(QUrl::fromLocalFile(QString::fromStdString(scripts_.path(made))));
    });
    connect(edit, &QPushButton::clicked, this, [this] {
        if (!selected().isEmpty())
            QDesktopServices::openUrl(QUrl::fromLocalFile(QString::fromStdString(scripts_.path(selected().toStdString()))));
    });
    connect(list_, &QTreeWidget::itemDoubleClicked, edit, &QPushButton::click);
    connect(reload, &QPushButton::clicked, this, [this] {
        if (!selected().isEmpty()) scripts_.reload(selected().toStdString());
        refresh();
    });
    connect(reloadAll, &QPushButton::clicked, this, [this] {
        scripts_.reload();
        refresh();
    });
    connect(remove, &QPushButton::clicked, this, [this] {
        const QString name = selected();
        if (name.isEmpty()) return;
        if (QMessageBox::question(this, tr("Remove Script"), tr("Delete %1? This cannot be undone.").arg(name)) != QMessageBox::Yes)
            return;
        scripts_.remove(name.toStdString());
        refresh();
    });
    connect(folder, &QPushButton::clicked, this, [this] {
        QDir().mkpath(QString::fromStdString(scripts_.folder()));
        QDesktopServices::openUrl(QUrl::fromLocalFile(QString::fromStdString(scripts_.folder())));
    });
    auto update = [this, edit, reload, remove] {
        const bool any = !selected().isEmpty();
        for (auto* b : {edit, reload, remove}) b->setEnabled(any);
    };
    connect(list_, &QTreeWidget::itemSelectionChanged, this, update);

    log_ = new QPlainTextEdit;
    log_->setObjectName("scriptLog");
    log_->setReadOnly(true);
    log_->setMaximumBlockCount(500);

    auto* top = new QHBoxLayout;
    top->addWidget(list_, 1);
    top->addLayout(side);
    auto* close = new QDialogButtonBox(QDialogButtonBox::Close);
    connect(close, &QDialogButtonBox::rejected, this, &QDialog::reject);
    auto* where = new QLabel(tr("Scripts folder: %1").arg(QDir::toNativeSeparators(QString::fromStdString(scripts_.folder()))));
    where->setTextInteractionFlags(Qt::TextSelectableByMouse);
    where->setWordWrap(true);
    auto* layout = new QVBoxLayout(this);
    layout->addLayout(top, 3);
    layout->addWidget(where);
    auto* permsRow = new QHBoxLayout;
    auto* permSockets = new QCheckBox(tr("Allow outbound sockets (/sock*)"));
    auto* permRun = new QCheckBox(tr("Allow external programs (/run)"));
    auto* permDll = new QCheckBox(tr("Allow native plugins ($dll)"));
    const auto perms = scripts_.permissions();
    permSockets->setChecked(perms.sockets);
    permRun->setChecked(perms.run);
    permDll->setChecked(perms.nativePlugins);
    connect(permSockets, &QCheckBox::toggled, this, [this](bool on) { scripts_.setPermission("sockets", on); });
    connect(permRun, &QCheckBox::toggled, this, [this](bool on) { scripts_.setPermission("run", on); });
    connect(permDll, &QCheckBox::toggled, this, [this](bool on) { scripts_.setPermission("dll", on); });
    permsRow->addWidget(permSockets);
    permsRow->addWidget(permRun);
    permsRow->addWidget(permDll);
    permsRow->addStretch();
    layout->addLayout(permsRow);
    layout->addWidget(new QLabel(tr("What scripts printed and reported:")));
    layout->addWidget(log_, 2);
    layout->addWidget(close);

    refresh();
    update();
    timer_ = new QTimer(this);
    connect(timer_, &QTimer::timeout, this, &ScriptsDialog::refresh);
    timer_->start(1000);
}

QString ScriptsDialog::selected() const {
    auto* item = list_->currentItem();
    return item && item->isSelected() ? item->data(0, Qt::UserRole).toString() : QString();
}

void ScriptsDialog::refresh() {
    filling_ = true;
    const QString current = selected();
    const auto all = scripts_.scripts();
    // Rebuild only when the set of scripts changed, so the selection stays.
    bool same = list_->topLevelItemCount() == int(all.size());
    for (int i = 0; same && i < int(all.size()); ++i)
        same = list_->topLevelItem(i)->data(0, Qt::UserRole).toString() == QString::fromStdString(all[size_t(i)].name);
    if (!same) list_->clear();
    for (int i = 0; i < int(all.size()); ++i) {
        const auto& info = all[size_t(i)];
        auto* item = same ? list_->topLevelItem(i) : new QTreeWidgetItem(list_);
        item->setText(0, QString::fromStdString(info.name));
        item->setData(0, Qt::UserRole, QString::fromStdString(info.name));
        item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
        item->setCheckState(0, info.enabled ? Qt::Checked : Qt::Unchecked);
        item->setText(1, QString::fromStdString(info.language));
        item->setText(2, QString::fromStdString(info.status));
        if (!same && item->text(0) == current) list_->setCurrentItem(item);
    }
    filling_ = false;

    QStringList lines;
    for (const auto& line : scripts_.log()) lines << QString::fromStdString(line);
    const QString text = lines.join('\n');
    if (log_->toPlainText() != text) {
        auto* bar = log_->verticalScrollBar();
        const bool atEnd = bar->value() == bar->maximum();
        log_->setPlainText(text);
        if (atEnd) bar->setValue(bar->maximum());
    }
}

RoomListDialog::RoomListDialog(QWidget* parent, std::function<void()> refresh,
                               std::function<void(const QString&)> join)
    : QDialog(parent), refresh_(std::move(refresh)), join_(std::move(join))
{
    setWindowTitle(tr("Room List"));
    resize(640, 460);
    auto* layout = new QVBoxLayout(this);
    filter_ = new QLineEdit;
    filter_->setPlaceholderText(tr("Show rooms whose name or topic contains..."));
    filter_->setClearButtonEnabled(true);
    layout->addWidget(filter_);
    list_ = new QTreeWidget;
    list_->setObjectName("roomList");
    list_->setHeaderLabels({tr("Room"), tr("People"), tr("Topic")});
    list_->setRootIsDecorated(false);
    list_->setSortingEnabled(true);
    list_->setUniformRowHeights(true);
    list_->header()->setSectionResizeMode(2, QHeaderView::Stretch);
    layout->addWidget(list_, 1);
    status_ = new QLabel;
    layout->addWidget(status_);
    auto* buttons = new QDialogButtonBox;
    auto* joinButton = buttons->addButton(tr("&Join"), QDialogButtonBox::AcceptRole);
    auto* refreshButton = buttons->addButton(tr("&Refresh"), QDialogButtonBox::ActionRole);
    buttons->addButton(QDialogButtonBox::Close);
    layout->addWidget(buttons);
    connect(filter_, &QLineEdit::textChanged, this, [this] { filter(); });
    connect(list_, &QTreeWidget::itemDoubleClicked, this, [this] { joinSelected(); });
    connect(joinButton, &QPushButton::clicked, this, [this] { joinSelected(); });
    connect(refreshButton, &QPushButton::clicked, this, [this] { if (refresh_) refresh_(); });
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
}

void RoomListDialog::begin()
{
    list_->clear();
    list_->setSortingEnabled(false);
    status_->setText(tr("Asking the server for its rooms..."));
}

void RoomListDialog::add(const QString& room, int people, const QString& topic)
{
    if (list_->topLevelItemCount() >= 20000) return;
    auto* item = new QTreeWidgetItem;
    item->setText(0, room);
    item->setData(1, Qt::DisplayRole, people);
    item->setText(2, topic.left(400));
    item->setToolTip(2, topic.left(400));
    list_->addTopLevelItem(item);
    if (!filter_->text().isEmpty()) {
        const QString words = filter_->text();
        item->setHidden(!room.contains(words, Qt::CaseInsensitive) && !topic.contains(words, Qt::CaseInsensitive));
    }
}

void RoomListDialog::finish()
{
    list_->setSortingEnabled(true);
    list_->sortByColumn(1, Qt::DescendingOrder);
    list_->resizeColumnToContents(0);
    status_->setText(tr("%n room(s)", nullptr, list_->topLevelItemCount()));
}

void RoomListDialog::filter()
{
    const QString words = filter_->text();
    for (int i = 0; i < list_->topLevelItemCount(); ++i) {
        auto* item = list_->topLevelItem(i);
        item->setHidden(!words.isEmpty() && !item->text(0).contains(words, Qt::CaseInsensitive) &&
                        !item->text(2).contains(words, Qt::CaseInsensitive));
    }
}

void RoomListDialog::joinSelected()
{
    auto* item = list_->currentItem();
    if (!item || item->isHidden()) return;
    if (join_) join_(item->text(0));
    accept();
}

namespace {
// The room modes the dialog offers, as the original's Room Properties does.
struct RoomFlag { char mode; const char* label; };
constexpr RoomFlag kRoomFlags[] = {
    {'t', "Only operators change the &topic"},
    {'n', "No messages from &outside the room"},
    {'m', "&Moderated: only operators and voiced members talk"},
    {'i', "&Invitation only"},
    {'s', "&Secret: not shown in the room list"},
};
} // namespace

RoomPropertiesDialog::RoomPropertiesDialog(QWidget* parent, const QString& room, bool isOperator,
                                           std::function<void(const QString&)> send)
    : QDialog(parent), room_(room), send_(std::move(send))
{
    setWindowTitle(tr("Room Properties - %1").arg(room));
    resize(460, 400);
    auto* layout = new QVBoxLayout(this);
    auto* topicBox = new QGroupBox(tr("Topic"));
    auto* topicLayout = new QVBoxLayout(topicBox);
    topic_ = new QPlainTextEdit;
    topic_->setObjectName("roomTopic");
    topic_->setFixedHeight(72);
    topicLayout->addWidget(topic_);
    layout->addWidget(topicBox);
    auto* modes = new QGroupBox(tr("Room settings"));
    auto* form = new QFormLayout(modes);
    for (const auto& flag : kRoomFlags) {
        auto* box = new QCheckBox(tr(flag.label));
        flags_.insert(QChar(flag.mode), box);
        form->addRow(box);
    }
    key_ = new QLineEdit;
    key_->setPlaceholderText(tr("None"));
    form->addRow(tr("Room &password:"), key_);
    limit_ = new QSpinBox;
    limit_->setRange(0, 100000);
    limit_->setSpecialValueText(tr("No limit"));
    form->addRow(tr("Most &people:"), limit_);
    layout->addWidget(modes);
    if (!isOperator) {
        auto* note = new QLabel(tr("Only a room operator can change these."));
        note->setWordWrap(true);
        layout->addWidget(note);
        topic_->setReadOnly(true);
        modes->setEnabled(false);
    }
    auto* buttons = new QDialogButtonBox(isOperator ? QDialogButtonBox::Ok | QDialogButtonBox::Cancel
                                                    : QDialogButtonBox::Close);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    layout->addWidget(buttons);
}

void RoomPropertiesDialog::setTopic(const QString& topic)
{
    topicWas_ = topic;
    topic_->setPlainText(topic);
}

void RoomPropertiesDialog::setModes(const QString& modes, const QStringList& arguments)
{
    flagsWas_.clear();
    keyWas_.clear();
    limitWas_ = 0;
    int next = 0;
    for (const QChar mode : modes) {
        if (mode == '+') continue;
        if (mode == 'k' || mode == 'l') {
            const QString value = next < arguments.size() ? arguments[next++] : QString{};
            if (mode == 'k') keyWas_ = value == "*" ? QString{} : value;
            else limitWas_ = value.toInt();
            continue;
        }
        if (flags_.contains(mode)) flagsWas_ += mode;
    }
    for (auto it = flags_.begin(); it != flags_.end(); ++it) it.value()->setChecked(flagsWas_.contains(it.key()));
    key_->setText(keyWas_);
    limit_->setValue(limitWas_);
}

void RoomPropertiesDialog::accept()
{
    if (send_) {
        const QString topic = topic_->toPlainText().simplified();
        if (topic != topicWas_.simplified()) send_("TOPIC " + room_ + " :" + topic);
        QString add, remove;
        QStringList addArgs, removeArgs;
        for (auto it = flags_.begin(); it != flags_.end(); ++it) {
            const bool was = flagsWas_.contains(it.key());
            if (it.value()->isChecked() && !was) add += it.key();
            if (!it.value()->isChecked() && was) remove += it.key();
        }
        const QString key = key_->text().trimmed().section(' ', 0, 0);
        if (key != keyWas_) {
            if (!keyWas_.isEmpty()) { remove += 'k'; removeArgs << keyWas_; }
            if (!key.isEmpty()) { add += 'k'; addArgs << key; }
        }
        if (limit_->value() != limitWas_) {
            if (limit_->value() > 0) { add += 'l'; addArgs << QString::number(limit_->value()); }
            else remove += 'l';
        }
        QString change;
        if (!remove.isEmpty()) change += "-" + remove;
        if (!add.isEmpty()) change += "+" + add;
        if (!change.isEmpty()) {
            const QStringList arguments = removeArgs + addArgs;
            send_("MODE " + room_ + " " + change + (arguments.isEmpty() ? QString{} : " " + arguments.join(' ')));
        }
    }
    QDialog::accept();
}

NotificationsDialog::NotificationsDialog(QWidget* parent, const QStringList& people, const QStringList& online,
                                         bool mentions, bool privateMessages)
    : QDialog(parent)
{
    setWindowTitle(tr("Notifications"));
    resize(400, 420);
    auto* layout = new QVBoxLayout(this);
    auto* intro = new QLabel(tr("Tell me when these people come online or go offline:"));
    intro->setWordWrap(true);
    layout->addWidget(intro);
    list_ = new QListWidget;
    list_->setObjectName("notifyPeople");
    for (const QString& nick : people) {
        auto* item = new QListWidgetItem(nick);
        if (online.contains(nick, Qt::CaseInsensitive)) item->setToolTip(tr("Online now"));
        QFont font = item->font();
        font.setBold(online.contains(nick, Qt::CaseInsensitive));
        item->setFont(font);
        list_->addItem(item);
    }
    layout->addWidget(list_, 1);
    auto* row = new QHBoxLayout;
    nick_ = new QLineEdit;
    nick_->setPlaceholderText(tr("Nickname"));
    auto* add = new QPushButton(tr("&Add"));
    auto* remove = new QPushButton(tr("&Remove"));
    row->addWidget(nick_, 1);
    row->addWidget(add);
    row->addWidget(remove);
    layout->addLayout(row);
    mentions_ = new QCheckBox(tr("Alert me when someone says my &name"));
    mentions_->setChecked(mentions);
    private_ = new QCheckBox(tr("Alert me about &private messages"));
    private_->setChecked(privateMessages);
    layout->addWidget(mentions_);
    layout->addWidget(private_);
    auto* note = new QLabel(tr("People online are shown in bold. Alerts appear when this window is not in front."));
    note->setWordWrap(true);
    layout->addWidget(note);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    layout->addWidget(buttons);
    connect(add, &QPushButton::clicked, this, [this] { addPerson(); });
    connect(nick_, &QLineEdit::returnPressed, this, [this] { addPerson(); });
    connect(remove, &QPushButton::clicked, this, [this] { delete list_->currentItem(); });
}

void NotificationsDialog::addPerson()
{
    const QString nick = nick_->text().trimmed().section(' ', 0, 0);
    if (nick.isEmpty() || nick.startsWith('#') || nick.size() > 64) return;
    if (!list_->findItems(nick, Qt::MatchFixedString).isEmpty()) { nick_->clear(); return; }
    list_->addItem(nick);
    nick_->clear();
}

QStringList NotificationsDialog::people() const
{
    QStringList out;
    for (int i = 0; i < list_->count(); ++i) out << list_->item(i)->text();
    return out;
}

bool NotificationsDialog::mentions() const { return mentions_->isChecked(); }
bool NotificationsDialog::privateMessages() const { return private_->isChecked(); }

CharacterBackdropDialog::CharacterBackdropDialog(
    QWidget* parent,
    const QStringList& characters,
    const QStringList& backdrops,
    const QString& currentCharacter,
    const QString& currentBackdrop,
    std::function<QPixmap(const QString&, const QString&, int, const QSize&)> renderPreview,
    std::function<QIcon(const QString&)> characterIcon)
    : QDialog(parent),
      characters_(characters),
      backdrops_(backdrops),
      character_(currentCharacter),
      backdrop_(currentBackdrop),
      renderPreview_(std::move(renderPreview)),
      characterIcon_(std::move(characterIcon)) {
    setObjectName("characterBackdropDialog");
    setWindowTitle(tr("Character & Background"));
    resize(740, 560);
    if (character_.isEmpty() && !characters_.isEmpty()) character_ = characters_.front();
    if (backdrop_.isEmpty() && !backdrops_.isEmpty()) backdrop_ = backdrops_.front();

    auto* layout = new QVBoxLayout(this);
    preview_ = new QLabel;
    preview_->setAlignment(Qt::AlignCenter);
    preview_->setFixedSize(440, 230);
    caption_ = new QLabel;
    caption_->setAlignment(Qt::AlignCenter);
    QFont capFont = caption_->font();
    capFont.setBold(true);
    caption_->setFont(capFont);

    auto* previewRow = new QHBoxLayout;
    previewRow->addStretch();
    previewRow->addWidget(preview_);
    previewRow->addStretch();
    layout->addLayout(previewRow);
    layout->addWidget(caption_);

    auto* controls = new QHBoxLayout;
    controls->addStretch();
    controls->addWidget(new QLabel(tr("Pose:")));
    auto* mood = new QComboBox;
    mood->addItems({tr("Neutral"), tr("Happy"), tr("Laugh"), tr("Sad"), tr("Angry"), tr("Scared"),
                    tr("Surprised"), tr("Shy"), tr("Scream"), tr("Bored"), tr("Wink"), tr("Shifty")});
    connect(mood, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int idx) {
        emotion_ = idx - 1;
        updatePreview();
    });
    controls->addWidget(mood);
    auto* randomBtn = new QPushButton(tr("Randomize"));
    connect(randomBtn, &QPushButton::clicked, this, [this] {
        auto* rng = QRandomGenerator::global();
        if (!characters_.isEmpty()) character_ = characters_[rng->bounded(int(characters_.size()))];
        if (!backdrops_.isEmpty()) backdrop_ = backdrops_[rng->bounded(int(backdrops_.size()))];
        filterList(charList_, characters_, charSearch_->text(), character_, true);
        filterList(bgList_, backdrops_, bgSearch_->text(), backdrop_, false);
        updatePreview();
    });
    controls->addWidget(randomBtn);
    controls->addStretch();
    layout->addLayout(controls);

    auto* split = new QHBoxLayout;
    auto* charCol = new QVBoxLayout;
    charCol->addWidget(new QLabel(tr("Character")));
    charSearch_ = new QLineEdit;
    charSearch_->setPlaceholderText(tr("Filter characters…"));
    charList_ = new QListWidget;
    charList_->setIconSize(QSize(28, 28));
    charCol->addWidget(charSearch_);
    charCol->addWidget(charList_, 1);

    auto* bgCol = new QVBoxLayout;
    bgCol->addWidget(new QLabel(tr("Background")));
    bgSearch_ = new QLineEdit;
    bgSearch_->setPlaceholderText(tr("Filter backgrounds…"));
    bgList_ = new QListWidget;
    bgCol->addWidget(bgSearch_);
    bgCol->addWidget(bgList_, 1);

    split->addLayout(charCol, 1);
    split->addLayout(bgCol, 1);
    layout->addLayout(split, 1);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    buttons->button(QDialogButtonBox::Ok)->setText(tr("Apply"));
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    layout->addWidget(buttons);

    connect(charSearch_, &QLineEdit::textChanged, this, [this](const QString& text) {
        filterList(charList_, characters_, text, character_, true);
    });
    connect(bgSearch_, &QLineEdit::textChanged, this, [this](const QString& text) {
        filterList(bgList_, backdrops_, text, backdrop_, false);
    });
    connect(charList_, &QListWidget::currentTextChanged, this, [this](const QString& text) {
        if (!text.isEmpty()) { character_ = text; updatePreview(); }
    });
    connect(bgList_, &QListWidget::currentTextChanged, this, [this](const QString& text) {
        if (!text.isEmpty()) { backdrop_ = text; updatePreview(); }
    });
    connect(charList_, &QListWidget::itemDoubleClicked, this, [this] { accept(); });
    connect(bgList_, &QListWidget::itemDoubleClicked, this, [this] { accept(); });

    filterList(charList_, characters_, {}, character_, true);
    filterList(bgList_, backdrops_, {}, backdrop_, false);
    updatePreview();
}

void CharacterBackdropDialog::filterList(QListWidget* list, const QStringList& all,
                                         const QString& filter, const QString& current, bool icons) {
    const QSignalBlocker block(list);
    list->clear();
    const QString needle = filter.trimmed();
    QListWidgetItem* select = nullptr;
    for (const QString& name : all) {
        if (!needle.isEmpty() && !name.contains(needle, Qt::CaseInsensitive)) continue;
        auto* item = new QListWidgetItem(name);
        if (icons && characterIcon_) item->setIcon(characterIcon_(name));
        list->addItem(item);
        if (name == current) select = item;
    }
    if (select) {
        list->setCurrentItem(select);
        list->scrollToItem(select);
    }
}

void CharacterBackdropDialog::updatePreview() {
    if (renderPreview_) {
        preview_->setPixmap(renderPreview_(character_, backdrop_, emotion_, preview_->size()));
    }
    caption_->setText(tr("%1 in %2").arg(character_, backdrop_));
}

struct ScriptDialogHost::Entry {
    QDialog* dialog = nullptr;
    std::string name;
    comic_script::DialogCallback callback;
    std::map<int, QWidget*> widgets;
    std::map<int, std::string> kinds;
    bool closingFromHost = false;
};

ScriptDialogHost::ScriptDialogHost(QWidget* parent) : parent_(parent) {}
ScriptDialogHost::~ScriptDialogHost() {
    for (auto& [k, e] : dialogs_) {
        e->closingFromHost = true;
        delete e->dialog;
        delete e;
    }
    dialogs_.clear();
}

bool ScriptDialogHost::open(const comic_script::DialogSpec& spec, comic_script::DialogCallback callback) {
    close(spec.name);
    auto* entry = new Entry{};
    entry->name = spec.name;
    entry->callback = std::move(callback);
    auto* dlg = new QDialog(parent_);
    entry->dialog = dlg;
    dlg->setWindowTitle(QString::fromStdString(spec.title.empty() ? spec.name : spec.title));
    const double sx = spec.pixels ? 1.0 : 1.75;
    const double sy = spec.pixels ? 1.0 : 1.75;
    dlg->resize(std::max(160, int(spec.w * sx)), std::max(90, int(spec.h * sy)));
    for (const auto& c : spec.controls) {
        QWidget* w = nullptr;
        const QString txt = QString::fromStdString(c.text);
        if (c.kind == "text") {
            w = new QLabel(txt, dlg);
        } else if (c.kind == "edit") {
            auto* ed = new QLineEdit(txt, dlg);
            if (c.style.find("pass") != std::string::npos) ed->setEchoMode(QLineEdit::Password);
            QObject::connect(ed, &QLineEdit::textEdited, dlg, [entry, id = c.id](const QString& t) {
                if (entry->callback) entry->callback("edit", id, t.toStdString(), false, -1);
            });
            w = ed;
        } else if (c.kind == "button") {
            auto* btn = new QPushButton(txt, dlg);
            if (c.style.find("default") != std::string::npos || c.style.find("ok") != std::string::npos)
                btn->setDefault(true);
            QObject::connect(btn, &QPushButton::clicked, dlg, [entry, id = c.id, txt] {
                if (entry->callback) entry->callback("sclick", id, txt.toStdString(), false, -1);
            });
            w = btn;
        } else if (c.kind == "check") {
            auto* cb = new QCheckBox(txt, dlg);
            cb->setChecked(c.checked);
            QObject::connect(cb, &QCheckBox::toggled, dlg, [entry, id = c.id, txt](bool on) {
                if (entry->callback) entry->callback("sclick", id, txt.toStdString(), on, -1);
            });
            w = cb;
        } else if (c.kind == "radio") {
            auto* rb = new QRadioButton(txt, dlg);
            rb->setChecked(c.checked);
            QObject::connect(rb, &QRadioButton::toggled, dlg, [entry, id = c.id, txt](bool on) {
                if (on && entry->callback) entry->callback("sclick", id, txt.toStdString(), true, -1);
            });
            w = rb;
        } else if (c.kind == "combo") {
            auto* box = new QComboBox(dlg);
            for (const auto& it : c.items) box->addItem(QString::fromStdString(it));
            if (c.selected >= 0 && c.selected < box->count()) box->setCurrentIndex(c.selected);
            QObject::connect(box, qOverload<int>(&QComboBox::activated), dlg, [entry, id = c.id, box](int idx) {
                if (entry->callback) entry->callback("sclick", id, box->itemText(idx).toStdString(), false, idx);
            });
            w = box;
        } else if (c.kind == "list") {
            auto* lw = new QListWidget(dlg);
            for (const auto& it : c.items) lw->addItem(QString::fromStdString(it));
            if (c.selected >= 0 && c.selected < lw->count()) lw->setCurrentRow(c.selected);
            QObject::connect(lw, &QListWidget::currentRowChanged, dlg, [entry, id = c.id, lw](int row) {
                const std::string val = (row >= 0 && lw->item(row)) ? lw->item(row)->text().toStdString() : std::string();
                if (entry->callback) entry->callback("sclick", id, val, false, row);
            });
            QObject::connect(lw, &QListWidget::itemDoubleClicked, dlg, [entry, id = c.id, lw](QListWidgetItem* item) {
                if (entry->callback && item) entry->callback("dclick", id, item->text().toStdString(), false, lw->row(item));
            });
            w = lw;
        } else if (c.kind == "box") {
            w = new QGroupBox(txt, dlg);
        }
        if (!w) continue;
        w->setGeometry(int(c.x * sx), int(c.y * sy), std::max(24, int(c.w * sx)), std::max(18, int(c.h * sy)));
        w->setEnabled(c.enabled);
        w->setVisible(c.visible);
        entry->widgets[c.id] = w;
        entry->kinds[c.id] = c.kind;
    }
    const std::string key = spec.name;
    QObject::connect(dlg, &QDialog::finished, dlg, [this, key, entry] {
        if (!entry->closingFromHost) {
            auto cb = entry->callback;
            dialogs_.erase(key);
            entry->dialog->deleteLater();
            delete entry;
            if (cb) cb("close", 0, {}, false, -1);
        }
    });
    dialogs_[key] = entry;
    dlg->show();
    return true;
}

void ScriptDialogHost::update(const std::string& name, const comic_script::DialogControl& c) {
    auto it = dialogs_.find(name);
    if (it == dialogs_.end()) return;
    auto wit = it->second->widgets.find(c.id);
    if (wit == it->second->widgets.end()) return;
    QWidget* w = wit->second;
    const std::string& kind = it->second->kinds[c.id];
    w->setEnabled(c.enabled);
    w->setVisible(c.visible);
    const QString txt = QString::fromStdString(c.text);
    if (kind == "text") static_cast<QLabel*>(w)->setText(txt);
    else if (kind == "edit") static_cast<QLineEdit*>(w)->setText(txt);
    else if (kind == "button") static_cast<QPushButton*>(w)->setText(txt);
    else if (kind == "check") static_cast<QCheckBox*>(w)->setChecked(c.checked);
    else if (kind == "radio") static_cast<QRadioButton*>(w)->setChecked(c.checked);
    else if (kind == "combo") {
        auto* box = static_cast<QComboBox*>(w);
        const QSignalBlocker b(box);
        box->clear();
        for (const auto& item : c.items) box->addItem(QString::fromStdString(item));
        if (c.selected >= 0 && c.selected < box->count()) box->setCurrentIndex(c.selected);
    } else if (kind == "list") {
        auto* lw = static_cast<QListWidget*>(w);
        const QSignalBlocker b(lw);
        lw->clear();
        for (const auto& item : c.items) lw->addItem(QString::fromStdString(item));
        if (c.selected >= 0 && c.selected < lw->count()) lw->setCurrentRow(c.selected);
    }
}

void ScriptDialogHost::close(const std::string& name) {
    auto it = dialogs_.find(name);
    if (it == dialogs_.end()) return;
    Entry* e = it->second;
    dialogs_.erase(it);
    e->closingFromHost = true;
    e->dialog->close();
    e->dialog->deleteLater();
    delete e;
}
