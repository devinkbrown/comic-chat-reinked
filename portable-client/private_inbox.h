#pragma once

#include <QDateTime>
#include <QDialog>
#include <QFormLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSignalBlocker>
#include <QTableWidget>
#include <QVBoxLayout>
#include <functional>

// The account may have several nicknames. Rows retain the original sender and
// target, and carry a reply peer only when the wire identifies the direction.
class PrivateInbox final : public QDialog {
public:
    explicit PrivateInbox(QWidget* parent) : QDialog(parent) {
        setWindowTitle(tr("Private messages"));
        resize(560, 360);
        auto* layout = new QVBoxLayout(this);
        rows = new QTableWidget(0, 3, this);
        rows->setObjectName("ircPrivateMessages");
        rows->setHorizontalHeaderLabels({tr("From"), tr("To"), tr("Message")});
        rows->horizontalHeader()->setStretchLastSection(true);
        rows->verticalHeader()->hide();
        rows->setEditTriggers(QAbstractItemView::NoEditTriggers);
        rows->setSelectionMode(QAbstractItemView::SingleSelection);
        layout->addWidget(rows);
        auto* form = new QFormLayout;
        recipient = new QLineEdit(this);
        recipient->setObjectName("ircPrivateRecipient");
        draft = new QLineEdit(this);
        draft->setObjectName("ircPrivateDraft");
        form->addRow(tr("To nickname"), recipient);
        form->addRow(tr("Message"), draft);
        layout->addLayout(form);
        auto* send = new QPushButton(tr("Send private message"), this);
        send->setObjectName("ircPrivateSend");
        layout->addWidget(send);
        feedback = new QLabel(this);
        feedback->setTextFormat(Qt::PlainText);
        layout->addWidget(feedback);
        connect(send, &QPushButton::clicked, this, [this] { submit(); });
        connect(draft, &QLineEdit::returnPressed, this, [this] { submit(); });
        connect(rows, &QTableWidget::currentCellChanged, this, [this](int row, int col, int, int) {
            if (row < 0) return;
            auto* item = rows->item(row, 2);
            if (!item) return;
            const QString peer = item->data(Peer).toString();
            recipient->setText(!peer.isEmpty() ? peer : col < 2 ? rows->item(row, col)->text() : QString{});
            if (!item->data(Unread).toBool()) return;
            setUnread(row, false);
            const QDateTime time = item->data(Time).toDateTime();
            if (!peer.isEmpty() && time.isValid()) {
                markThrough(peer, time);
                if (read) read(peer, time);
            }
            updateUnread();
        });
    }

    std::function<bool(const QString&, const QString&)> sendMessage;
    std::function<void(const QString&, const QDateTime&)> read;
    std::function<void(int)> unreadChanged;

    void showFeedback(const QString& text) { feedback->setText(text); }

    void clearSession() {
        rows->setRowCount(0);
        recipient->clear();
        draft->clear();
        feedback->clear();
        updateUnread();
    }

    void append(const QString& from, const QString& to, const QString& body, const QString& peer,
                const QString& id, const QDateTime& when, bool unread) {
        const QSignalBlocker block(rows);
        if (!id.isEmpty()) {
            for (int i = 0; i < rows->rowCount(); ++i)
                if (rows->item(i, 2)->data(MessageId).toString() == id) return;
        }
        if (rows->rowCount() >= 256) rows->removeRow(0);
        const int i = rows->rowCount();
        rows->insertRow(i);
        rows->setItem(i, 0, new QTableWidgetItem(from));
        rows->setItem(i, 1, new QTableWidgetItem(to));
        auto* item = new QTableWidgetItem(body);
        item->setData(Peer, peer);
        item->setData(Time, when);
        item->setData(MessageId, id);
        rows->setItem(i, 2, item);
        setUnread(i, unread);
        updateUnread();
    }

    void markThrough(const QString& peer, const QDateTime& when) {
        for (int i = 0; i < rows->rowCount(); ++i) {
            auto* item = rows->item(i, 2);
            const auto rowTime = item->data(Time).toDateTime();
            if (rowTime.isValid() && rowTime <= when && item->data(Peer).toString().compare(peer, Qt::CaseInsensitive) == 0)
                setUnread(i, false);
        }
        updateUnread();
    }

private:
    enum { Peer = Qt::UserRole, Time, MessageId, Unread };
    void submit() {
        if (sendMessage && sendMessage(recipient->text(), draft->text())) draft->clear();
    }
    void setUnread(int row, bool unread) {
        auto* item = rows->item(row, 2);
        item->setData(Unread, unread);
        auto font = item->font();
        font.setBold(unread);
        item->setFont(font);
    }
    void updateUnread() {
        int count = 0;
        for (int i = 0; i < rows->rowCount(); ++i)
            if (rows->item(i, 2)->data(Unread).toBool()) ++count;
        if (unreadChanged) unreadChanged(count);
    }
    QTableWidget* rows;
    QLineEdit *recipient, *draft;
    QLabel* feedback;
};
