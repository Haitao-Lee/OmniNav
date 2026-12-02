#include "ArmJogPad.h"
#include "RobotWorker.h"
#include "ui_PunctureRobot.h"

#include <QApplication>
#include <QFile>
#include <QProcess>
#include <QTemporaryDir>
#include <QThread>
#include <QtTest>

namespace {
class PressTrace : public QObject {
public:
    PressTrace() { qApp->installEventFilter(this); }
    QStringList events;
private:
    bool eventFilter(QObject* o, QEvent* e) override {
        if (e->type() == QEvent::MouseButtonPress || e->type() == QEvent::MouseButtonDblClick) {
            const auto* m = static_cast<QMouseEvent*>(e);
            events << QString("%1/%2 x=%3 y=%4 buttons=%5 type=%6").arg(o->metaObject()->className(), o->objectName())
                .arg(m->pos().x()).arg(m->pos().y()).arg(int(m->buttons())).arg(int(e->type()));
        }
        return false;
    }
};
QByteArray readFile(const QString& path) {
    QFile f(path);
    return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
}

struct Peer : QProcess {
    ~Peer() override { if (state() != NotRunning) { kill(); waitForFinished(2000); } }
};

struct WorkerThread {
    QThread thread;
    RobotWorker* worker;
    explicit WorkerThread(URPorts ports) : worker(new RobotWorker(nullptr, ports)) {
        worker->moveToThread(&thread);
        QObject::connect(&thread, &QThread::started, worker, &RobotWorker::init);
        QObject::connect(&thread, &QThread::finished, worker, &QObject::deleteLater);
        thread.start();
    }
    ~WorkerThread() {
        QMetaObject::invokeMethod(worker, "disconnectAll", Qt::BlockingQueuedConnection);
        thread.quit();
        thread.wait();
    }
};
}

class ManualJogTest final : public QObject {
    Q_OBJECT
private slots:
    void staleHoldsCannotResume() {
        using namespace ManualJog;
        Hold hold;
        QVERIFY(!hold.press(-1, 1, 0) && !hold.press(6, -1, 0) && !hold.press(0, 2, 0));
        auto id = hold.press(5, -1, 100);
        QVERIFY(id && !hold.press(0, 1, 110));
        QVERIFY(hold.renew(id, 120));
        QVERIFY(!hold.renew(id, 120 + kHoldMs));
        QVERIFY(!hold.read().id && !hold.renew(id, 230));
        auto stuck = hold.press(0, 1, 300);
        for (int ms = 20; ms < kMaxHoldMs; ms += 20) QVERIFY(hold.renew(stuck, 300 + ms));
        QVERIFY(!hold.renew(stuck, 300 + kMaxHoldMs));

        Feedback f{true, true, kReady, 1.0};
        Session s;
        Press p{id, 0, 1, 0};
        QCOMPARE(s.step(p, f, kHoldMs).action, Action::None);
        p.time = 101;
        QCOMPARE(s.step(p, f, 101).action, Action::None);
        ++p.id;
        QCOMPARE(s.step(p, f, 102).action, Action::Arm);
        f.ticket = 11;
        const auto c = s.step(p, f, 110);
        QCOMPARE(c.action, Action::Pulse);
        QCOMPARE(c.ticket, 11);
        QCOMPARE(s.step(p, f, 120).action, Action::None);
        ++f.ticket;
        f.permitted = false;
        QCOMPARE(s.step(p, f, 130).action, Action::Stop);
        f = {true, true, kReady, 2.0};
        QCOMPARE(s.step(p, f, 140).action, Action::None);
        ++p.id;
        QCOMPARE(s.step(p, f, 150).action, Action::Arm);
        f.ticket = 1;
        p.time = 260;  // UI kept running, but the worker did not.
        QCOMPARE(s.step(p, f, 260).action, Action::Stop);
        ++p.id;
        f = {true, false, kReady, 2.1};
        QCOMPARE(s.step(p, f, 261).action, Action::None);
        f.still = true;
        QCOMPARE(s.step(p, f, 262).action, Action::None);
    }

