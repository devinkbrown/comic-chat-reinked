// SPDX-License-Identifier: AGPL-3.0-or-later
#include "protected_bridge.h"

#include "../device_review_dialog.h"
#include "../protected_room.h"

#include <QComboBox>
#include <QCryptographicHash>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QValidator>

namespace comic_native {
namespace {

void erase(QByteArray& bytes) {
    volatile char* p = bytes.data();
    for (qsizetype i = 0; i < bytes.size(); ++i) p[i] = 0;
    bytes.clear();
}

void erase(std::string& text) {
    volatile char* p = text.data();
    for (size_t i = 0; i < text.size(); ++i) p[i] = 0;
    text.clear();
}

std::string tagOf(const ircv3::Message& m, const char* name) {
    const auto it = m.tags.find(name);
    return it != m.tags.end() && it->second ? *it->second : std::string{};
}

std::string nickOf(const std::string& prefix) { return prefix.substr(0, prefix.find('!')); }

QByteArray bytes(const std::string& s) { return QByteArray(s.data(), qsizetype(s.size())); }

std::string plainCaption(QString text) {
    // "&Verify" -> "Verify", "&&" -> "&".
    QString out;
    for (qsizetype i = 0; i < text.size(); ++i) {
        if (text[i] == '&' && i + 1 < text.size()) ++i;
        out += text[i];
    }
    return out.toStdString();
}

} // namespace

struct ProtectedBridge::State {
    Host host;
    std::unique_ptr<DeviceReviewDialog> devices;
    std::unique_ptr<ProtectedRoom> room;
    Scope bound;
    bool isBound = false, required = false;
    QByteArray draft;  // submitted text, until membership is checked

    bool verified(Scope& scope) const { return host.verified && host.verified(scope); }
    bool canUse() const {
        Scope scope;
        return verified(scope);
    }
    // Binds the room to the proven account, once per account.
    bool ensureBound() {
        Scope scope;
        if (!verified(scope)) return false;
        if (isBound && scope.host == bound.host && scope.port == bound.port && scope.server == bound.server &&
            scope.account == bound.account)
            return true;
        devices->reset();
        room->bind({bytes(scope.host), scope.port, bytes(scope.server), bytes(scope.account)}, bytes(scope.nick));
        bound = std::move(scope);
        isBound = true;
        required = false;
        if (host.channel) room->select(bytes(host.channel()));
        notePolicy();
        return true;
    }
    void notePolicy() {
        const bool now = isBound && host.required && host.required();
        if (now == required) return;
        required = now;
        room->policyChanged();
        if (!required && host.clearShown) host.clearShown(false);
    }
    void show(const ircv3::Message& m, const QByteArray& body, const std::string& sender, bool historical) {
        if (body.isEmpty() || !host.show) return;
        std::string text = body.toStdString();
        host.show(sender, text, tagOf(m, "time"), tagOf(m, "msgid"), historical);
        erase(text);
    }
    void completeSend(const QByteArray& digest) {
        if (draft.isEmpty() || QCryptographicHash::hash(draft, QCryptographicHash::Sha256) != digest) {
            erase(draft);
            return;
        }
        const auto sealed = room->sealValidated(draft);
        erase(draft);
        if (sealed.isEmpty() || !host.channel) return;
        if (sendSealed("@+onyx/e2ee=mls PRIVMSG " + bytes(host.channel()) + " :" + sealed) && host.sent) host.sent();
    }
    // Group lines only ever go to the selected protected room.
    bool sendSealed(const QByteArray& line) {
        const auto parsed = ircv3::parse(line.toStdString());
        if (!parsed || parsed->parameters.empty() || !room->matches(bytes(parsed->parameters[0])) || !host.sealed)
            return false;
        return host.sealed(line.toStdString());
    }

