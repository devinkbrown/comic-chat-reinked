// SPDX-License-Identifier: MIT
// The Qt client's Flood Protection and Scripts dialogs.
#pragma once

#include <QDialog>

class QCheckBox;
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
