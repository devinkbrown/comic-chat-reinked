// Included by qt_irc_test to exercise the application's admitted network/history path.
struct ModerationFixture {
    static bool replayRow(ChatWindow& window,const QByteArray& id,bool visible,bool damaged=false) {
        if (!window.redactionBound || window.redactionReadError!=damaged) return false;
        const auto room=window.currentChannel.toStdString(), key=id.toStdString();
        if (!damaged && window.history.redacted(key)==visible) return false;
        const auto other=key+"-unused";
        window.processLines({":Visitor!u@test NOTICE "+room+" :REDACT "+room+" "+other,
            ":unrelated.server REDACT "+room+" "+other,
            "@label=unsolicited :Visitor!u@test REDACT "+room+" "+other,
            ":Visitor!u@test REDACT #other-target "+other});
        if (window.history.redacted(other)) return false;
        const auto body=QStringLiteral("stale replay discriminator");
        window.processLines({":onyx.test BATCH +rewind chathistory "+room,
            "@batch=rewind;msgid="+key+";time=2025-01-01T00:00:00.000Z :Witness!u@test PRIVMSG "+room+" :"+body.toStdString(),
            ":onyx.test BATCH -rewind"});
        for (qsizetype i=0;i<window.canvas->messageCount();++i)
            if (window.canvas->messageAt(i).text==body) return visible;
        return !visible && (!damaged || window.statusBar()->currentMessage().contains("moderation cache"));
    }
    static bool freshAccount(QApplication& app,QString directory,quint16 port,QString account,QString channel,
                             const QByteArray& id,bool visible,bool damaged=false) {
        ChatWindow window({},directory);
        QTimer::singleShot(0,&window,[&] {
            auto* d=qobject_cast<QDialog*>(QApplication::activeModalWidget());
            if (!d) return;
            d->findChild<QLineEdit*>("ircServer")->setText("127.0.0.1");
            d->findChild<QSpinBox*>("ircPort")->setValue(port);
            d->findChild<QLineEdit*>("ircNickname")->setText("ModerationCheck");
            d->findChild<QLineEdit*>("ircChannel")->setText(channel);
            auto* auth=d->findChild<QComboBox*>("ircAuth");
            auth->setCurrentIndex(auth->findData("PLAIN"));
            d->findChild<QLineEdit*>("ircAccount")->setText(account);
            d->findChild<QLineEdit*>("ircSecret")->setText("local-attachment-password");
            d->accept();
        });
        QAction* connect=nullptr;
        for (auto* action:window.findChildren<QAction*>()) if (action->text()=="Connect") connect=action;
        if (!connect) return false;
        connect->trigger();
        if (!waitFor(app,[&]{return window.joined && !window.history.pending();}) ||
            !replayRow(window,id,visible,damaged)) return false;
        window.processLines({":ModerationCheck!u@test ACCOUNT replacement"});
        if (window.redactionBound || window.history.redacted(id.toStdString())) return false;
        connect->trigger();
        return waitFor(app,[&]{return window.socket->state()==QAbstractSocket::UnconnectedState;});
    }
    static bool cacheFiles() {
        QTemporaryDir dir;
        RedactionCache one(dir.path()), two(dir.path());
        auto bind=[](RedactionCache& cache){return cache.bind("tls.example",6697,"irc.example","first-account");};
        if (!dir.isValid() || !bind(one) || !bind(two) ||
            !one.remember("#private-room","opaque-first-ID") || !two.remember("#another","opaque-second-ID") ||
            !bind(one) || !one.contains("#private-room","opaque-first-ID") || !one.contains("#another","opaque-second-ID") ||
            one.contains("#another","opaque-first-ID") || one.contains("#private-room","opaque-first-id")) return false;
        for (int n=0;n<4;++n) {
            if (!two.bind(n==0?"elsewhere":"tls.example",n==1?443:6697,n==2?"elsewhere":"irc.example",n==3?"other":"first-account") ||
                two.contains("#private-room","opaque-first-ID")) return false;
        }
        QFile file(dir.filePath("onyx-redactions-v1.bin"));
        if (!file.open(QIODevice::ReadOnly)) return false;
        const auto original=file.readAll();
        file.close();
        for (const auto& literal:{"tls.example","irc.example","first-account","#private-room","opaque-first-ID"})
            if (original.contains(literal)) return false;
        auto write=[&](QByteArray payload) {
            if (!file.open(QIODevice::WriteOnly|QIODevice::Truncate)) return false;
            bool ok=file.write(payload)==payload.size();file.close();return ok;
        };
        // A valid old record expires even when no writes have occurred.
        auto aged=original.chopped(32);
        qToLittleEndian<qint64>(QDateTime::currentSecsSinceEpoch()-RedactionCache::lifetime-5,aged.data()+37);
        aged+=QCryptographicHash::hash(aged,QCryptographicHash::Sha256);
        if (!write(aged) || !bind(one) || one.contains("#private-room","opaque-first-ID") ||
            !one.contains("#another","opaque-second-ID") || file.size()!=original.size()-40) return false;
        // Seed a full index, then exercise eviction through an ordinary atomic write.
        auto full=original.first(37+40);
        for (int i=1;i<RedactionCache::capacity;++i)
            full+=original.mid(37,8)+QCryptographicHash::hash(QByteArray::number(i),QCryptographicHash::Sha256);
        full+=QCryptographicHash::hash(full,QCryptographicHash::Sha256);
        if (!write(full) || !bind(one) || !one.contains("#private-room","opaque-first-ID") ||
            !one.remember("#latest","latest-id") || !bind(two) || !two.contains("#latest","latest-id") ||
            two.contains("#private-room","opaque-first-ID") || file.size()!=full.size()) return false;
        auto corrupt=original;corrupt[40]^=1;
        for (const auto& bad:{corrupt,original.left(36),QByteArray(90000,'x')})
            if (!write(bad) || bind(one) || one.contains("#private-room","opaque-first-ID") ||
                one.remember("#private-room","never-store") || file.size()!=bad.size()) return false;
        return true;
    }
};
