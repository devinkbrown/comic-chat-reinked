// SPDX-License-Identifier: MIT
// The Qt client's Flood Protection and Scripts dialogs.
#pragma once

#include <QDialog>
#include <QMap>
#include <QStringList>

#include <functional>

class QCheckBox;
class QLineEdit;
class QLabel;
class QListWidget;
class QPlainTextEdit;
class QSpinBox;
class QTimer;
class QTreeWidget;

namespace comic_flood { class Guard; struct Settings; }
namespace comic_script { class Manager; }

// Flood protection: what counts as a flood, pacing of what you send, and the
// people being ignored. OK applies the settings to the guard; ignores are
// removed at once.
class FloodDialog : public QDialog {
public:
    FloodDialog(QWidget* parent, comic_flood::Guard& guard);
    void accept() override;

private:
    void fill(const comic_flood::Settings& settings);
    void refreshIgnores();
    comic_flood::Guard& guard_;
    QCheckBox* enabled_;
    QCheckBox* pace_;
    QList<QSpinBox*> boxes_;  // one for each number in the settings, in order
    QListWidget* ignores_;
};

// The scripts in the scripts folder: turn them on and off, make new ones in
// any language, edit, reload or remove them, and see what they report.
class ScriptsDialog : public QDialog {
public:
    ScriptsDialog(QWidget* parent, comic_script::Manager& scripts);

private:
    void refresh();
    QString selected() const;
    comic_script::Manager& scripts_;
    QTreeWidget* list_;
    QPlainTextEdit* log_;
    QTimer* timer_;
    bool filling_ = false;
};

// Room > Room List: the server's rooms (LIST), narrowed as you type. Join on
// a double click or with Join; Refresh asks the server again.
class RoomListDialog : public QDialog {
public:
    RoomListDialog(QWidget* parent, std::function<void()> refresh, std::function<void(const QString&)> join);
    void begin();
    void add(const QString& room, int people, const QString& topic);
    void finish();

private:
    void filter();
    void joinSelected();
    std::function<void()> refresh_;
    std::function<void(const QString&)> join_;
    QLineEdit* filter_;
    QTreeWidget* list_;
    QLabel* status_;
};

// Room > Room Properties: the topic and the room's modes. A room operator
// changes them (OK sends TOPIC and one MODE line); anyone else reads them.
class RoomPropertiesDialog : public QDialog {
public:
    RoomPropertiesDialog(QWidget* parent, const QString& room, bool isOperator,
                         std::function<void(const QString&)> send);
    void setTopic(const QString& topic);
    // The 324 reply: "+ntk", then the arguments of the modes that take one.
    void setModes(const QString& modes, const QStringList& arguments);
    void accept() override;
    const QString& room() const { return room_; }

private:
    QString room_;
    std::function<void(const QString&)> send_;
    QPlainTextEdit* topic_;
    QString topicWas_;
    QMap<QChar, QCheckBox*> flags_;
    QLineEdit* key_;
    QSpinBox* limit_;
    QString keyWas_;
    int limitWas_ = 0;
    QString flagsWas_;
};

// Tools > Notifications: people to be told about when they come online or
// leave (MONITOR), and whether a mention or a private message alerts you.
class NotificationsDialog : public QDialog {
public:
    NotificationsDialog(QWidget* parent, const QStringList& people, const QStringList& online,
                        bool mentions, bool privateMessages);
    QStringList people() const;
    bool mentions() const;
    bool privateMessages() const;

private:
    void addPerson();
    QListWidget* list_;
    QLineEdit* nick_;
    QCheckBox* mentions_;
    QCheckBox* private_;
};
