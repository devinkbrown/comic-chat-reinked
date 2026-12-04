// Test driver for the actual device consent and directory widgets in the MFC process.
#include <QApplication>
#include <QDialog>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QPointer>
#include <QTimer>
#include <cstring>
namespace {
QPointer<QDialog> retiredWindow;
}

extern "C" __declspec(dllexport) int review_widget_close_modal(void* context, void (*closeAndPoll)(void*)) {
    for (auto* widget : QApplication::topLevelWidgets()) {
        if (widget->objectName() != "onyxDeviceReview" || !widget->isVisible()) continue;
        auto* dialog = qobject_cast<QDialog*>(widget);
        retiredWindow = dialog;
        bool survived = false;
        QTimer::singleShot(0, dialog, [&] {
            QPointer<QMessageBox> confirmation = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
            if (!confirmation) return;
            closeAndPoll(context);
            survived = !retiredWindow.isNull();
            if (confirmation) confirmation->button(QMessageBox::Yes)->click();
        });
        dialog->findChild<QPushButton*>("enrollLocalDevice")->click();
        return survived && !retiredWindow.isNull();
    }
    return false;
}

extern "C" __declspec(dllexport) int review_widget_step(int step) {
    QDialog *d = nullptr;
    for (auto *w : QApplication::topLevelWidgets())
        if (w->objectName()=="onyxDeviceReview" && w->isVisible()) d = qobject_cast<QDialog*>(w);
    if (!d) return step==8 && retiredWindow.isNull();
    const auto click = [d](const char *n){ d->findChild<QPushButton*>(n)->click(); };
    const auto confirm = [&](const char *action,bool yes){
        QTimer::singleShot(0,d,[yes]{
            if (auto* confirm=qobject_cast<QMessageBox*>(QApplication::activeModalWidget()))
                confirm->button(yes?QMessageBox::Yes:QMessageBox::No)->click();
        });
        click(action);
    };
    const auto local=d->findChild<QLabel*>("localDeviceStatus")->text();
    const auto state=d->findChild<QLabel*>("deviceReviewStatus")->text();
    switch(step){
        case 0: confirm("enrollLocalDevice",false); click("inspectLocalDevice"); return 1;
        case 1: if(!local.startsWith("This account has no device"))return 0;
                confirm("enrollLocalDevice",true);return 1;
        case 2: if(!local.startsWith("Enrolled."))return 0;
                d->findChild<QLineEdit*>("deviceAccount")->setText("stageacct");click("lookupDevices");return 1;
        case 3: if(!d->findChild<QPushButton*>("verifyDevice")->isEnabled())return 0;
                d->findChild<QLineEdit*>("deviceFingerprint")->setText(QString(64,'0'));click("verifyDevice");
                return d->findChild<QLabel*>("deviceReviewStatus")->text().startsWith("Fingerprint mismatch");
        case 4: d->findChild<QLineEdit*>("deviceFingerprint")->setText(local.split(' ').last());click("verifyDevice");
                return d->findChild<QLabel*>("deviceReviewStatus")->text().startsWith("Device fingerprint verified");
        case 5: confirm("retireLocalDevice",true); return 1;
        case 6: return local.startsWith("Device removed");
        case 7: return 1;
        default:return 0;
    }
}
