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
#include <QPlainTextEdit>
#include <QPushButton>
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

    auto button = [this](const QString& text, const char* name) {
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
