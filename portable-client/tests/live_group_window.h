// SPDX-License-Identifier: AGPL-3.0-or-later
// Included by qt_irc_test after the application's real dialogs and event helper.
#include <QSemaphore>
#include <QThreadPool>
class GroupWindow {
  public:
    GroupWindow(QApplication &app, quint16 port, QString account)
        : app(app), port(port), account(std::move(account)), window(backup.path(),backup.path()) {}
    bool connectAndEnroll(bool existing = false) {
        window.show();
        QTimer::singleShot(0, &window, [this] {
            auto *d = qobject_cast<QDialog *>(QApplication::activeModalWidget());
            if (!d)
                return;
            d->findChild<QLineEdit *>("ircServer")->setText("127.0.0.1");
            d->findChild<QSpinBox *>("ircPort")->setValue(port);
            d->findChild<QLineEdit *>("ircNickname")->setText(account);
            d->findChild<QLineEdit *>("ircChannel")->setText("#lobby");
            d->findChild<QCheckBox *>("ircOnyx")->setChecked(true);
            auto *mechanisms = d->findChild<QComboBox *>("ircAuth");
            mechanisms->setCurrentIndex(mechanisms->findData("PLAIN"));
            d->findChild<QLineEdit *>("ircAccount")->setText(account);
            d->findChild<QLineEdit *>("ircSecret")->setText("disposable-" + account + "-password");
            d->accept();
        });
        action("Connect");
        if (!waitFor(app, [&] { return window.statusBar()->currentMessage().startsWith("Joined #lobby"); }))
            return fail("connection");
        action("Verify Onyx devices");
        verify = window.findChild<QDialog *>("onyxDeviceReview");
        if (!verify || !verify->isVisible())
            return fail("device dialog");
        if (existing)
            click(verify, "inspectLocalDevice");
        else
            confirm("enrollLocalDevice");
        if (!waitFor(app, [this, existing] {
                return label(verify, "localDeviceStatus")
                    .startsWith(existing ? "Stored locally." : "Enrolled.");
            }))
            return fail("enrollment");
        fingerprint = label(verify, "localDeviceStatus").split(' ').last();
        if (fingerprint.size() != 64)
            return fail("fingerprint");
        action("Protected Onyx room");
        room = window.findChild<QDialog *>("protectedRoom");
        if (!room || !room->isVisible())
            return fail("protected dialog");
        edit(room, "groupNetwork", "fixture-network");
        click(room, "groupActivate");
        const auto pending = room->findChildren<QFutureWatcherBase *>();
        if (pending.empty())
            return fail("vault open worker");
        QPointer<QFutureWatcherBase> worker = pending.back();
        click(room, "groupRelease");
        if (!waitFor(app, [&] { return !worker; }) ||
            !label(room, "groupStatus").startsWith("Device released"))
            return fail("late vault completion after release");
        click(room, "groupActivate");
        if (!waitFor(app, [this] { return label(room, "groupStatus").startsWith("Device selected"); }))
            return fail("local device");
        return true;
    }
    bool create(QString target = "#guigroup") {
        edit(room, "groupNewRoom", target);
        click(room, "groupCreate");
        if (!waitFor(app, [this, &target] {
                return window.statusBar()->currentMessage().startsWith("Joined " + target);
            }))
            return fail("create");
        return awaitStatus("Required-room policy verified") &&
               awaitStatus("Members and operator", "groupReview");
    }
    bool seedArchive() {
        if (!sendTo(*this, "Historical epoch one comic"))
            return false;
        const auto files = QDir(backup.path()).entryList({"*.ogbk"}, QDir::Files);
        if (files.size() != 1)
            return fail("founder encrypted backup");
        firstBackup = QDir(backup.path()).filePath(files.first());
        return true;
    }
    bool cancelBackupRead() {
        auto *pool = QThreadPool::globalInstance();
        const int previous = pool->maxThreadCount();
        auto gate = std::make_shared<QSemaphore>();
        pool->setMaxThreadCount(1);
        pool->start([gate] { gate->acquire(); });
        edit(room, "groupEpoch", "1");
        edit(room, "groupBackupFile", firstBackup);
        edit(room, "groupRecoveryPassword", "disposable GUI backup passphrase");
        click(room, "groupPreviewBackup");
        bool passed = awaitStatus("Authenticating the file");
        auto *pending = room->findChild<QFutureWatcherBase *>();
        QPointer<QFutureWatcherBase> watcher = pending;
        // Editing the path cancels the logical preview while its worker remains queued.
        edit(room, "groupBackupFile", firstBackup + ".cancelled");
        for (int i = 0; i < 4; ++i)
            click(room, "groupPreviewBackup");
        passed = passed && watcher && room->findChildren<QFutureWatcherBase *>().size() == 1 &&
                 label(room, "groupStatus").startsWith("A verified required room");
        gate->release();
        pool->setMaxThreadCount(previous);
        return (waitFor(app, [&] { return !watcher; }) && passed &&
                !label(room, "groupStatus").startsWith("Past epoch")) ||
               fail("cancelled backup worker");
    }
    bool recoverArchive() {
        edit(room, "groupEpoch", "1");
        edit(room, "groupBackupFile", firstBackup);
        edit(room, "groupRecoveryPassword", "disposable GUI backup passphrase");
        click(room, "groupPreviewBackup");
        if (!awaitStatus("Past epoch 1"))
            return false;
        edit(room, "groupFingerprint", QString(64, '0'));
        click(room, "groupOpenBackup");
        if (!awaitStatus("Supply the verified") || window.findChild<QWidget *>("historicalCanvas"))
            return fail("unapproved backup");
        edit(room, "groupFingerprint", fingerprint);
        click(room, "groupOpenBackup");
        if (!awaitStatus("Opened 1 retained message"))
            return false;
        auto *view = dynamic_cast<ComicCanvas *>(window.findChild<QWidget *>("historicalCanvas"));
        if (!view || view->messageCount() != 1 || view->messageAt(0).text != "Historical epoch one comic" ||
            view->messageAt(0).who != "Room history")
            return fail("historical canvas");
        auto *printable = dynamic_cast<ComicCanvas *>(window.findChild<QWidget *>("transcriptCanvas"));
        for (int i = 0; i < printable->messageCount(); ++i)
            if (printable->messageAt(i).text == "Historical epoch one comic")
                return fail("printable historical secret");
        // Stage another verified preview, then advance the room head before approval.
        edit(room, "groupRecoveryPassword", "disposable GUI backup passphrase");
        click(room, "groupPreviewBackup");
        if (!awaitStatus("Past epoch 1") || !rotate(3) || window.findChild<QWidget *>("historicalCanvas"))
            return fail("rotated historical view");
        edit(room, "groupFingerprint", fingerprint);
        click(room, "groupOpenBackup");
        return awaitStatus("Verify the backup before opening history");
    }
    bool rotate(int epoch) {
        edit(room, "groupBackupPass", "disposable GUI backup passphrase");
        click(room, "groupRotate");
        return awaitStatus("Verified epoch " + QString::number(epoch));
    }
    bool join() {
        QTimer::singleShot(0, &window, [] {
            auto *d = qobject_cast<QInputDialog *>(QApplication::activeModalWidget());
            if (d) {
                d->setTextValue("#guigroup");
                d->accept();
            }
        });
        action("Join channel");
        return waitFor(
            app, [this] { return window.statusBar()->currentMessage().startsWith("Joined #guigroup"); });
    }
    bool approve(const GroupWindow &other) {
        action("Verify Onyx devices");
        edit(verify, "deviceAccount", other.account);
        click(verify, "lookupDevices");
        if (!waitFor(app, [this] { return verify->findChild<QPushButton *>("verifyDevice")->isEnabled(); }))
            return fail("directory");
        edit(verify, "deviceFingerprint", other.fingerprint);
        click(verify, "verifyDevice");
        return label(verify, "deviceReviewStatus").contains("verified for this connection");
    }
    bool awaitStatus(QString prefix, const char *start = nullptr) {
        if (start)
            click(room, start);
        if (waitFor(app, [this, &prefix] { return label(room, "groupStatus").startsWith(prefix); }))
            return true;
        return fail(prefix);
    }
    bool checkpoint(const GroupWindow &owner) {
        const auto lines = label(owner.room, "groupStatus").split('\n');
        if (lines.size() != 3)
            return fail("accepted checkpoint");
        edit(room, "groupEpoch", "2");
        edit(room, "groupHash", lines[1].section(' ', 1));
        edit(room, "groupFingerprint", owner.fingerprint);
        click(room, "groupCheckpoint");
        return awaitStatus("Verified epoch 2");
    }
    bool sendBeforeCheckpoint(GroupWindow &guest) {
        const QString text = "Arrived before the member approved the checkpoint";
        auto *prior = dynamic_cast<ComicCanvas *>(guest.window.findChild<QWidget *>("transcriptCanvas"));
        const auto previousCount = prior->messageCount();
        auto *input = window.findChild<QTextEdit *>("ircComposer");
        input->setPlainText(text);
        for (auto *b : window.findChildren<QPushButton *>())
            if (b->text() == "Send") {
                b->click();
                break;
            }
        auto *printable = dynamic_cast<ComicCanvas *>(guest.window.findChild<QWidget *>("transcriptCanvas"));
        if (!waitFor(app,
                     [&] {
                         if (!input->toPlainText().isEmpty())
                             return false;
                         for (auto i = previousCount; i < printable->messageCount(); ++i)
                             if (printable->messageAt(i).text == "[Encrypted room message]")
                                 return true;
                         return false;
                     }) ||
            guest.window.findChild<QWidget *>("protectedCanvas"))
            return fail("message before checkpoint");
        if (!guest.checkpoint(*this))
            return false;
        return waitFor(app,
                       [&] {
                           auto *opened = dynamic_cast<ComicCanvas *>(
                               guest.window.findChild<QWidget *>("protectedCanvas"));
                           if (!opened)
                               return false;
                           for (int i = 0; i < opened->messageCount(); ++i)
                               if (opened->messageAt(i).text == text)
                                   return true;
                           return false;
                       }) ||
               fail("retained ciphertext after checkpoint");
    }
    bool checkRedactedDelivery(GroupWindow& guest) {
        const QString text="Protected moderation fixture";
        if (!sendTo(guest,text)) return false;
        auto* view=dynamic_cast<ComicCanvas*>(guest.window.findChild<QWidget*>("protectedCanvas"));
        if(!view) return fail("protected moderation view");
        QString id;
        for(qsizetype i=0;i<view->messageCount();++i)
            if(view->messageAt(i).text==text) id=view->messageAt(i).msgid;
        if(id.isEmpty()) return fail("protected moderation message ID");
        const auto contains=[&](const ComicCanvas* canvas) {
            for(qsizetype i=0;i<canvas->messageCount();++i)
                if(canvas->messageAt(i).msgid==id) return true;
            return false;
        };
        if(!contains(guest.window.canvas)) return fail("public moderation marker");
        // Feed the server notification to the real receiver, then replay the
        // same retained ciphertext from the daemon, which still has its copy.
        guest.window.processLines({":"+account.toStdString()+"!fixture@localhost REDACT #guigroup "+id.toStdString()});
        if(contains(view)||contains(guest.window.canvas))return fail("protected moderation removal");
        if(!waitFor(app,[&]{return !guest.window.history.pending();}))return fail("prior moderation history request");
        click(guest.room,"groupHistory");
        if(!guest.window.history.pending())return fail("moderated history request");
        if(!waitFor(app,[&]{return !guest.window.history.pending();}))return fail("moderated history refresh");
        return (!contains(view) && !contains(guest.window.canvas)) || fail("redacted history returned");
    }
    bool historyOnly(GroupWindow &guest) {
        const QString text = "Recovered from genuine server history without sender account-tag";
        guest.window.simulateMissedDelivery = true;
        auto *input = window.findChild<QTextEdit *>("ircComposer");
        input->setPlainText(text);
        for (auto *b : window.findChildren<QPushButton *>())
            if (b->text() == "Send") {
                b->click();
                break;
            }
        if (!waitFor(app,
                     [&] { return input->toPlainText().isEmpty() && !guest.window.simulateMissedDelivery; }))
            return fail("history simulation");
        click(guest.room, "groupHistory");
        return waitFor(app,
                       [&] {
                           auto *view = dynamic_cast<ComicCanvas *>(
                               guest.window.findChild<QWidget *>("protectedCanvas"));
                           if (!view)
                               return false;
                           for (int i = 0; i < view->messageCount(); ++i)
                               if (view->messageAt(i).text == text)
                                   return view->messageAt(i).who == "Room history";
                           return false;
                       }) ||
               fail("history-only decryption");
    }
    bool overlappingSend(GroupWindow &other) {
        const QString reply = "Concurrent recipient reply";
        other.window.beforeProtectedDelivery = [&other, reply] {
            other.window.findChild<QTextEdit *>("ircComposer")->setPlainText(reply);
            for (auto *b : other.window.findChildren<QPushButton *>())
                if (b->text() == "Send") {
                    b->click();
                    break;
                }
        };
        if (!sendTo(other, "Delivered during recipient roster refresh"))
            return false;
        return waitFor(app, [&] {
            auto *transcript = dynamic_cast<ComicCanvas *>(window.findChild<QWidget *>("protectedCanvas"));
            if (!transcript)
                return false;
            for (int i = 0; i < transcript->messageCount(); ++i)
                if (transcript->messageAt(i).text == reply)
                    return true;
            return false;
        });
    }
    bool sendTo(GroupWindow &other, const QString &message) {
        auto *input = window.findChild<QTextEdit *>("ircComposer");
        input->setPlainText(message);
        for (auto *b : window.findChildren<QPushButton *>())
            if (b->text() == "Send") {
                b->click();
                break;
            }
        const auto has = [&] {
            auto *canvas = dynamic_cast<ComicCanvas *>(other.window.findChild<QWidget *>("protectedCanvas"));
            if (!canvas)
                return false;
            for (int i = 0; i < canvas->messageCount(); ++i)
                if (canvas->messageAt(i).text == message)
                    return true;
            return false;
        };
        if (!waitFor(app, [&] { return input->toPlainText().isEmpty() && has(); }))
            return fail("encrypted delivery");
        auto *transcript = dynamic_cast<ComicCanvas *>(other.window.findChild<QWidget *>("transcriptCanvas"));
        for (int i = 0; i < transcript->messageCount(); ++i)
            if (transcript->messageAt(i).text == message)
                return fail("plaintext in printable transcript");
        return true;
    }
    bool heldAfterRetirement() {
        const QString text = "Message after peer retirement";
        auto *input = window.findChild<QTextEdit *>("ircComposer");
        input->setPlainText(text);
        for (auto *b : window.findChildren<QPushButton *>())
            if (b->text() == "Send") {
                b->click();
                break;
            }
        const bool held = waitFor(app, [this] {
            return label(room, "groupStatus").contains("complete device directory") ||
                   label(room, "groupStatus").contains("changed") ||
                   window.statusBar()->currentMessage().startsWith("Review the protected room");
        });
        if (!held || input->toPlainText() != text)
            return fail("retired recipient hold");
        return true;
    }
    bool cancelDirectory() {
        auto *coordinator = dynamic_cast<ProtectedRoom *>(room);
        bool stopped = false;
        window.afterDirectoryRequest = [&] {
            if (!coordinator->listing())
                return;
            stopped = true;
            click(room, "groupRelease");
            edit(verify, "deviceAccount", account);
            click(verify, "lookupDevices");
        };
        click(room, "groupReview");
        const bool ok = waitFor(app, [&] {
            return stopped && label(room, "groupStatus").contains("Reconnect") &&
                   !verify->findChild<QPushButton *>("verifyDevice")->isEnabled();
        });
        window.afterDirectoryRequest = {};
        return ok || fail("cancel unlabelled same-account directory lookup");
    }
    bool retire() {
        if (!verify)
            return true;
        if (room)
            click(room, "groupRelease");
        if (window.findChild<QWidget *>("protectedCanvas") || window.findChild<QWidget *>("historicalCanvas"))
            return fail("transient plaintext survived device release");
        action("Verify Onyx devices");
        confirm("retireLocalDevice");
        return waitFor(app,
                       [this] { return label(verify, "localDeviceStatus").startsWith("Device removed"); });
    }
    void close() {
        window.close();
        waitFor(app, [this] { return !window.isVisible(); });
    }