    QDialog* dialog(Form form) const {
        return form == Form::room ? static_cast<QDialog*>(room.get()) : static_cast<QDialog*>(devices.get());
    }
    // Every visible control of a form, in order, with a stable key.
    template <class Visit> void each(Form form, Visit visit) const {
        QDialog* window = dialog(form);
        auto* layout = qobject_cast<QFormLayout*>(window->layout());
        if (!layout) return;
        for (int i = 0; i < layout->rowCount(); ++i) {
            auto* labelItem = layout->itemAt(i, QFormLayout::LabelRole);
            auto* fieldItem = layout->itemAt(i, QFormLayout::FieldRole);
            if (!fieldItem) fieldItem = layout->itemAt(i, QFormLayout::SpanningRole);
            QWidget* field = fieldItem ? fieldItem->widget() : nullptr;
            if (!field || !field->isVisibleTo(window)) continue;
            auto* labelWidget = labelItem ? qobject_cast<QLabel*>(labelItem->widget()) : nullptr;
            const std::string label = labelWidget ? plainCaption(labelWidget->text()) : std::string{};
            const std::string row = "row" + std::to_string(i);
            auto keyOf = [](QWidget* w, const std::string& fallback) {
                return w->objectName().isEmpty() ? fallback : w->objectName().toStdString();
            };
            if (qobject_cast<QLineEdit*>(field) || qobject_cast<QComboBox*>(field) ||
                qobject_cast<QPushButton*>(field) || qobject_cast<QLabel*>(field)) {
                visit(keyOf(field, row), label, field);
                continue;
            }
            // A row of buttons.
            int j = 0;
            for (auto* button : field->findChildren<QPushButton*>(Qt::FindDirectChildrenOnly)) {
                if (!button->isVisibleTo(window)) continue;
                visit(keyOf(button, row + "." + std::to_string(j)), j == 0 ? label : std::string{}, button);
                ++j;
            }
        }
    }
    QWidget* find(Form form, const std::string& key) const {
        QWidget* found = nullptr;
        each(form, [&](const std::string& k, const std::string&, QWidget* w) {
            if (!found && k == key) found = w;
        });
        return found;
    }
};

ProtectedBridge::ProtectedBridge(Host host, std::string backupDirectory)
    : d(std::make_unique<State>()), backups_(std::move(backupDirectory)) {
    d->host = std::move(host);
    State* s = d.get();
    d->devices = std::make_unique<DeviceReviewDialog>(nullptr);
    d->devices->setAsk([s](const QString& title, const QString& text, std::function<void()> yes) {
        if (s->host.confirm) s->host.confirm(title.toStdString(), text.toStdString(), std::move(yes));
    });
    ProtectedRoom::Host room{};
    room.canUse = [s] { return s->canUse(); };
    room.capable = [s] { return s->host.capable && s->host.capable(); };
    room.required = [s] { return s->host.required && s->host.required(); };
    room.directoryBusy = [s] { return s->devices->usingDirectory(); };
    room.channel = [s] { return s->host.channel ? bytes(s->host.channel()) : QByteArray{}; };
    room.trusted = [s](const onyx::Peer& peer) { return s->devices->trusts(peer); };
    room.requestCaps = [s] { return s->host.requestCaps && s->host.requestCaps(); };
    room.sendCommand = [s](const QByteArray& line) {
        return s->canUse() && s->host.command && s->host.command(line.toStdString());
    };
    room.sendProtected = [s](const QByteArray& line) { return s->sendSealed(line); };
    // Group lines are written at once, never queued behind paced lines.
    room.cancelProtectedQueue = [] {};
    room.holdPolicy = [s] { if (s->host.holdPolicy) s->host.holdPolicy(); };
    room.readPolicy = [s] { if (s->host.readPolicy) s->host.readPolicy(); };
    room.submitVerified = [s](const QByteArray& digest) { s->completeSend(digest); };
    room.clearTransient = [s] { if (s->host.clearShown) s->host.clearShown(false); };
    room.showDeferred = [s](const ircv3::Message& m, QByteArray& body, bool identified) {
        s->show(m, body, identified ? nickOf(m.prefix) : std::string("Room history"), false);
    };
    room.refreshHistory = [s] { return s->host.refreshHistory && s->host.refreshHistory(); };
    room.clearHistorical = [s] { if (s->host.clearShown) s->host.clearShown(true); };
    room.showHistorical = [s](const ircv3::Message& m, QByteArray& body) { s->show(m, body, "Room history", true); };
    d->room = std::make_unique<ProtectedRoom>(nullptr, std::move(room), QString::fromStdString(backups_));
    d->devices->directoryReviewed = [s](const QByteArray& account, const QList<onyx::Peer>& peers, bool complete) {
        s->room->reviewedDirectory(account, peers, complete);
    };
}

ProtectedBridge::~ProtectedBridge() {
    if (d) {
        erase(d->draft);
        d->devices->directoryReviewed = {};
        d->room.reset();
        d->devices.reset();
    }
}

void ProtectedBridge::receive(const ircv3::Message& m, const std::string& nick) {
    if (d->isBound) {
        // Signing in again, or as someone else, ends what the account proved.
        const bool changed = ((m.command == "900" || m.command == "901") && m.prefix == d->bound.server) ||
                             (m.command == "ACCOUNT" && ircv3::fold_name(nickOf(m.prefix), "ascii") ==
                                                            ircv3::fold_name(nick, "ascii"));
        if (changed) {
            reset();
            return;
        }
    }
    if (!d->ensureBound()) return;
    if (!d->room->listing()) d->devices->receive(m, nick);
    d->notePolicy();
    d->room->observe(m);
    if (m.command == "PRIVMSG" && m.parameters.size() == 2 && ircv3::encrypted_room_message(m) &&
        d->room->matches(bytes(m.parameters[0]))) {
        auto body = d->room->open(m);
        if (!body.isEmpty()) d->show(m, body, nickOf(m.prefix), false);
        erase(body);
    }
}

void ProtectedBridge::select(const std::string& room) {
    if (!d->ensureBound()) return;
    d->room->select(bytes(room));
    d->notePolicy();
}

void ProtectedBridge::history(const std::vector<ircv3::HistoryEntry>& entries) {
    if (!d->ensureBound()) return;
    for (const auto& entry : entries)
        if (entry.sealed) d->room->remember(*entry.sealed, true);
    d->room->openStored();
}

void ProtectedBridge::discard(const std::string& id) {
    if (d->isBound) d->room->discardMessage(id);
}

void ProtectedBridge::reset() {
    erase(d->draft);
    d->devices->reset();
    d->room->reset();
    d->isBound = false;
    d->required = false;
    d->bound = {};
    if (d->host.clearShown) d->host.clearShown(false);
}

bool ProtectedBridge::matches(const std::string& target) const {
    return d->isBound && d->room->matches(bytes(target));
}

bool ProtectedBridge::submit(std::string& text) {
    QByteArray encoded = bytes(text);
    erase(text);
    // A refused submit (another send still being checked) keeps that one.
    if (!d->ensureBound() || !d->room->submit(encoded)) {
        erase(encoded);
        return false;
    }
    erase(d->draft);
    d->draft = std::move(encoded);
    return true;
}

bool ProtectedBridge::present(Form form) {
    if (!d->ensureBound()) return false;
    if (form == Form::room) {
        if (d->host.channel) d->room->select(bytes(d->host.channel()));
        d->notePolicy();
        d->room->show();
        return true;
    }
    State* s = d.get();
    d->devices->present({bytes(d->bound.host), d->bound.port, bytes(d->bound.server), bytes(d->bound.account)},
                        [s](QByteArray line) {
                            return s->canUse() && !s->room->listing() && s->host.command &&
                                   s->host.command(line.toStdString());
                        });
    return true;
}

void ProtectedBridge::dismissed(Form form) { d->dialog(form)->hide(); }

std::vector<ProtectedBridge::Field> ProtectedBridge::fields(Form form) const {
    std::vector<Field> out;
    d->each(form, [&](const std::string& key, const std::string& label, QWidget* w) {
        Field f;
        f.key = key;
        f.label = label;
        f.enabled = w->isEnabled();
        if (auto* line = qobject_cast<QLineEdit*>(w)) {
            const bool secret = line->echoMode() != QLineEdit::Normal;
            f.empty = line->text().isEmpty();
            f.kind = secret ? Kind::secret : Kind::text;
            if (!secret) f.text = line->text().toStdString();
        } else if (auto* box = qobject_cast<QComboBox*>(w)) {
            f.kind = Kind::choice;
            for (int i = 0; i < box->count(); ++i) f.choices.push_back(box->itemText(i).toStdString());
            f.current = box->currentIndex();
        } else if (auto* button = qobject_cast<QPushButton*>(w)) {
            f.kind = Kind::button;
            f.text = plainCaption(button->text());
        } else if (auto* note = qobject_cast<QLabel*>(w)) {
            f.kind = Kind::note;
            f.text = note->text().toStdString();
        }
        out.push_back(std::move(f));
    });
    return out;
}

bool ProtectedBridge::setText(Form form, const std::string& key, std::string& text) {
    auto* line = qobject_cast<QLineEdit*>(d->find(form, key));
    QString value = QString::fromStdString(text);
    erase(text);
    if (!line || !line->isEnabled() || line->isReadOnly()) return false;
    if (const QValidator* validator = line->validator(); validator && !value.isEmpty()) {
        int at = 0;
        if (validator->validate(value, at) == QValidator::Invalid) return false;
    }
    if (line->maxLength() > 0 && value.size() > line->maxLength()) return false;
    if (line->text() == value) return true;
    line->setText(value);
    emit line->textEdited(value);  // as if typed: the forms react to edits
    value.fill(QChar(0));
    return true;
}

void ProtectedBridge::choose(Form form, const std::string& key, int index) {
    auto* box = qobject_cast<QComboBox*>(d->find(form, key));
    if (!box || !box->isEnabled() || index < 0 || index >= box->count()) return;
    box->setCurrentIndex(index);
    emit box->activated(index);
}

void ProtectedBridge::press(Form form, const std::string& key) {
    if (form == Form::room && key == browseKey) return;  // the app asks for the file
    auto* button = qobject_cast<QPushButton*>(d->find(form, key));
    if (button && button->isEnabled()) button->click();
}

} // namespace comic_native
