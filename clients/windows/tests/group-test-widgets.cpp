// Test-only access to the actual protected room and consent widgets.
#include <QApplication>
#include <QDialog>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QTimer>
#include <QTableWidget>
#include <QUuid>
#include <QKeyEvent>
#include <QScreen>
#include <QAccessible>
#include <QPointer>
#include <QComboBox>
#include <windows.h>
extern "C" __declspec(dllexport) int group_ui(const char *which, const char *operation, const char *id,
                                              const char *value, char *result, unsigned capacity) {
    QDialog *w = nullptr;
    for (auto *candidate : QApplication::topLevelWidgets())
        if (candidate->objectName() == which && candidate->isVisible())
            w = qobject_cast<QDialog *>(candidate);
    const QByteArray op(operation);
    static QPointer<QPushButton> priorButton;
    if (op == "NOPAGER") {
        for (auto *top : QApplication::topLevelWidgets())
            if (top->findChild<QWidget *>("nativePrivatePageControls")) return 0;
        return 1;
    }
    if (op == "OLDGONE") return priorButton.isNull();
    if (op == "NOPAIR") {
        for (auto *top : QApplication::topLevelWidgets())
            for (auto *panel : top->findChildren<QWidget *>("nativePrivatePair"))
                if (panel->isVisible())
                    return 0;
        return 1;
    }
    if (op == "NOVIEW") {
        for (auto *top : QApplication::topLevelWidgets())
            for (auto *cell : top->findChildren<QWidget *>("nativePrivatePose"))
                if (cell->width() == 320 && cell->height() == 276)
                    return 0;
        return 1;
    }
    if (!w)
        return 0;
    if (op == "VISIBLE")
        return 1;
    auto *item = w->findChild<QWidget *>(id);
#ifdef COMIC_CHAT_NATIVE_PAIR_BINDING
    if (op=="CHANGEBODY" || op=="CHANGESENDER" || op=="CHANGEPOSE") {
        auto* table=qobject_cast<QTableWidget*>(item);
        if (!table || !table->rowCount()) return 0;
        const int column=op=="CHANGESENDER" ? 0 : op=="CHANGEBODY" ? 1 : 2;
        const auto index=table->model()->index(table->rowCount()-1,column);
        const int role=op=="CHANGEPOSE" ? Qt::UserRole : Qt::DisplayRole;
        const auto previous=index.data(role);
        return table->model()->setData(index,QStringLiteral("Changed fixture row"),role) &&
               table->model()->setData(index,previous,role);
    }
#endif
    if (!item)
        return 0;
    if (op == "CLICK" || op == "YES") {
        auto *button = qobject_cast<QPushButton *>(item);
        if (!button || !button->isEnabled())
            return 0;
        if (op == "YES")
            QTimer::singleShot(0, w, [] {
                if (auto *m = qobject_cast<QMessageBox *>(QApplication::activeModalWidget()))
                    m->button(QMessageBox::Yes)->click();
            });
        button->click();
        return 1;
    }
    if (op == "READPAGE") {
        auto *label = qobject_cast<QLabel*>(item);
        auto *info = label ? QAccessible::queryAccessibleInterface(label) : nullptr;
        return label && label->isVisible() && info && info->role()==QAccessible::StaticText &&
               info->text(QAccessible::Name)==QString::fromUtf8(value);
    }
    if (op == "KEYNAV" || op == "ARMNAV" || op == "STALEUP" || op == "DISABLED") {
        auto *button = qobject_cast<QPushButton *>(item);
        if (!button || !button->isVisible()) return 0;
        const auto *access = QAccessible::queryAccessibleInterface(button);
        const QString expected = QString(id).contains("Previous") ? "Previous protected speech page" : "Next protected speech page";
        if (!access || access->role()!=QAccessible::Button || access->text(QAccessible::Name)!=expected) return 0;
        if (op=="DISABLED") return !button->isEnabled() && access->state().disabled;
        if (!button->isEnabled() || !(button->focusPolicy() & Qt::TabFocus)) return 0;
        if (op=="STALEUP") {
            if (!priorButton.isNull() || button->isDown()) return 0;
            QKeyEvent oldRelease(QEvent::KeyRelease,Qt::Key_Space,Qt::NoModifier);
            QApplication::sendEvent(button,&oldRelease);
            return !button->isDown();
        }
        button->setFocus(Qt::TabFocusReason);
        QKeyEvent press(QEvent::KeyPress,Qt::Key_Space,Qt::NoModifier);
        QApplication::sendEvent(button,&press);
        if (op=="ARMNAV") { priorButton=button; return button->isDown(); }
        QKeyEvent release(QEvent::KeyRelease,Qt::Key_Space,Qt::NoModifier);
        QApplication::sendEvent(button,&release);
        return 1;
    }
    if (op == "DEVICES") {
        // A device list starts on the system default and locks while a call is joining or live.
        auto *box = qobject_cast<QComboBox *>(item);
        if (!box || box->count() < 1 || !box->itemData(0).toByteArray().isEmpty()) return 0;
        return QByteArray(value) == "locked" ? !box->isEnabled() : box->isEnabled();
    }
    if (op == "SET") {
        if (auto *e = qobject_cast<QLineEdit *>(item))
            e->setText(QString::fromUtf8(value));
        else if (auto *e = qobject_cast<QPlainTextEdit *>(item))
            e->setPlainText(QString::fromUtf8(value));
        else
            return 0;
        return 1;
    }
    if (op == "DRAFTCOPY") {
        auto *editor = qobject_cast<QLineEdit *>(item);
        if (!editor || editor->text().isEmpty() || editor->dragEnabled() ||
            editor->contextMenuPolicy() != Qt::NoContextMenu)
            return 0;
        auto seq = GetClipboardSequenceNumber();
        editor->selectAll();
        for (auto key : {Qt::Key_C, Qt::Key_X, Qt::Key_Insert}) {
            QKeyEvent copy(QEvent::KeyPress, key, Qt::ControlModifier);
            QApplication::sendEvent(editor, &copy);
        }
        editor->deselect();
        return !editor->text().isEmpty() && seq == GetClipboardSequenceNumber();
    }
    if (op == "PAIRHASH") {
        // The two-speaker panel: a fixed, inert, uncopyable 320x276 raster.
        if (!item->isVisible() || item->size() != QSize(320, 276) ||
            !item->testAttribute(Qt::WA_TransparentForMouseEvents) || item->focusPolicy() != Qt::NoFocus ||
            item->contextMenuPolicy() != Qt::NoContextMenu || item->acceptDrops())
            return 0;
        const auto seq = GetClipboardSequenceNumber();
        QKeyEvent copy(QEvent::KeyPress, Qt::Key_C, Qt::ControlModifier);
        QApplication::sendEvent(item, &copy);
        if (seq != GetClipboardSequenceNumber())
            return 0;
        QImage image(item->size(), QImage::Format_RGB32);
        struct Wipe { QImage &image; ~Wipe(){ SecureZeroMemory(image.bits(),image.sizeInBytes()); } } wipe{image};
        image.fill(Qt::white);
        item->render(&image);
        quint32 h = 2166136261u;
        const auto *colors = reinterpret_cast<const QRgb *>(image.constBits());
        for (qsizetype i = 0; i < image.sizeInBytes() / 4; ++i)
            h = (h ^ (colors[i] & 0xffffffu)) * 16777619u;
        const auto text = QByteArray::number(h);
        if (unsigned(text.size()) >= capacity)
            return 0;
        memcpy(result, text.constData(), size_t(text.size()) + 1);
        return 1;
    }
    if (op == "POSEHASH" || op == "POSEBYTES" || op == "VIEWBYTES") {
        auto *table = qobject_cast<QTableWidget *>(item);
        if (!table)
            return 0;
        QByteArray out = "NONE";
        QWidget *cell = table->rowCount() > 0 && table->columnCount() > 2
                            ? table->cellWidget(table->rowCount() - 1, 2)
                            : nullptr;
        if (cell) {
            if (!cell->testAttribute(Qt::WA_TransparentForMouseEvents) ||
                cell->focusPolicy() != Qt::NoFocus || cell->contextMenuPolicy() != Qt::NoContextMenu ||
                cell->acceptDrops())
                return 0;
            auto seq = GetClipboardSequenceNumber();
            for (auto *target : {static_cast<QWidget *>(table), cell}) {
                QKeyEvent copy(QEvent::KeyPress, Qt::Key_C, Qt::ControlModifier);
                QApplication::sendEvent(target, &copy);
            }
            if (seq != GetClipboardSequenceNumber())
                return 0;
            const bool expanded = cell->size() == QSize(320, 276);
            if (op == "VIEWBYTES") {
                if (!expanded || !QRegion(cell->rect()).subtracted(cell->visibleRegion()).isEmpty()) {
                    const auto r = cell->visibleRegion().boundingRect();
                    fprintf(stderr,"Clipped private cell %dx%d visible at %d,%d extent %dx%d\n",cell->width(),cell->height(),r.x(),r.y(),r.width(),r.height());
                    fprintf(stderr,"Table viewport %dx%d, room %dx%d\n",table->viewport()->width(),table->viewport()->height(),w->width(),w->height());
                    return 0;
                }
                const QRect physical(cell->mapToGlobal(QPoint()), cell->size());
                if (!cell->screen()->availableGeometry().contains(physical)) {
                    fprintf(stderr,"Private cell extends outside screen at %d,%d\n",physical.x(),physical.y());
                    return 0;
                }
            }
            const QRect region = op == "VIEWBYTES" ? QRect(0, 0, 320, 180)
                                 : expanded ? QRect(112, 180, 96, 96) : cell->rect();
            QImage image(region.size(), QImage::Format_RGB32);
            struct Wipe { QImage &image; ~Wipe(){ SecureZeroMemory(image.bits(),image.sizeInBytes()); } } wipe{image};
            image.fill(Qt::white);
            cell->render(&image, QPoint(), QRegion(region));
            if (op == "POSEBYTES" || op == "VIEWBYTES") {
                if (image.sizeInBytes() != capacity)
                    return 0;
                memcpy(result, image.constBits(), capacity);
                return 1;
            }
            quint32 h = 2166136261u;
            const auto *colors = reinterpret_cast<const QRgb *>(image.constBits());
            for (qsizetype i = 0; i < image.sizeInBytes() / 4; ++i)
                h = (h ^ (colors[i] & 0xffffffu)) * 16777619u;
            out = QByteArray::number(h);
        }
        if (op == "VIEWBYTES" || op == "POSEBYTES" || size_t(out.size()) >= capacity)
            return 0;
        memcpy(result, out.constData(), out.size());
        result[out.size()] = 0;
        return 1;
    }
    if (op == "LASTBODY" || op == "CONTID" || op == "CONTBODY") {
        auto* table=qobject_cast<QTableWidget*>(item);
        if (!table || !table->rowCount()) return 0;
        const auto* body=table->item(table->rowCount()-1,1);
        if (!body) return 0;
        if (op != "LASTBODY") {
            // The fixture navigates the current transcript revision. Even a
            // byte-identical replacement or a model reset retires prior input.
            auto *model = table->model();
            constexpr auto property = "fixtureContinuationRevision";
            if (!model->property(property).isValid()) {
                auto renew = [model] { model->setProperty("fixtureContinuationRevision", QUuid::createUuid().toRfc4122().toHex()); };
                renew();
                QObject::connect(model, &QAbstractItemModel::dataChanged, model, renew);
                QObject::connect(model, &QAbstractItemModel::rowsInserted, model, renew);
                QObject::connect(model, &QAbstractItemModel::rowsRemoved, model, renew);
                QObject::connect(model, &QAbstractItemModel::rowsMoved, model, renew);
                QObject::connect(model, &QAbstractItemModel::layoutChanged, model, renew);
                QObject::connect(model, &QAbstractItemModel::modelReset, model, renew);
            }
            const QByteArray token = model->property(property).toByteArray();
            if (op == "CONTID") {
                if (size_t(token.size()) >= capacity) return 0;
                memcpy(result,token.constData(),token.size());
                result[token.size()] = 0;
                return 1;
            }
            if (token != value) return 0;
        }
        auto bytes=body->text().toUtf8();
        const bool fits=size_t(bytes.size())<capacity && !bytes.contains(char(0));
        if(fits) {memcpy(result,bytes.constData(),bytes.size());result[bytes.size()]=0;}
        SecureZeroMemory(bytes.data(),bytes.size());
        return fits;
    }
    if (op == "TEXT") {
        QString s;
        if (auto *e = qobject_cast<QLabel *>(item))
            s = e->text();
        else if (auto *e = qobject_cast<QLineEdit *>(item))
            s = e->text();
        else if (auto *table = qobject_cast<QTableWidget *>(item)) {
            for (int row = 0; row < table->rowCount(); ++row)
                s += table->item(row, 0)->text() + "|" + table->item(row, 1)->text() + "|";
        } else
            return 0;
        auto b = s.toUtf8().replace('\n', '|');
        if (size_t(b.size()) >= capacity)
            return 0;
        memcpy(result, b.constData(), b.size());
        result[b.size()] = 0;
        return 1;
    }
    return 0;
}