  private:
    bool fail(const QString &step) const {
        std::cerr << "Group GUI " << step.toStdString() << " [" << account.toStdString() << "] "
                  << const_cast<ChatWindow &>(window).statusBar()->currentMessage().toStdString();
        if (room)
            std::cerr << "; " << label(room, "groupStatus").toStdString();
        if (verify)
            std::cerr << "; " << label(verify, "deviceReviewStatus").toStdString();
        std::cerr << '\n';
        return false;
    }
    void action(QString name) {
        for (auto *a : window.findChildren<QAction *>())
            if (a->text() == name) {
                a->trigger();
                return;
            }
    }
    void confirm(const char *button) {
        QTimer::singleShot(0, verify, [] {
            auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
            if (box)
                box->button(QMessageBox::Yes)->click();
        });
        click(verify, button);
    }
    static void edit(QDialog *d, const char *name, const QString &value) {
        d->findChild<QLineEdit *>(name)->setText(value);
    }
    static void click(QDialog *d, const char *name) { d->findChild<QPushButton *>(name)->click(); }
    static QString label(QDialog *d, const char *name) { return d->findChild<QLabel *>(name)->text(); }
    QApplication &app;
    quint16 port;
    QString account, fingerprint, firstBackup;
    QTemporaryDir backup;
    ChatWindow window;
    QDialog *verify = nullptr;
    QDialog *room = nullptr;
};
static bool liveOnyxGroup(QApplication &app, quint16 port) {
    GroupWindow owner(app, port, "guifounder"), guest(app, port, "guimember");
    if (!owner.connectAndEnroll())
        return false;
    bool ok = owner.create() && owner.rotate(1) && owner.seedArchive() && guest.connectAndEnroll();
    if (ok)
        ok = owner.approve(guest) && guest.approve(owner) && guest.join() &&
             guest.awaitStatus("Required-room policy verified") &&
             guest.awaitStatus("Members and operator", "groupReview") && owner.rotate(2) &&
             owner.sendBeforeCheckpoint(guest) &&
             owner.sendTo(guest, QStringLiteral("Owner ") + QString(1400, 'a')) &&
             guest.sendTo(owner, "Member reply") && owner.checkRedactedDelivery(guest) && owner.overlappingSend(guest) &&
             owner.historyOnly(guest) && owner.cancelBackupRead() && owner.recoverArchive() &&
             owner.sendTo(guest, "Current epoch after history read");
    if (!guest.retire())
        ok = false;
    if (ok)
        ok = owner.heldAfterRetirement();
    guest.close();
    if (!owner.retire())
        ok = false;
    owner.close();
    GroupWindow cancellation(app, port, "guicancel");
    if (!cancellation.connectAndEnroll() || !cancellation.create("#cancelroom") ||
        !cancellation.cancelDirectory())
        ok = false;
    cancellation.close();
    GroupWindow cleanup(app, port, "guicancel");
    if (!cleanup.connectAndEnroll(true) || !cleanup.retire())
        ok = false;
    cleanup.close();
    if (ok)
        puts("Two Qt windows enrolled, cross-verified, established two epochs and exchanged protected comics "
             "over Onyx.");
    return ok;
}