    void realButtonsToDeliveredScript() {
        const QString deployed = qApp->applicationDirPath() + "/URScript.script";
        QVERIFY(!readFile(JOG_SOURCE).isEmpty());
        QCOMPARE(readFile(deployed), readFile(JOG_SOURCE));
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto log = dir.filePath("motion.log");
        Peer peer;
        peer.start(JOG_PYTHON, {"-IB", JOG_FIXTURE, "serve", JOG_SOURCE, log});
        QVERIFY(peer.waitForStarted(3000));
        QVERIFY2(peer.waitForReadyRead(4000), peer.readAllStandardError().constData());
        const auto ports = peer.readLine().trimmed().split(' ');
        QVERIFY(ports.size() == 2 && ports[0].toUShort() && ports[1].toUShort());
        WorkerThread runner({ports[0].toUShort(), ports[1].toUShort()});
        auto* w = runner.worker;
        QMainWindow window;
        const bool hiddenNative = qApp->platformName() != "offscreen";
        if (hiddenNative) window.setAttribute(Qt::WA_DontShowOnScreen);
        Ui::PunctureRobotClass ui;
        ui.setupUi(&window);
        ArmJogPad pad(ArmJogPad::buttonsFor(ui), w->jogHold(), &window);
        // Give hidden test windows an explicit platform target; widget.click() cannot model a held mouse.
        if (hiddenNative) for (auto* b : ArmJogPad::buttonsFor(ui)) b->winId();
        connect(&pad, &ArmJogPad::changed, w, &RobotWorker::checkManualJog);
        connect(&pad, &ArmJogPad::released, w, &RobotWorker::finishManualPress);
        connect(w, &RobotWorker::manualJogAvailable, &pad, &ArmJogPad::setAvailable);
        connect(w, &RobotWorker::manualJogIdle, &pad, &ArmJogPad::acknowledge);
        window.resize(850, 1050);
        window.show();
        QApplication::setActiveWindow(&window);
        QCoreApplication::processEvents();
        QVERIFY(!ui.urXPlus_btn->isEnabled());
        QMetaObject::invokeMethod(w, "connectRobot", Qt::QueuedConnection, Q_ARG(QString, QString("127.0.0.1")));
        QTRY_VERIFY_WITH_TIMEOUT(ui.urXPlus_btn->isEnabled(), 6000);
        QVERIFY(readFile(log).contains("SCRIPT_MATCH"));
        QVERIFY(!readFile(log).contains("VEL"));
        PressTrace trace;
        const auto mouse = [](QPushButton* b, bool down) {
            // Designer includes native child windows. Dispatch to the same HWND the OS would hit.
            QWidget* surface = b;
            while (!surface->windowHandle()) surface = surface->parentWidget();
            const auto pos = b->mapTo(surface, b->rect().center());
            if (down) QTest::mousePress(surface->windowHandle(), Qt::LeftButton, Qt::NoModifier, pos);
            else QTest::mouseRelease(surface->windowHandle(), Qt::LeftButton, Qt::NoModifier, pos);
        };
        const auto press = [&](QPushButton* b) { mouse(b, true); };
        const auto release = [&](QPushButton* b) { mouse(b, false); };
        ui.urXPlus_btn->click();
        QTest::qWait(75);
        QVERIFY(!readFile(log).contains("CMD 5"));
        QMetaObject::invokeMethod(w, "startDynamicPuncture", Qt::QueuedConnection);
        QTRY_VERIFY_WITH_TIMEOUT(!ui.urXPlus_btn->isEnabled(), 1000);
        QMetaObject::invokeMethod(w, "stopAll", Qt::QueuedConnection);
        QTRY_VERIFY_WITH_TIMEOUT(ui.urXPlus_btn->isEnabled(), 1000);
        for (int axis = 0; axis < 6; ++axis) {
            for (const int sign : {1, -1}) {
                const QString name = QString("ur%1%2%3_btn").arg(QString("XYZ").at(axis % 3))
                    .arg(axis < 3 ? "" : "Rotation", sign > 0 ? "Plus" : "Minus");
                auto* b = window.findChild<QPushButton*>(name);
                QVERIFY2(b && b->isEnabled() && b->isVisible(), qPrintable(name));
                const auto offset = readFile(log).size();
                const auto center = b->mapTo(&window, b->rect().center());
                auto* target = window.childAt(center);
                QVERIFY2(target == b && QApplication::activeWindow() == &window,
                    qPrintable(QString("Button %1 at %2,%3 (%4x%5); hit %6; active=%7")
                        .arg(name).arg(center.x()).arg(center.y()).arg(b->width()).arg(b->height())
                        .arg(target ? target->objectName() : "none").arg(QApplication::activeWindow() == &window)));
                press(b);
                QVERIFY2(pad.interlocked(), qPrintable(name + " " + trace.events.join("; ")));
                QTRY_VERIFY2_WITH_TIMEOUT(readFile(log).mid(offset).count("VEL ") >= 2,
                    readFile(log).mid(offset).constData(), 2000);
                if (axis == 0 && sign == 1) {
                    QMetaObject::invokeMethod(w, [w] {
                        w->startDynamicPuncture();
                        w->updateDynamicTarget(0, 0, 0, 0, 0, 0, 0);
                    }, Qt::BlockingQueuedConnection);
                }
                release(b);
                QTRY_VERIFY_WITH_TIMEOUT(!pad.interlocked() && b->isEnabled(), 1500);
                const auto lines = readFile(log).mid(offset);
                QVERIFY(lines.contains("STOP") && lines.lastIndexOf("STOP") > lines.lastIndexOf("VEL "));
                for (const auto& line : lines.split('\n')) {
                    if (!line.startsWith("VEL ")) continue;
                    const auto values = line.trimmed().split(' ');
                    QCOMPARE(values.size(), 7);
                    for (int i = 0; i < 6; ++i) {
                        bool ok = false;
                        const auto value = values[i+1].toDouble(&ok);
                        QVERIFY(ok);
                        QCOMPARE(value, i == axis ? sign * (axis < 3 ? 0.005 : 0.035) : 0.0);
                    }
                }
                qInfo("jog_direction=%s single_axis=1 release=stop", qPrintable(name));
            }
        }
        for (int fault = 0; fault < 8; ++fault) {
            const int before = readFile(log).count("VEL ");
            const int stops = readFile(log).count("STOP");
            auto* b = ui.urXPlus_btn;
            press(b);
            QTRY_VERIFY_WITH_TIMEOUT(readFile(log).count("VEL ") > before, 1500);
            if (fault == 0) {
                QEvent deactivate(QEvent::WindowDeactivate);
                QApplication::sendEvent(&window, &deactivate);
            } else if (fault == 1) {
                QThread::msleep(360); // Only the UI stalls. Worker and fake controller remain independent.
            } else if (fault == 2) {
                QMetaObject::invokeMethod(w, "stopAll", Qt::QueuedConnection);
            } else if (fault == 3) {
                ui.urFreedrive->hide();
            } else {
                const auto ext = fault == 4 ? ".unsafe" : fault == 5 ? ".freeze" : fault == 6 ? ".blip" : ".drop";
                QFile flag(dir.filePath(QString("motion") + ext));
                QVERIFY(flag.open(QIODevice::WriteOnly));
                flag.close(); // The script keeps executing even if RTDE stops delivering status.
            }
            QTRY_VERIFY_WITH_TIMEOUT(readFile(log).count("STOP") == stops + 1, 1500);
            const int atStop = readFile(log).count("VEL ");
            QTest::qWait(150);
            QCOMPARE(readFile(log).count("VEL "), atStop); // The mouse is still physically held.
            release(b);
            if (fault == 3) ui.urFreedrive->show();
            if (fault == 4 || fault == 5) {
                QVERIFY(!b->isEnabled());
                QVERIFY(QFile::remove(dir.filePath(fault == 4 ? "motion.unsafe" : "motion.freeze")));
            }
            if (fault != 7) QTRY_VERIFY_WITH_TIMEOUT(!pad.interlocked() && b->isEnabled(), 1500);
            else QVERIFY(!b->isEnabled());
            const char* const faults[] = {"deactivate", "ui-stall", "global-stop", "page-hidden",
                "protective-stop", "stale-status", "transient-protective-stop", "link-loss"};
            qInfo("jog_interruption=%s resumed_while_held=0", faults[fault]);
        }
        const auto traceLog = readFile(log);
        for (int oldMode = 1; oldMode <= 4; ++oldMode)
            QVERIFY(!traceLog.contains("CMD " + QByteArray::number(oldMode) + "\n"));
    }
};

QTEST_MAIN(ManualJogTest)
#include "ManualJogTest.moc"
