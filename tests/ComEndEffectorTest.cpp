#include "ComEndEffectorWidget.h"
#include "ComEndEffectorPort.h"
#include "ComEndEffectorWorkspace.h"
#include "ComFirmwareModel.h"

#include <QApplication>
#include <QCheckBox>
#include <QDebug>
#include <QDir>
#include <QComboBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMainWindow>
#include <QPushButton>
#include <QRawFont>
#include <QRegion>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QSpinBox>
#include <QSplitter>
#include <QStackedWidget>
#include <QScrollArea>
#include <QScrollBar>
#include <QProgressBar>
#include <QStyleOptionButton>
#include <QTabBar>
#include <QToolButton>
#include <QtTest>
#include <cstring>

namespace {
constexpr uint32_t token = 381;
constexpr uint32_t defaults[] = {150, 20, 10400, 3, 3000, 500};
template<class Matches>
int paintedPercent(QWidget& widget, Matches matches) {
    const auto image = widget.grab().toImage().convertToFormat(QImage::Format_RGB32);
    if (image.isNull()) return 0;
    const auto area = image.rect().adjusted(image.width()/12, image.height()/8,
                                            -image.width()/12, -image.height()/8);
    int matching = 0;
    for (int y = area.top(); y <= area.bottom(); ++y) {
        const auto* pixels = reinterpret_cast<const QRgb*>(image.constScanLine(y));
        for (int x = area.left(); x <= area.right(); ++x) matching += matches(pixels[x]);
    }
    return matching * 100 / qMax(1, area.width() * area.height());
}
ComFrame frame(uint32_t op, uint32_t seq, uint32_t tick, uint32_t who = token,
               const uint32_t* plan = defaults) {
    ComFrame f{};
    ComWire_Set(&f, COM_W_OP, op);
    ComWire_Set(&f, COM_W_SEQ, seq);
    ComWire_Set(&f, COM_W_TOKEN, who);
    ComWire_Set(&f, COM_W_TICK, tick);
    if (op == COM_START) for (unsigned i = 0; i < 6; ++i) ComWire_Set(&f, 5 + i, plan[i]);
    if (op == COM_JOG) { ComWire_Set(&f, 5, plan[0]); ComWire_Set(&f, 6, plan[1]); }
    ComWire_Finish(&f);
    return f;
}

struct Link {
    uint32_t tick = 0, seq = 0;
    ComFrame send(const ComFrame& request) {
        ComModel_Push(request.bytes, sizeof(request.bytes));
        ComModel_Advance(40);
        ComFrame resp{};
        const auto len = ComModel_Read(resp.bytes, sizeof(resp.bytes));
        if (len != sizeof(resp.bytes) || ComWire_Crc(&resp) != ComWire_Get(&resp, COM_W_CRC)) {
            QTest::qFail("Missing or invalid firmware response", __FILE__, __LINE__);
        }
        tick = ComWire_Get(&resp, COM_W_TICK);
        return resp;
    }
    ComFrame send(uint32_t op, const uint32_t* plan = defaults) {
        return send(frame(op, ++seq, tick, token, plan));
    }
};

class ModelPort final : public ComEndEffectorPort {
public:
    QStringList names() const override { return {"COM42", "COM77"}; }
    QString description(const QString& name) const override {
        return name == "COM42" ? "Simulated STM32 adapter" : "Other serial device";
    }
    bool open(const QString& name) override {
        m_open = name == "COM42" || name == "COM77";
        wrongDevice = name == "COM77";
        return m_open;
    }
    bool isOpen() const override { return m_open; }
    bool write(const QByteArray& bytes) override {
        ++writes;
        ComFrame request{};
        std::memcpy(request.bytes, bytes.constData(), sizeof(request.bytes));
        const auto op = ComWire_Get(&request, COM_W_OP);
        sessionToken = ComWire_Get(&request, COM_W_TOKEN);
        ops.append(op);
        if (op == failOp) {
            emit failed("Simulated port removal");
            return false;
        }
        if (stalled || wrongDevice || op == discardOp) return true;
        ComModel_Push(reinterpret_cast<const uint8_t*>(bytes.constData()), bytes.size());
        ComModel_Advance(40);
        ComFrame f{};
        const int count = static_cast<int>(ComModel_Read(f.bytes, sizeof(f.bytes)));
        if (legacy && op == COM_CAPS) {
            ComWire_Set(&f, COM_W_RESULT, COM_BAD_REQUEST);  // v2's normal reply to an unknown opcode.
            ComWire_Finish(&f);
        }
        if (op == inconsistentOp) {
            ComWire_Set(&f, COM_W_STATUS, 1);
            ComWire_Set(&f, COM_W_STAGE, 2);
            ComWire_Set(&f, COM_W_AXIS, 1);
            ComWire_Finish(&f);
        }
        const QByteArray data(reinterpret_cast<const char*>(f.bytes), count);
        if (op == holdOp) { held = data; return true; }
        QTimer::singleShot(delayReplies ? 120 : 0, this, [this, data] {
            if (m_open) {
                emit received(data.left(13));
                emit received(data.mid(13));
            }
        });
        return true;
    }
    void close() override { m_open = false; }
    QString error() const override { return "test link"; }
    bool stalled = false, delayReplies = false, legacy = false;
    uint32_t failOp = 0, inconsistentOp = 0, holdOp = 0, discardOp = 0;
    QByteArray held;
    QVector<uint32_t> ops;
    void deliver() { const auto packet = held; held.clear(); emit received(packet); }
    int writes = 0;
    uint32_t sessionToken = 0;
private:
    bool m_open = false, wrongDevice = false;
};

// Only the host shell is a fixture. The two pages, navigation guard and COM controller are real.
struct SidebarHost final : QMainWindow {
    QSplitter* const rows = new QSplitter(Qt::Vertical);
    QSplitter* const columns = new QSplitter(Qt::Horizontal);
    QStackedWidget* const sidebar = new QStackedWidget;
    QComboBox* const modules = new QComboBox;
    QPushButton* const save = new QPushButton("Save");
    const QList<QWidget*> actions{new QPushButton("File"), new QPushButton("Folder"), save, new QPushButton("Settings")};
    QWidget* const arm = new QWidget;
    QPushButton* const armMove = new QPushButton("Move", arm);
    ModelPort* const port = new ModelPort;
    ComEndEffectorWorkspace* const pages = new ComEndEffectorWorkspace(arm, sidebar, port);
    ComEndEffectorWidget* const bench = pages->bench();
    ComEndEffectorHostGuard guard{pages, this, modules, actions, columns, rows};
    QCheckBox* const confirm = bench->findChild<QCheckBox*>("comConfirm");
    QPushButton* const start = bench->findChild<QPushButton*>("comStart");
    QPushButton* const cancel = bench->findChild<QPushButton*>("comCancel");
    QPushButton* const ack = bench->findChild<QPushButton*>("comAcknowledgeStop");
    QLabel* const status = bench->findChild<QLabel*>("comStatus");

    SidebarHost() {
        setAttribute(Qt::WA_DontShowOnScreen);
        setStyleSheet("background-color:rgb(77,77,115); font:700 9pt 'Microsoft YaHei UI'; color:white; border:none;");
        auto* menu = new QWidget;
        auto* bar = new QHBoxLayout(menu);
        for (auto* action : actions) bar->addWidget(action);
        bar->addWidget(modules);
        modules->addItems({"PunctureRobot", "DataManager"});
        save->setEnabled(false);
        armMove->setEnabled(false);
        sidebar->addWidget(pages);
        sidebar->addWidget(new QWidget);
        columns->addWidget(sidebar);
        columns->addWidget(new QWidget);
        rows->addWidget(menu);
        rows->addWidget(columns);
        columns->setHandleWidth(0);
        rows->setHandleWidth(0);
        rows->setStretchFactor(1, 1);
        setCentralWidget(rows);
        connect(modules, &QComboBox::currentTextChanged, this, [this](const QString& module) {
            if (guard.allowModule(module)) sidebar->setCurrentIndex(module == "PunctureRobot" ? 0 : 1);
        });
        resize(1100, 630);
        show();
    }

    QString sizeSidebar(QSize size) {
        resize(width(), size.height());
        const auto sizes = columns->sizes();
        columns->setSizes({size.width(), sizes.at(0) + sizes.at(1) - size.width()});
        QCoreApplication::processEvents();
        QString info;
        QDebug(&info).nospace() << "requested sidebar=" << size.width() << ", actual=" << sidebar->width()
            << ", host=" << this->size() << ", splitter=" << columns->contentsRect()
            << ", panes before=" << sizes << ", after=" << columns->sizes()
            << ", sidebar min/hint=" << sidebar->minimumSize() << '/' << sidebar->minimumSizeHint()
            << ", pages min hint=" << pages->minimumSizeHint() << ", bench min hint=" << bench->minimumSizeHint();
        return info;
    }
};

class PageWindowProbe final : public QObject {
public:
    explicit PageWindowProbe(QWidget* host) : host(host) { qApp->installEventFilter(this); }
    QStringList shown;
private:
    bool eventFilter(QObject* object, QEvent* event) override {
        if (event->type() == QEvent::Show) {
            auto* w = qobject_cast<QWidget*>(object);
            if (w && w != host && w->isWindow() && w->windowType() != Qt::ToolTip) {
                shown << QString::fromLatin1(w->metaObject()->className());
                // Record even a transient window; don't let a modal regression hang QtTest.
                QTimer::singleShot(0, w, [w] { w->close(); });
            }
        }
        return false;
    }
    QWidget* const host;
};
}

class ComEndEffectorTest : public QObject {
    Q_OBJECT
public:
    static void initMain() {
        QCoreApplication::setAttribute(Qt::AA_EnableHighDpiScaling);
        QCoreApplication::setAttribute(Qt::AA_UseHighDpiPixmaps);
    }
private slots:
    void init() { ComModel_Reset(); }
    void fullDefaultSequence();
    void parserAndOwnership();
    void disconnectNeverResumes();
    void dialogStartCancel();
    void dialogDoesNotStartAfterCancelDuringClaim();
    void dialogRejectsWrongPortAndReportsLinkLoss();
    void firmwareIgnoresEcho();
    void ownerCancelHasPriority();
    void warningSurvivesSynchronousError();
    void inconsistentClaimCannotStart();
    void startRemainsUsableDuringPoll();
    void lateClaimCannotStart();
    void cancelDoesNotWaitForLostPoll();
    void withdrawnPreflightNeverClaims();
    void silentDisconnectInvalidatesReadout();
    void rejectsOlderProtocol();
    void embeddedPageNavigation();
    void observingAnotherRun();
    void hostWaitsForStop_data();
    void hostWaitsForStop();
    void sidebarBodyAndCopy();
    void responsiveLayout_data();
    void responsiveLayout();
    void manualPresentationGeometry_data();
    void manualPresentationGeometry();
    void previewStates();
    void jogLimits_data();
    void jogLimits();
    void jogRejectsMalformedOrUnowned();
    void jogLeaseAndCancellation();
    void jogButtons_data();
    void jogButtons();
    void releaseBeforeAck_data();
    void releaseBeforeAck();
    void connectionColorsAndLegacy();
    void jogInterruption_data();
    void jogInterruption();
    void switchingModesDisarms();
};

void ComEndEffectorTest::fullDefaultSequence() {
    Link l;
    const auto hello = l.send(COM_HELLO);
    QCOMPARE(ComWire_Get(&hello, COM_W_STATUS), uint32_t(0));
    const auto claim = l.send(COM_CLAIM);
    QCOMPARE(ComWire_Get(&claim, COM_W_OWNER), token);
    const auto start = l.send(COM_START);
    QCOMPARE(ComWire_Get(&start, COM_W_STAGE), uint32_t(1));
    ComFrame last{};
    for (unsigned n = 0; n < 3000; ++n) {
        ComModel_Advance(80);
        last = l.send(COM_KEEPALIVE);
        if (ComWire_Get(&last, COM_W_STATUS) != 1) break;
    }
    QCOMPARE(ComWire_Get(&last, COM_W_STATUS), uint32_t(2));
    QCOMPARE(ComWire_Get(&last, COM_W_CYCLE), uint32_t(3));
    QCOMPARE(ComWire_Get(&last, COM_W_SCREW), uint32_t(0));
    QCOMPARE(ComWire_Get(&last, COM_W_BELT), uint32_t(0));
    QCOMPARE(ComWire_Get(&last, COM_W_OWNER), uint32_t(0));
    const uint32_t expected[]{60000, 10400, 10400, 8000, 10400, 10400, 8000, 10400, 10400, 44000};
    const uint32_t axes[]{1, 2, 2, 1, 2, 2, 1, 2, 2, 1};
    const uint32_t dirs[]{0, 0, 1, 1, 0, 1, 1, 0, 1, 1};
    for (unsigned i = 0; i < 10; ++i) {
        QCOMPARE(ComModel_Segment(i, 0), expected[i]);
        QCOMPARE(ComModel_Segment(i, 1), axes[i]);
        QCOMPARE(ComModel_Segment(i, 2), dirs[i]);
    }
    ComModel_Advance(1000);
    QCOMPARE(ComModel_Segment(10, 0), uint32_t(0));
}

void ComEndEffectorTest::parserAndOwnership() {
    Link l;
    auto partial = frame(COM_START, 4, 0);
    ComModel_Push(partial.bytes, 23);
    auto hello = l.send(COM_HELLO);
    QCOMPARE(ComWire_Get(&hello, COM_W_OP), COM_WIRE_REPLY | COM_HELLO);
    QCOMPARE(ComWire_Get(&hello, COM_W_STATUS), uint32_t(0));
    auto noOwner = l.send(COM_START);
    QCOMPARE(ComWire_Get(&noOwner, COM_W_RESULT), uint32_t(COM_NOT_OWNER));
    auto failed = l.send(frame(COM_CLAIM, 3, l.tick - 400));
    QCOMPARE(ComWire_Get(&failed, COM_W_RESULT), uint32_t(COM_BAD_REQUEST));
    auto claim = l.send(COM_CLAIM);
    QCOMPARE(ComWire_Get(&claim, COM_W_OWNER), token);
    auto other = l.send(frame(COM_CANCEL, 123, l.tick, 777));
    QCOMPARE(ComWire_Get(&other, COM_W_RESULT), uint32_t(COM_NOT_OWNER));
    auto corrupt = frame(COM_START, l.seq + 1, l.tick);
    corrupt.bytes[18] ^= 1;
    ComModel_Push(corrupt.bytes, sizeof(corrupt.bytes));
    ComModel_Advance(40);
    ComFrame discard{};
    QCOMPARE(ComModel_Read(discard.bytes, sizeof(discard.bytes)), size_t(0));
    constexpr uint32_t invalid[] = {20, 20, 10400, 3, 3000, 500};
    auto rejected = l.send(COM_START, invalid);
    QCOMPARE(ComWire_Get(&rejected, COM_W_RESULT), uint32_t(COM_INVALID_PLAN));
    QCOMPARE(ComWire_Get(&rejected, COM_W_OWNER), uint32_t(0));
    const auto oldClaim = l.send(frame(COM_CLAIM, l.seq - 1, l.tick));
    QCOMPARE(ComWire_Get(&oldClaim, COM_W_RESULT), uint32_t(COM_SEQUENCE_ERROR));
    QCOMPARE(ComModel_Segment(0, 0), uint32_t(0));
}

void ComEndEffectorTest::disconnectNeverResumes() {
    Link l;
    l.send(COM_HELLO);
    l.send(COM_CLAIM);
    constexpr uint32_t plan[] = {5, 1, 800, 3, 0, 0};
    const auto start = frame(COM_START, ++l.seq, l.tick, token, plan);
    l.send(start);
    auto replay = l.send(start);
    QCOMPARE(ComWire_Get(&replay, COM_W_RESULT), uint32_t(COM_SEQUENCE_ERROR));
    ComModel_Advance(800);
    QVERIFY(ComModel_Segment(0, 0) > 0);
    const auto count = ComModel_Segment(0, 0);
    const auto handshake = l.send(frame(COM_HELLO, 1, 0, 412));
    QCOMPARE(ComWire_Get(&handshake, COM_W_STATUS), uint32_t(3));
    QCOMPARE(ComWire_Get(&handshake, COM_W_RESULT), uint32_t(COM_LEASE_EXPIRED));
    QCOMPARE(ComWire_Get(&handshake, COM_W_REFERENCE), uint32_t(0));
    ComModel_Advance(1200);
    QCOMPARE(ComModel_Segment(0, 0), count);
    QCOMPARE(ComModel_Segment(1, 0), uint32_t(0));
}

void ComEndEffectorTest::dialogStartCancel() {
    ComEndEffectorWidget d(nullptr, new ModelPort);
    d.findChild<QTabBar*>("comMode")->setCurrentIndex(1);
    d.setAttribute(Qt::WA_DontShowOnScreen);
    d.show();
    auto* ports = d.findChild<QComboBox*>("comPort");
    auto* connect = d.findChild<QPushButton*>("comConnect");
    auto* start = d.findChild<QPushButton*>("comStart");
    auto* cancel = d.findChild<QPushButton*>("comCancel");
    auto* confirm = d.findChild<QCheckBox*>("comConfirm");
    auto* screw = d.findChild<QSpinBox*>("screw_mm");
    QVERIFY(!connect->isEnabled() && !start->isEnabled());
    ports->setCurrentText("COM42");
    connect->click();
    QTRY_VERIFY(confirm->isEnabled());
    QVERIFY(!start->isEnabled());
    confirm->setChecked(true);
    screw->setValue(20);
    QVERIFY(!confirm->isChecked() && !start->isEnabled());
    screw->setValue(150);
    confirm->setChecked(true);
    QTRY_VERIFY(start->isEnabled());
    auto* progress = d.findChild<QLabel*>("comProgress");
    QCOMPARE(d.findChild<QLabel*>("comScrew")->text(), QString("--"));
    QCOMPARE(d.findChild<QLabel*>("comBelt")->text(), QString("--"));
    const auto screenshot = qEnvironmentVariable("OMNINAV_COM_TEST_SCREENSHOT");
    if (!screenshot.isEmpty()) QVERIFY(d.grab().save(screenshot));
    start->click();
    QTRY_VERIFY(d.findChild<QLabel*>("comStatus")->text().contains("Running"));
    QVERIFY(progress->isVisible() && progress->height() >= progress->fontMetrics().height());
    QVERIFY(!d.close());
    QVERIFY(cancel->isEnabled());
    cancel->click();
    QTRY_VERIFY(d.findChild<QLabel*>("comStatus")->text().contains("Cancelled"));
    QVERIFY(!confirm->isChecked() && !start->isEnabled());
    QVERIFY(d.close());
}

void ComEndEffectorTest::dialogDoesNotStartAfterCancelDuringClaim() {
    auto* port = new ModelPort;
    ComEndEffectorWidget d(nullptr, port);
    d.findChild<QTabBar*>("comMode")->setCurrentIndex(1);
    d.setAttribute(Qt::WA_DontShowOnScreen);
    d.show();
    d.findChild<QComboBox*>("comPort")->setCurrentText("COM42");
    d.findChild<QPushButton*>("comConnect")->click();
    auto* confirm = d.findChild<QCheckBox*>("comConfirm");
    auto* start = d.findChild<QPushButton*>("comStart");
    auto* cancel = d.findChild<QPushButton*>("comCancel");
    QTRY_VERIFY(confirm->isEnabled());
    confirm->setChecked(true);
    QTRY_VERIFY(start->isEnabled());
    port->holdOp = COM_CLAIM;
    start->click();
    QTRY_VERIFY(!port->held.isEmpty());
    QVERIFY(cancel->isEnabled());
    cancel->click();
    port->deliver();
    QTRY_VERIFY(confirm->isEnabled());
    ComModel_Advance(5000);
    QCOMPARE(ComModel_Segment(0, 0), uint32_t(0));
    QCOMPARE(port->ops.count(COM_START), 0);
    QCOMPARE(port->ops.count(COM_CANCEL), 1);
}

void ComEndEffectorTest::dialogRejectsWrongPortAndReportsLinkLoss() {
    auto* port = new ModelPort;
    ComEndEffectorWidget d(nullptr, port);
    d.findChild<QTabBar*>("comMode")->setCurrentIndex(1);
    d.setAttribute(Qt::WA_DontShowOnScreen);
    d.show();
    auto* ports = d.findChild<QComboBox*>("comPort");
    auto* connect = d.findChild<QPushButton*>("comConnect");
    auto* start = d.findChild<QPushButton*>("comStart");
    auto* confirm = d.findChild<QCheckBox*>("comConfirm");
    auto* status = d.findChild<QLabel*>("comStatus");
    ports->setCurrentText("COM77");
    connect->click();
    QTRY_VERIFY(status->text().contains("No compatible COM firmware"));
    QCOMPARE(port->writes, 1);
    QVERIFY(!start->isEnabled());
    ports->setCurrentText("COM42");
    connect->click();
    QTRY_VERIFY(confirm->isEnabled());
    confirm->setChecked(true);
    QTRY_VERIFY(start->isEnabled());
    start->click();
    QTRY_VERIFY(status->text().contains("Running"));
    port->stalled = true;
    QTRY_VERIFY(status->text().contains("Motion not confirmed stopped"));
    QVERIFY(!port->isOpen() && !start->isEnabled());
    const int writes = port->writes;
    QTest::qWait(180);
    QCOMPARE(port->writes, writes);
}

void ComEndEffectorTest::firmwareIgnoresEcho() {
    Link l;
    const auto hello = l.send(COM_HELLO);
    ComModel_Push(hello.bytes, sizeof(hello.bytes));
    ComModel_Advance(50);
    ComFrame any{};
    QCOMPARE(ComModel_Read(any.bytes, sizeof(any.bytes)), size_t(0));
}

void ComEndEffectorTest::ownerCancelHasPriority() {
    Link l;
    l.send(COM_HELLO);
    l.send(COM_CLAIM);
    constexpr uint32_t plan[] = {5, 1, 800, 3, 0, 0};
    l.send(COM_START, plan);
    ComModel_Advance(310);
    ComModel_BlockTx(1);
    auto status = frame(COM_STATUS, 47, 0, token + 1);
    ComModel_Push(status.bytes, sizeof(status.bytes));
    ComModel_Advance(20);
    auto cancel = frame(COM_CANCEL, ++l.seq, l.tick);
    ComModel_Push(cancel.bytes, sizeof(cancel.bytes));
    ComModel_Advance(22);
    const auto pulses = ComModel_Segment(0, 0);
    QVERIFY(pulses != 0);
    ComModel_Advance(70);
    QCOMPARE(ComModel_Segment(0, 0), pulses);
    ComModel_BlockTx(0);
    ComModel_Advance(50);
    ComFrame ack{};
    QCOMPARE(ComModel_Read(ack.bytes, sizeof(ack.bytes)), sizeof(ack.bytes));
    QCOMPARE(ComWire_Get(&ack, COM_W_OP), COM_WIRE_REPLY | COM_STATUS);
    QCOMPARE(ComModel_Read(ack.bytes, sizeof(ack.bytes)), sizeof(ack.bytes));
    QCOMPARE(ComWire_Get(&ack, COM_W_OP), COM_WIRE_REPLY | COM_CANCEL);
    QCOMPARE(ComWire_Get(&ack, COM_W_STATUS), uint32_t(3));
    QCOMPARE(ComWire_Get(&ack, COM_W_RESULT), uint32_t(COM_OK));
}

static void connectModel(ComEndEffectorWidget& d, bool manual = false) {
    d.findChild<QTabBar*>("comMode")->setCurrentIndex(manual ? 0 : 1);
    auto* combo = d.findChild<QComboBox*>("comPort");
    const int index = combo->findData("COM42");
    QVERIFY(index >= 0);
    combo->setCurrentIndex(index);
    d.findChild<QPushButton*>("comConnect")->click();
    QTRY_VERIFY(d.findChild<QCheckBox*>("comConfirm")->isEnabled());
}

static void openModel(ComEndEffectorWidget& d) {
    d.setAttribute(Qt::WA_DontShowOnScreen);
    d.show();
    connectModel(d);
}

void ComEndEffectorTest::warningSurvivesSynchronousError() {
    auto* port = new ModelPort;
    ComEndEffectorWidget d(nullptr, port);
    openModel(d);
    port->failOp = COM_START;
    d.findChild<QCheckBox*>("comConfirm")->setChecked(true);
    d.findChild<QPushButton*>("comStart")->click();
    QTRY_VERIFY(!port->isOpen());
    QVERIFY(d.findChild<QLabel*>("comStatus")->text().contains("Motion not confirmed stopped"));
    QCOMPARE(port->ops.count(COM_START), 1);
}

void ComEndEffectorTest::inconsistentClaimCannotStart() {
    auto* port = new ModelPort;
    ComEndEffectorWidget d(nullptr, port);
    openModel(d);
    port->inconsistentOp = COM_CLAIM;
    d.findChild<QCheckBox*>("comConfirm")->setChecked(true);
    d.findChild<QPushButton*>("comStart")->click();
    QTest::qWait(150);
    QCOMPARE(port->ops.count(COM_START), 0);
    QVERIFY(!port->isOpen());
}

void ComEndEffectorTest::startRemainsUsableDuringPoll() {
    auto* port = new ModelPort;
    ComEndEffectorWidget d(nullptr, port);
    openModel(d);
    port->holdOp = COM_STATUS;
    d.findChild<QCheckBox*>("comConfirm")->setChecked(true);
    QTRY_VERIFY(!port->held.isEmpty());
    auto* start = d.findChild<QPushButton*>("comStart");
    QVERIFY(start->isEnabled());
    start->click();
    QCOMPARE(port->ops.count(COM_CLAIM), 0);
    port->holdOp = 0;
    port->deliver();
    QTRY_COMPARE(port->ops.count(COM_START), 1);
}

void ComEndEffectorTest::lateClaimCannotStart() {
    auto* port = new ModelPort;
    ComEndEffectorWidget d(nullptr, port);
    openModel(d);
    port->holdOp = COM_CLAIM;
    d.findChild<QCheckBox*>("comConfirm")->setChecked(true);
    d.findChild<QPushButton*>("comStart")->click();
    QTRY_VERIFY(!port->held.isEmpty());
    QTest::qSleep(450);  // Delay event dispatch without delivering the timeout first.
    port->deliver();
    QCOMPARE(port->ops.count(COM_START), 0);
    QVERIFY(!port->isOpen());
}

void ComEndEffectorTest::cancelDoesNotWaitForLostPoll() {
    auto* port = new ModelPort;
    ComEndEffectorWidget d(nullptr, port);
    openModel(d);
    port->discardOp = COM_KEEPALIVE;
    d.findChild<QCheckBox*>("comConfirm")->setChecked(true);
    d.findChild<QPushButton*>("comStart")->click();
    QTRY_VERIFY(port->ops.contains(COM_KEEPALIVE));
    d.findChild<QPushButton*>("comCancel")->click();
    QCOMPARE(port->ops.last(), uint32_t(COM_CANCEL));
    QTRY_VERIFY(d.findChild<QLabel*>("comStatus")->text().contains("Cancelled"));
    QVERIFY(port->isOpen());
    QCOMPARE(port->ops.count(COM_START), 1);
}

void ComEndEffectorTest::withdrawnPreflightNeverClaims() {
    auto* port = new ModelPort;
    ComEndEffectorWidget d(nullptr, port);
    openModel(d);
    port->holdOp = COM_STATUS;
    d.findChild<QCheckBox*>("comConfirm")->setChecked(true);
    d.findChild<QPushButton*>("comStart")->click();
    QTRY_VERIFY(!port->held.isEmpty());
    d.findChild<QPushButton*>("comCancel")->click();
    port->deliver();
    QCOMPARE(port->ops.count(COM_CLAIM), 0);
    QCOMPARE(port->ops.count(COM_START), 0);
    QVERIFY(!d.findChild<QCheckBox*>("comConfirm")->isChecked());
}

void ComEndEffectorTest::silentDisconnectInvalidatesReadout() {
    auto* port = new ModelPort;
    ComEndEffectorWidget d(nullptr, port);
    openModel(d);
    d.findChild<QCheckBox*>("comConfirm")->setChecked(true);
    port->close();
    QTRY_VERIFY(!d.findChild<QCheckBox*>("comConfirm")->isEnabled());
    QVERIFY(!d.findChild<QPushButton*>("comStart")->isEnabled());
    QCOMPARE(d.findChild<QLabel*>("comAxis")->text(), QString("--"));
}

void ComEndEffectorTest::rejectsOlderProtocol() {
    auto old = frame(COM_HELLO, 1, 0);
    old.bytes[3] = '1';
    ComWire_Set(&old, COM_W_CRC, ComWire_Crc(&old));
    ComModel_Push(old.bytes, sizeof(old.bytes));
    ComModel_Advance(50);
    ComFrame any{};
    QCOMPARE(ComModel_Read(any.bytes, sizeof(any.bytes)), size_t(0));
    QCOMPARE(ComModel_Segment(0, 0), uint32_t(0));
}

void ComEndEffectorTest::embeddedPageNavigation() {
    SidebarHost h;
    PageWindowProbe windows(&h);
    QCOMPARE(h.pages->count(), 2);
    QCOMPARE(h.pages->currentWidget(), h.arm);
    QVERIFY(!h.bench->isVisible() && !h.armMove->isEnabled());
    auto* tabs = h.pages->tabBar();
    const auto clickTab = [tabs](int index) {
        QTest::mouseClick(tabs, Qt::LeftButton, Qt::NoModifier, tabs->tabRect(index).center());
    };
    clickTab(1);
    QCOMPARE(h.pages->currentWidget(), h.bench);
    QVERIFY(h.bench->isVisible() && !h.bench->isWindow() && h.bench->window() == &h);
    QCOMPARE(h.port->writes, 0);
    connectModel(*h.bench);
    h.confirm->setChecked(true);
    clickTab(0);
    QCOMPARE(h.pages->currentWidget(), h.arm);
    QVERIFY(!h.port->isOpen() && !h.confirm->isChecked());

    h.pages->setArmLinkBusy(true);
    QVERIFY(!h.pages->isTabEnabled(1));
    clickTab(1);
    h.pages->selectBench();
    QCOMPARE(h.pages->currentWidget(), h.arm);
    h.pages->setArmLinkBusy(false);
    h.pages->selectBench();
    QCOMPARE(h.pages->currentWidget(), h.bench);
    connectModel(*h.bench);
    h.modules->setCurrentText("DataManager");
    QCOMPARE(h.sidebar->currentIndex(), 1);
    QVERIFY(!h.port->isOpen() && !h.bench->isVisible());
    h.modules->setCurrentText("PunctureRobot");
    QCOMPARE(h.sidebar->currentWidget(), h.pages);
    QVERIFY(h.bench->isVisible() && !h.armMove->isEnabled() && !h.save->isEnabled());
    QCoreApplication::processEvents();
    for (auto op : h.port->ops) QVERIFY(op == COM_HELLO || op == COM_STATUS || op == COM_CAPS);
    QVERIFY2(windows.shown.isEmpty(), qPrintable(windows.shown.join(", ")));
}

void ComEndEffectorTest::observingAnotherRun() {
    SidebarHost h;
    h.pages->selectBench();
    connectModel(*h.bench);
    Link peer;
    const uint32_t peerToken = h.port->sessionToken == token ? token + 1 : token;
    const auto fromPeer = [&](uint32_t op) {
        return peer.send(frame(op, ++peer.seq, peer.tick, peerToken));
    };
    fromPeer(COM_HELLO);
    fromPeer(COM_CLAIM);
    fromPeer(COM_START);
    QTRY_VERIFY(h.pages->locked());
    QVERIFY(!h.cancel->isEnabled() && !h.start->isEnabled() && !h.close());
    QVERIFY(h.status->text().contains("Another session"));
    fromPeer(COM_CANCEL);
    QTRY_VERIFY(!h.pages->locked());
    for (auto op : h.port->ops) QVERIFY(op == COM_HELLO || op == COM_STATUS || op == COM_CAPS);
}

static void verifyHostPinned(SidebarHost& h) {
    QVERIFY(h.pages->locked() && !h.pages->isTabEnabled(0));
    QVERIFY(!h.modules->isEnabled());
    for (auto* action : h.actions) QVERIFY(!action->isEnabled());
    QVERIFY(!h.columns->isCollapsible(0) && !h.rows->isCollapsible(1));
    // Exercise the same selection handler even if navigation is requested by code, not a click.
    h.pages->setCurrentWidget(h.arm);
    h.modules->setCurrentText("DataManager");
    QCOMPARE(h.modules->currentText(), QString("PunctureRobot"));
    QCOMPARE(h.sidebar->currentWidget(), h.pages);
    QCOMPARE(h.pages->currentWidget(), h.bench);
    QVERIFY(!h.close());
    QVERIFY(h.isVisible() && h.bench->isVisible());
}

void ComEndEffectorTest::hostWaitsForStop_data() {
    QTest::addColumn<bool>("requestCancel");
    QTest::addColumn<bool>("loseLink");
    QTest::newRow("controller-stop-ack") << true << false;
    QTest::newRow("cable-removed-while-running") << false << true;
    QTest::newRow("stop-ack-lost-with-cable") << true << true;
}

void ComEndEffectorTest::hostWaitsForStop() {
    QFETCH(bool, requestCancel);
    QFETCH(bool, loseLink);
    SidebarHost h;
    PageWindowProbe windows(&h);
    const int priorMinimum = loseLink ? 320 : 140;
    h.sidebar->setMinimumWidth(priorMinimum);
    h.rows->setCollapsible(1, !loseLink);
    h.columns->setCollapsible(0, true);
    h.pages->selectBench();
    connectModel(*h.bench);
    auto* delay = h.bench->findChild<QSpinBox*>("delay_ms");
    QVERIFY(delay && h.confirm && h.start && h.cancel && h.ack && h.status);
    delay->setValue(0);
    h.confirm->setChecked(true);
    QVERIFY(h.start->isEnabled());
    QSignalSpy locks(h.pages, &ComEndEffectorWorkspace::navigationLockChanged);
    h.port->holdOp = COM_CLAIM;
    h.start->click();
    QVERIFY(h.pages->locked());
    QTRY_VERIFY(!h.port->held.isEmpty());
    QCOMPARE(h.port->ops.count(COM_START), 0);
    verifyHostPinned(h);
    h.port->holdOp = 0;
    h.port->deliver();
    QTRY_VERIFY(h.status->text().contains("Running"));
    ComModel_Advance(80);
    QVERIFY(ComModel_Segment(0, 0) > 0);
    verifyHostPinned(h);
    QVERIFY(h.cancel->isEnabled() && !h.ack->isVisible());
    const auto widths = h.columns->sizes(), heights = h.rows->sizes();
    h.columns->setSizes({0, h.columns->width()});
    h.rows->setSizes({h.rows->height(), 0});
    QVERIFY(h.columns->sizes().at(0) >= priorMinimum && h.rows->sizes().at(1) > 0);
    h.rows->setSizes(heights);
    h.columns->setSizes(widths);

    if (requestCancel) {
        h.port->holdOp = COM_CANCEL;
        h.cancel->click();
        QCOMPARE(h.port->ops.count(COM_CANCEL), 1);
        QVERIFY(!h.port->held.isEmpty());
        verifyHostPinned(h);  // Sending Cancel is not evidence that motion stopped.
    }
    if (loseLink) {
        const int writes = h.port->writes;
        emit h.port->failed("Simulated cable removal");
        QVERIFY(h.status->text().contains("Motion not confirmed stopped"));
        QVERIFY(!h.port->isOpen() && !h.start->isEnabled() && !h.cancel->isEnabled());
        if (requestCancel) h.port->deliver();  // A late packet from the dead session is not an acknowledgement.
        ComModel_Advance(COM_LEASE_MS + 80);
        verifyHostPinned(h);
        QVERIFY(h.ack->isVisible() && h.ack->isEnabled());
        for (const auto& change : locks) QVERIFY(change.at(0).toBool());
        h.ack->click();
        QVERIFY(!h.port->isOpen() && !h.confirm->isEnabled() && !h.ack->isVisible());
        QTest::qWait(180);  // Include a poll interval: the local declaration must not write or reconnect.
        QCOMPARE(h.port->writes, writes);
    } else {
        for (const auto& change : locks) QVERIFY(change.at(0).toBool());
        h.port->deliver();
        QTRY_VERIFY(h.status->text().contains("Cancelled") && !h.pages->locked());
        QVERIFY(h.port->isOpen());
    }
    QVERIFY(!h.pages->locked() && h.pages->isTabEnabled(0));
    QVERIFY(!locks.isEmpty() && !locks.last().at(0).toBool());
    QVERIFY(!h.confirm->isChecked() && !h.start->isEnabled());
    QCOMPARE(h.port->ops.count(COM_START), 1);
    QCOMPARE(h.port->ops.count(COM_CANCEL), requestCancel ? 1 : 0);
    QVERIFY(h.modules->isEnabled() && !h.armMove->isEnabled());
    for (auto* action : h.actions) QCOMPARE(action->isEnabled(), action != h.save);
    QCOMPARE(h.sidebar->minimumWidth(), priorMinimum);
    QVERIFY(h.columns->isCollapsible(0));
    QCOMPARE(h.rows->isCollapsible(1), !loseLink);
    h.modules->setCurrentText("DataManager");
    QCOMPARE(h.sidebar->currentIndex(), 1);
    QVERIFY(!h.port->isOpen() && h.close());
    QVERIFY2(windows.shown.isEmpty(), qPrintable(windows.shown.join(", ")));
}

void ComEndEffectorTest::sidebarBodyAndCopy() {
    SidebarHost h;
    h.pages->selectBench();
    QVERIFY(h.bench->isVisible());
    const auto checkIdle = [&] {
        auto* reference = h.bench->findChild<QLabel*>("comReference");
        auto* travel = h.bench->findChild<QLabel*>("comScrew");
        QVERIFY(reference && travel);
        // Check the shared feedback container, not just a child outside the scrolled viewport.
        auto* group = reference->parentWidget();
        while (group && !group->isAncestorOf(travel)) group = group->parentWidget();
        QVERIFY(group && h.bench->isAncestorOf(group) && !group->isVisibleTo(h.bench));
        for (auto name : {"comCycle", "comAxis", "comScrew", "comBelt"}) {
            auto* value = h.bench->findChild<QLabel*>(name);
            QVERIFY2(value, name);
            QCOMPARE(value->text().trimmed(), QString("--"));
        }
        const QRegularExpression separators("[^a-z0-9]+");
        for (auto* label : h.bench->findChildren<QLabel*>()) {
            if (!label->isVisible()) continue;
            const QString words = label->text().toCaseFolded().remove(separators);
            QVERIFY2(!words.contains("roboticsbench") && !words.contains("57600baud") &&
                !words.contains("8n1") && words != "comv2", qPrintable(label->text()));
        }
    };
    checkIdle();
    connectModel(*h.bench);
    checkIdle();
    // Compare the primary requested face after polish, not pixels or the OS's installed fallback font.
    const auto family = [](QWidget* w) {
        return w->font().family().section(',', 0, 0).trimmed().remove('"').remove('\'').toCaseFolded();
    };
    const auto legacy = family(h.armMove);
    const QFont legacyFont = h.armMove->font();
    const auto legacyFace = QRawFont::fromFont(legacyFont);
    QCOMPARE(legacy, QString("microsoft yahei ui"));
    QVERIFY2(legacyFace.isValid(), "The UI audit needs real font glyphs, not Qt's empty font fallback.");
    QVERIFY(legacyFont.pointSizeF() > 0 || legacyFont.pixelSize() > 0);
    for (auto name : {"comStatus", "comPort", "screw_mm", "comConfirm", "comStart"}) {
        auto* w = h.bench->findChild<QWidget*>(name);
        QVERIFY2(w, name);
        QVERIFY2(family(w) == legacy, qPrintable(w->objectName() + ": " + w->font().family()));
        const QFont font = w->font();
        const auto face = QRawFont::fromFont(font);
        QVERIFY2(face.isValid(), name);
        QCOMPARE(face.familyName(), legacyFace.familyName());
        const bool sameSize = legacyFont.pointSizeF() > 0 ? font.pointSizeF() == legacyFont.pointSizeF()
                                                          : font.pixelSize() == legacyFont.pixelSize();
        QVERIFY2(sameSize, qPrintable(QString("%1: %2 pt / %3 px; armMove: %4 pt / %5 px")
            .arg(w->objectName()).arg(font.pointSizeF()).arg(font.pixelSize())
            .arg(legacyFont.pointSizeF()).arg(legacyFont.pixelSize())));
    }
}

static QRect boundsIn(QWidget* w, QWidget* ancestor) {
    return QRect(w->mapTo(ancestor, QPoint()), w->size());
}

static QString geometryDetails(QWidget* w, QWidget* parent, QScrollArea* scroll) {
    QString info;
    {
        QDebug out(&info);
        out.noquote().nospace() << w->objectName() << " rect=" << boundsIn(w, parent)
            << " within " << parent->objectName() << ' ' << parent->rect();
        if (scroll) {
            auto* view = scroll->viewport();
            auto* x = scroll->horizontalScrollBar();
            auto* y = scroll->verticalScrollBar();
            out << ", rect in viewport=" << boundsIn(w, view) << ", viewport=" << view->rect()
                << ", scroll x=" << x->value() << '/' << x->maximum() << ", y=" << y->value() << '/' << y->maximum();
        }
    }
    return info;
}

static void verifyControlGeometry(QWidget* parent, const QList<QWidget*>& controls, QScrollArea* scroll = nullptr) {
    QList<QWidget*> checked;
    for (auto* w : controls) {
        QVERIFY(w);
        QVERIFY2(parent->isAncestorOf(w) && w->isVisible(), qPrintable(w->objectName()));
        const QRect r = boundsIn(w, parent);
        QVERIFY2(!r.isEmpty() && parent->rect().contains(r), qPrintable(geometryDetails(w, parent, scroll)));
        for (auto* other : checked) {
            QVERIFY2(!r.intersects(boundsIn(other, parent)), qPrintable(geometryDetails(w, parent, scroll) +
                " overlaps " + geometryDetails(other, parent, scroll)));
        }
        checked << w;
        if (scroll) {
            auto* view = scroll->viewport();
            auto* bar = scroll->verticalScrollBar();
            // Scroll as a user can. Qt 5's ensureWidgetVisible(spinBox) may only reveal the caret.
            bar->setValue(bar->value() + boundsIn(w, view).center().y() - view->rect().center().y());
            QVERIFY2(view->rect().contains(boundsIn(w, view)), qPrintable(geometryDetails(w, parent, scroll)));
        }
    }
}

void ComEndEffectorTest::responsiveLayout_data() {
    QTest::addColumn<QSize>("compact");
    QTest::newRow("270") << QSize(270, 560);
    QTest::newRow("305-breakpoint") << QSize(305, 530);
    QTest::newRow("320") << QSize(320, 560);
    QTest::newRow("440") << QSize(440, 560);
    QTest::newRow("480-short") << QSize(480, 450);
}

void ComEndEffectorTest::responsiveLayout() {
    QFETCH(QSize, compact);
    SidebarHost h;
    h.pages->selectBench();
    connectModel(*h.bench);
    auto* scroll = h.bench->findChild<QScrollArea*>("comScroll");
    QVERIFY(scroll && h.confirm && h.cancel && h.start && h.ack && h.status);
    QList<QWidget*> fields;
    for (auto name : {"screw_mm", "retract_mm", "belt_steps",
                      "cycles", "delay_ms", "pause_ms"}) fields << h.bench->findChild<QWidget*>(name);
    const auto fixedControls = [&](QWidget* required) {
        QList<QWidget*> fixed{h.status, scroll, required};
        for (auto name : {"comPort", "comRefresh", "comConnect", "comMode", "comScrewReverse",
                          "comScrewForward", "comBeltReverse", "comBeltForward"}) {
            auto* w = h.bench->findChild<QWidget*>(name);
            if (w->isVisible()) fixed << w;
        }
        for (auto* w : QList<QWidget*>{h.confirm, h.cancel, h.start, h.ack}) {
            if (w != required && w->isVisible()) fixed << w;
        }
        verifyControlGeometry(h.bench, fixed);
        QCOMPARE(scroll->horizontalScrollBar()->maximum(), 0);
    };
    const auto idleLayout = [&](QSize size) {
        const QString split = h.sizeSidebar(size);
        QVERIFY2(h.sidebar->width() == size.width() && h.columns->sizes().at(1) > 0, qPrintable(split));
        QVERIFY2(h.height() == size.height(), qPrintable(split));
        QVERIFY2(h.sidebar->rect().contains(boundsIn(h.bench, h.sidebar)), qPrintable(split));
        QVERIFY(h.start->isVisible() && h.cancel->isVisible());
        fixedControls(h.confirm);
        verifyControlGeometry(scroll->widget(), fields, scroll);
        for (auto* widget : fields) {
            auto* box = qobject_cast<QSpinBox*>(widget);
            auto* edit = box ? box->findChild<QLineEdit*>() : nullptr;
            QVERIFY(edit);
            const auto formatted = QString::number(box->maximum()) + box->suffix();
            const auto margins = edit->textMargins();
            const int inner = edit->contentsRect().width() - margins.left() - margins.right() - 4;
            QVERIFY2(edit->fontMetrics().horizontalAdvance(formatted) <= inner,
                qPrintable(QString("%1: %2 does not fit %3 px").arg(box->objectName(), formatted).arg(inner)));
        }
        const auto stopRect = boundsIn(h.cancel, h.bench);
        auto* mode = h.bench->findChild<QTabBar*>("comMode");
        mode->setCurrentIndex(0);
        QCoreApplication::processEvents();
        fixedControls(h.confirm);
        QVERIFY(!h.start->isVisible());
        QCOMPARE(boundsIn(h.cancel, h.bench), stopRect);
        mode->setCurrentIndex(1);
        QCoreApplication::processEvents();
    };
    const QSize wide(820, 630);
    idleLayout(wide);
    idleLayout(compact);
    auto* delay = h.bench->findChild<QSpinBox*>("delay_ms");
    QVERIFY(delay && delay->isEnabled());
    auto* view = scroll->viewport();
    auto* bar = scroll->verticalScrollBar();
    QApplication::setActiveWindow(&h);
    h.confirm->setFocus(Qt::OtherFocusReason);
    QVERIFY(h.confirm->hasFocus());
    // If the range permits, leave just the lower edge clipped while the caret is still visible.
    bar->setValue(bar->value() + boundsIn(delay, view).bottom() - view->rect().bottom() - 1);
    delay->setFocus(Qt::TabFocusReason);
    QVERIFY(delay->hasFocus());
    // No corrective scroll here: focus itself must bring the whole input into view.
    QTRY_VERIFY2_WITH_TIMEOUT(view->rect().contains(boundsIn(delay, view)),
        qPrintable(geometryDetails(delay, scroll->widget(), scroll)), 750);
    auto* screw = h.bench->findChild<QSpinBox*>("screw_mm");
    QVERIFY(screw);
    screw->setValue(10);
    QVERIFY(h.bench->findChild<QLabel*>("comPreview")->text().contains("Invalid plan"));
    QVERIFY(!h.confirm->isChecked() && !h.start->isEnabled());
    QVERIFY(!h.confirm->isEnabled() && !h.bench->findChild<QPushButton*>("comBeltForward")->isEnabled());
    screw->setValue(150);
    h.confirm->setChecked(true);
    QVERIFY(h.start->isEnabled());
    h.start->click();
    QTRY_VERIFY(h.status->text().contains("Running"));
    QCoreApplication::processEvents();
    QVERIFY(h.cancel->isEnabled());
    fixedControls(h.cancel);
    QList<QWidget*> readouts;
    for (auto name : {"comScrew", "comBelt", "comProgress", "comReference"})
        readouts << h.bench->findChild<QLabel*>(name);
    verifyControlGeometry(scroll->widget(), readouts, scroll);
    emit h.port->failed("Simulated cable removal");
    QCoreApplication::processEvents();
    QVERIFY(h.status->text().contains("Motion not confirmed stopped") && h.ack->isEnabled());
    fixedControls(h.ack);
    h.ack->click();
    idleLayout(wide);
}

void ComEndEffectorTest::previewStates() {
    const auto path = qEnvironmentVariable("OMNINAV_UI_PREVIEW_DIR");
    if (path.isEmpty()) QSKIP("Optional native preview output not requested");
    QDir dir(path);
    auto* port = new ModelPort;
    ComEndEffectorWidget d(nullptr, port);
    openModel(d);
    d.findChild<QSpinBox*>("cycles")->setValue(1);
    d.findChild<QSpinBox*>("screw_mm")->setValue(5);
    d.findChild<QSpinBox*>("retract_mm")->setValue(1);
    d.findChild<QSpinBox*>("belt_steps")->setValue(800);
    d.findChild<QSpinBox*>("delay_ms")->setValue(0);
    d.findChild<QCheckBox*>("comConfirm")->setChecked(true);
    d.findChild<QPushButton*>("comStart")->click();
    QTRY_VERIFY(port->ops.contains(COM_START));
    ComModel_Advance(220);
    QTRY_VERIFY(d.findChild<QLabel*>("comScrew")->text() != "--" &&
                d.findChild<QLabel*>("comScrew")->text() != "0.00 mm");
    QCoreApplication::processEvents();
    QVERIFY(d.grab().save(dir.filePath("com-running.png")));
    d.resize(480, 450);
    QCoreApplication::processEvents();
    QVERIFY(d.grab().save(dir.filePath("com-compact.png")));
    emit port->failed("Simulated cable removal.");
    QVERIFY(d.findChild<QLabel*>("comStatus")->text().contains("Motion not confirmed stopped"));
    d.resize(820, 650);
    QCoreApplication::processEvents();
    QVERIFY(d.grab().save(dir.filePath("com-link-loss.png")));
}

void ComEndEffectorTest::jogLimits_data() {
    QTest::addColumn<uint>("axis");
    QTest::addColumn<uint>("direction");
    QTest::newRow("screw-forward") << 1U << 1U;
    QTest::newRow("screw-reverse") << 1U << 2U;
    QTest::newRow("belt-forward") << 2U << 1U;
    QTest::newRow("belt-reverse") << 2U << 2U;
}

void ComEndEffectorTest::jogLimits() {
    QFETCH(uint, axis); QFETCH(uint, direction);
    const uint32_t target[]{axis, direction};
    Link l;
    const auto caps = l.send(COM_CAPS);
    QCOMPARE(ComWire_Get(&caps, COM_W_RESULT), COM_CAPS_JOG_V3);
    l.send(COM_CLAIM);
    auto jogging = l.send(COM_JOG, target);
    QCOMPARE(ComWire_Get(&jogging, COM_W_STATUS), uint(COM_JOGGING));
    QCOMPARE(ComWire_Get(&jogging, COM_W_STAGE), ComWire_JogStage(axis, direction));
    QCOMPARE(ComModel_Segment(0, 1), axis);
    QCOMPARE(ComModel_Segment(0, 2), uint(direction == COM_REVERSE));
    for (int i = 0; i < 45; ++i) jogging = l.send(COM_KEEPALIVE);
    const auto cap = axis == 1 ? COM_JOG_SCREW_STEPS : COM_JOG_BELT_STEPS;
    QCOMPARE(ComModel_Segment(0, 0), uint(cap));
    QCOMPARE(ComModel_Segment(1, 1), 0U);
    QCOMPARE(ComWire_Get(&jogging, COM_W_STATUS), uint(COM_JOG_COMPLETE));
    QCOMPARE(ComWire_Get(&jogging, COM_W_OWNER), 0U);
    QCOMPARE(ComWire_Get(&jogging, COM_W_REFERENCE), 0U);
    QCOMPARE(ComWire_Get(&jogging, COM_W_SCREW), 0U);
    QCOMPARE(ComWire_Get(&jogging, COM_W_BELT), 0U);
    l.send(COM_CLAIM);
    auto sequence = l.send(COM_START);
    QCOMPARE(ComWire_Get(&sequence, COM_W_STATUS), 1U);
    QCOMPARE(ComWire_Get(&sequence, COM_W_REFERENCE), 1U);
    l.send(COM_CANCEL);
}

void ComEndEffectorTest::jogRejectsMalformedOrUnowned() {
    Link l;
    l.send(COM_HELLO);
    const uint32_t target[]{2, 1};
    auto response = l.send(COM_JOG, target);
    QCOMPARE(ComWire_Get(&response, COM_W_RESULT), uint(COM_NOT_OWNER));
    l.send(COM_CLAIM);
    auto foreign = l.send(frame(COM_JOG, l.seq + 1, l.tick, token + 1, target));
    QCOMPARE(ComWire_Get(&foreign, COM_W_RESULT), uint(COM_NOT_OWNER));
    for (const std::array<uint32_t,2> invalid : {std::array<uint32_t,2>{0,1}, {3,1}, {1,0}, {2,3}}) {
        response = l.send(COM_JOG, invalid.data());
        QCOMPARE(ComWire_Get(&response, COM_W_RESULT), uint(COM_BAD_REQUEST));
    }
    auto extra = frame(COM_JOG, l.seq + 1, l.tick, token, target);
    ComWire_Set(&extra, 7U, 999U);
    ComWire_Finish(&extra);
    response = l.send(extra);
    QCOMPARE(ComWire_Get(&response, COM_W_RESULT), uint(COM_BAD_REQUEST));
    const auto stale = frame(COM_JOG, l.seq+1, l.tick, token, target);
    ComModel_Advance(COM_JOG_FRESH_MS+10);
    response = l.send(stale);
    QCOMPARE(ComWire_Get(&response, COM_W_RESULT), uint(COM_BAD_REQUEST));
    QCOMPARE(ComModel_Segment(0, 1), 0U);
    l.send(COM_CANCEL);
}

void ComEndEffectorTest::jogLeaseAndCancellation() {
    const uint32_t target[]{1, 2};
    for (bool cancel : {false,true}) {
        ComModel_Reset();
        Link l;
        l.send(COM_HELLO); l.send(COM_CLAIM);
        l.send(COM_JOG, target);
        auto duplicate = l.send(frame(COM_JOG, l.seq, l.tick, token, target));
        QCOMPARE(ComWire_Get(&duplicate, COM_W_RESULT), uint(COM_SEQUENCE_ERROR));
        auto conflict = l.send(COM_START);
        QCOMPARE(ComWire_Get(&conflict, COM_W_RESULT), uint(COM_BUSY));
        if (cancel) {
            ComModel_BlockTx(1);
            auto keep = frame(COM_KEEPALIVE, ++l.seq, l.tick, token);
            ComModel_Push(keep.bytes, sizeof(keep.bytes));
            ComModel_Advance(32);
            auto stop = frame(COM_CANCEL, ++l.seq, 0, token);
            ComModel_Push(stop.bytes, sizeof(stop.bytes));
            ComModel_Advance(30);
        } else ComModel_Advance(COM_JOG_LEASE_MS + 30);
        const auto count = ComModel_Segment(0, 0);
        QVERIFY(count > 0 && count < COM_JOG_SCREW_STEPS);
        ComModel_Advance(1800);
        QCOMPARE(ComModel_Segment(0, 0), count);
        QCOMPARE(ComModel_Segment(1, 1), 0U);
        if (cancel) {
            ComModel_BlockTx(0); ComModel_Advance(75);
            uint8_t replies[2*COM_WIRE_BYTES];
            QCOMPARE(ComModel_Read(replies, sizeof(replies)), sizeof(replies));
        }
        auto terminal = l.send(COM_STATUS);
        QCOMPARE(ComWire_Get(&terminal, COM_W_STATUS), uint(COM_JOG_STOPPED));
        QCOMPARE(ComWire_Get(&terminal, COM_W_OWNER), 0U);
    }
}

static void prepareJogHost(SidebarHost& h) {
    h.pages->selectBench();
    for (auto name : {"comScrewReverse","comScrewForward","comBeltReverse","comBeltForward"})
        h.bench->findChild<QPushButton*>(name)->winId();
    QApplication::setActiveWindow(&h);
    connectModel(*h.bench, true);
}

static void physicalButton(QPushButton* b, bool down) {
    const auto center = b->rect().center();
    if (down) QTest::mousePress(b->windowHandle(), Qt::LeftButton, Qt::NoModifier, center);
    else QTest::mouseRelease(b->windowHandle(), Qt::LeftButton, Qt::NoModifier, center);
}

// A stretched QLabel can touch its neighbour while the two lines of text are far apart.
static QRect labelTextRect(QLabel* label) {
    const int m = label->margin();
    const QRect area = label->contentsRect().adjusted(m, m, -m, -m);
    int flags = QStyle::visualAlignment(label->layoutDirection(), label->alignment());
    if (label->wordWrap()) flags |= Qt::TextWordWrap;
    return label->fontMetrics().boundingRect(area, flags, label->text());
}

static bool labelTextFits(QLabel* label) {
    const QRect text = labelTextRect(label);
    // Fractional font bounds round outwards; a single logical pixel is not clipped copy.
    return !label->text().trimmed().isEmpty() && !text.isEmpty() &&
           label->contentsRect().adjusted(-1, -1, 1, 1).contains(text);
}

static bool fullyExposed(QWidget* w) {
    return w->isVisible() && !w->rect().isEmpty() && QRegion(w->rect()).subtracted(w->visibleRegion()).isEmpty();
}

static void revealReadout(SidebarHost& h, const QList<QWidget*>& widgets) {
    auto* scroll = h.bench->findChild<QScrollArea*>("comScroll");
    QVERIFY(scroll);
    QCoreApplication::sendPostedEvents(nullptr, QEvent::LayoutRequest);
    auto* view = scroll->viewport();
    QRect group;
    for (auto* w : widgets) {
        QVERIFY(w && w->isVisible());
        if (view->isAncestorOf(w)) group |= boundsIn(w, view);
    }
    // Reveal the whole group in one scroll position, not each label in a different view.
    if (!group.isEmpty() && !view->rect().contains(group)) {
        auto* bar = scroll->verticalScrollBar();
        bar->setValue(bar->value() + group.center().y() - view->rect().center().y());
    }
    verifyControlGeometry(h.bench, widgets);
    for (auto* w : widgets) {
        const auto details = geometryDetails(w, h.bench, view->isAncestorOf(w) ? scroll : nullptr);
        QVERIFY2(fullyExposed(w), qPrintable(details));
        if (auto* label = qobject_cast<QLabel*>(w)) QVERIFY2(labelTextFits(label), qPrintable(details));
    }
}

static void verifyJogButtonFit(QPushButton* b) {
    QVERIFY2(fullyExposed(b), qPrintable(b->objectName()));
    QStyleOptionButton opt;
    opt.initFrom(b);
    opt.state |= b->isDown() ? QStyle::State_Sunken : QStyle::State_Raised;
    opt.text = b->text();
    opt.icon = b->icon();
    opt.iconSize = b->iconSize();
    const QRect inside = b->style()->subElementRect(QStyle::SE_PushButtonContents, &opt, b);
    const QSize text = opt.fontMetrics.size(Qt::TextShowMnemonic | Qt::TextSingleLine, opt.text);
    const auto mode = !b->isEnabled() ? QIcon::Disabled : b->hasFocus() ? QIcon::Active : QIcon::Normal;
    const QSize icon = opt.icon.actualSize(b->window()->windowHandle(), opt.iconSize, mode);
    QVERIFY2(!opt.text.trimmed().isEmpty() && !icon.isEmpty(), qPrintable(b->objectName()));
    // QPushButton reserves four logical pixels between its icon and its text in Qt 5.
    const QSize needed(icon.width() + 4 + text.width(), qMax(icon.height(), text.height()));
    QVERIFY2(inside.width() >= needed.width() && inside.height() >= needed.height(),
        qPrintable(QString("%1: content %2x%3, text and icon need %4x%5 logical px")
            .arg(b->objectName()).arg(inside.width()).arg(inside.height()).arg(needed.width()).arg(needed.height())));
}

void ComEndEffectorTest::manualPresentationGeometry_data() {
    QTest::addColumn<QSize>("pane");
    QTest::addColumn<bool>("screw");
    QTest::newRow("screw-narrow") << QSize(270, 540) << true;
    QTest::newRow("belt-narrow")  << QSize(270, 540) << false;
    QTest::newRow("screw-tall")   << QSize(360, 720) << true;
    QTest::newRow("belt-tall")    << QSize(360, 720) << false;
}

void ComEndEffectorTest::manualPresentationGeometry() {
    QFETCH(QSize, pane);
    QFETCH(bool, screw);
    SidebarHost h;
    prepareJogHost(h);
    const QString split = h.sizeSidebar(pane);
    QVERIFY2(qAbs(h.sidebar->width() - pane.width()) <= 1 && h.columns->sizes().at(1) > 0 &&
             h.sidebar->rect().contains(boundsIn(h.bench, h.sidebar)) && h.rect().contains(boundsIn(h.bench, &h)),
             qPrintable(split));
    auto* heading = h.bench->findChild<QLabel*>("comFeedbackTitle");
    auto* value = h.bench->findChild<QLabel*>(screw ? "comScrew" : "comBelt");
    auto* other = h.bench->findChild<QLabel*>(screw ? "comBelt" : "comScrew");
    auto* progress = h.bench->findChild<QLabel*>("comProgress");
    auto* cue = h.bench->findChild<QLabel*>("comJogCue");
    auto* scroll = h.bench->findChild<QScrollArea*>("comScroll");
    auto* button = h.bench->findChild<QPushButton*>(screw ? "comScrewForward" : "comBeltForward");
    QVERIFY(heading && value && other && progress && cue && scroll && button && h.cancel);
    const auto checkActions = [&] {
        QCoreApplication::sendPostedEvents(nullptr, QEvent::LayoutRequest);
        const QRect stop = boundsIn(h.cancel, h.bench);
        QList<QWidget*> controls{cue, h.cancel, h.status, scroll};
        QRect screwForward, beltForward;
        for (auto name : {"comScrewReverse", "comScrewForward", "comBeltReverse", "comBeltForward"}) {
            auto* jog = h.bench->findChild<QPushButton*>(name);
            QVERIFY2(jog, name);
            controls << jog;
            if (jog->objectName().endsWith("Forward")) {
                const QRect fwd = boundsIn(jog, h.bench);
                if (jog->objectName() == "comScrewForward") screwForward = fwd;
                else beltForward = fwd;
                QVERIFY2(qAbs(fwd.left() - stop.left()) <= 1 && qAbs(fwd.right() - stop.right()) <= 1,
                    qPrintable(QString("%1 edges [%2,%3], Stop [%4,%5] (logical px)")
                        .arg(name).arg(fwd.left()).arg(fwd.right()).arg(stop.left()).arg(stop.right())));
            }
            if (pane.width() == 270) verifyJogButtonFit(jog);
        }
        QVERIFY2(beltForward.top() - screwForward.bottom() - 1 >= 4,
                 "The adjacent axes need a visible gap between direction buttons");
        verifyControlGeometry(h.bench, controls);
        QVERIFY2(fullyExposed(cue) && fullyExposed(h.cancel), "Manual cue or Stop is clipped or covered");
        QVERIFY2(labelTextFits(cue), qPrintable(geometryDetails(cue, h.bench, nullptr)));
        const int dy = qAbs(cue->mapTo(h.bench, labelTextRect(cue).center()).y() - stop.center().y());
        QVERIFY2(dy <= qMax(1, cue->fontMetrics().height() / 2),
                 qPrintable(QString("Manual cue text is %1 logical px off the Stop centre").arg(dy)));
    };
    checkActions();
    const auto previewDir = qEnvironmentVariable("OMNINAV_UI_PREVIEW_DIR");
    if (screw && !previewDir.isEmpty()) {
        QVERIFY(!h.pages->locked() && !h.confirm->isChecked());
        QDir dir(previewDir);
        QVERIFY2(dir.mkpath("."), qPrintable(previewDir));
        const auto file = dir.filePath(pane.width() == 270 ? "com-manual-narrow.png" : "com-manual-tall.png");
        QVERIFY2(h.bench->grab().save(file), qPrintable(file));
    }
    h.confirm->setChecked(true);
    QVERIFY(button->isEnabled());
    checkActions();
    {
        physicalButton(button, true);
        const auto release = qScopeGuard([button] { physicalButton(button, false); });
        QTRY_VERIFY_WITH_TIMEOUT(h.port->ops.contains(COM_JOG) && value->isVisible() && h.cancel->isEnabled(), 1000);
        QVERIFY(button->isDown() && !other->isVisible());
        revealReadout(h, {heading, value, progress});
        checkActions();
        const auto checkGap = [&](QLabel* above, QLabel* below) {
            const int bottom = above->mapTo(h.bench, labelTextRect(above).bottomLeft()).y();
            const int top = below->mapTo(h.bench, labelTextRect(below).topLeft()).y();
            const int gap = top - bottom - 1;
            const int maxGap = 3 * qMax(above->fontMetrics().height(), below->fontMetrics().height()) / 2;
            QVERIFY2(gap >= 0 && gap <= maxGap, qPrintable(QString("%1 to %2: gap %3 logical px, allowed 0..%4")
                .arg(above->objectName(), below->objectName()).arg(gap).arg(maxGap)));
        };
        checkGap(heading, value);
        checkGap(value, progress);
    }
    QTRY_VERIFY_WITH_TIMEOUT(!h.pages->locked(), 1000);
    checkActions();
}

void ComEndEffectorTest::jogButtons_data() { jogLimits_data(); }

void ComEndEffectorTest::jogButtons() {
    QFETCH(uint, axis); QFETCH(uint, direction);
    SidebarHost h;
    prepareJogHost(h);
    const auto name = QString("com%1%2").arg(axis == 1 ? "Screw" : "Belt", direction == 1 ? "Forward" : "Reverse");
    auto* b = h.bench->findChild<QPushButton*>(name);
    QVERIFY(b && !b->isEnabled());
    const auto stop = boundsIn(h.cancel, h.bench);
    const auto path = axis == COM_JOG_SCREW && direction == COM_FORWARD
        ? qEnvironmentVariable("OMNINAV_UI_PREVIEW_DIR") : QString();
    QPixmap preview;
    h.confirm->setChecked(true);
    b->click(); // Programmatic clicks and changing settings must never arm a jog.
    QVERIFY(!h.port->ops.contains(COM_JOG));
    physicalButton(b, true);
    auto release = qScopeGuard([b] { physicalButton(b, false); });
    QTRY_VERIFY_WITH_TIMEOUT(h.port->ops.contains(COM_JOG) && h.status->text().contains("Jogging"), 1000);
    QVERIFY(h.pages->locked() && h.cancel->isEnabled() && b->isDown());
    QCOMPARE(ComModel_Segment(0, 1), axis);
    QCOMPARE(ComModel_Segment(0, 2), uint(direction == COM_REVERSE));
    QCOMPARE(boundsIn(h.cancel, h.bench), stop);
    auto* link = h.bench->findChild<QPushButton*>("comConnect");
    QVERIFY(link->isVisible() && !link->isEnabled() && link->property("omniRole") == "active");
    if (axis == 1 && direction == COM_FORWARD) {
        // The larger white stop glyph can cover a particular sample at fractional DPI.
        const int red = paintedPercent(*h.cancel, [](QRgb p) { return qRed(p) > qGreen(p)+35 && qRed(p) > qBlue(p)+20; });
        QVERIFY2(red >= 60, qPrintable(QString("Only %1% of the Stop face is red").arg(red)));
        if (!path.isEmpty()) {
            auto* meter = h.bench->findChild<QProgressBar*>();
            QVERIFY(meter);
            // Only the optional preview waits for a real telemetry update; keep dispatching hold events.
            QTRY_VERIFY_WITH_TIMEOUT(meter->value() > 0 && meter->value() < meter->maximum(), 1000);
            revealReadout(h, {h.bench->findChild<QLabel*>("comFeedbackTitle"), h.bench->findChild<QLabel*>("comScrew"),
                              h.bench->findChild<QLabel*>("comProgress"), meter});
            if (QTest::currentTestFailed()) return;
            QVERIFY(b->isDown() && h.cancel->isEnabled());
            preview = h.bench->grab();
        }
    }
    release.dismiss();
    physicalButton(b, false);
    QTRY_VERIFY_WITH_TIMEOUT(!h.pages->locked() && h.port->ops.count(COM_CANCEL) == 1, 1000);
    QVERIFY(h.status->text().contains("Jog stopped"));
    auto* travel = h.bench->findChild<QLabel*>(axis == 1 ? "comScrew" : "comBelt");
    QVERIFY(travel->isVisible() && travel->text() != "--");
    if (direction == COM_REVERSE && ComModel_Segment(0, 0)) QVERIFY(travel->text().startsWith('-'));
    const auto stopped = ComModel_Segment(0, 0);
    ComModel_Advance(1000);
    QCOMPARE(ComModel_Segment(0, 0), stopped);
    QCOMPARE(h.port->ops.count(COM_JOG), 1);
    QCOMPARE(h.port->ops.count(COM_START), 0);
    QVERIFY(!h.confirm->isChecked() && !b->isEnabled());
    if (!path.isEmpty()) QVERIFY(!preview.isNull() && preview.save(QDir(path).filePath("com-manual-running.png")));
    qInfo("effector_jog=%s wire_axis=%u physical_reverse=%u no_sequence=1 stop_fixed=1", qPrintable(name),
        ComModel_Segment(0, 1), ComModel_Segment(0, 2));
}

void ComEndEffectorTest::releaseBeforeAck_data() {
    QTest::addColumn<uint>("heldOp");
    QTest::newRow("preflight") << uint(COM_STATUS);
    QTest::newRow("claim") << uint(COM_CLAIM);
    QTest::newRow("jog-reply") << uint(COM_JOG);
}

void ComEndEffectorTest::releaseBeforeAck() {
    QFETCH(uint, heldOp);
    SidebarHost h;
    prepareJogHost(h);
    auto* b = h.bench->findChild<QPushButton*>("comBeltReverse");
    h.port->holdOp = heldOp;
    h.confirm->setChecked(true);
    physicalButton(b,true);
    QTRY_VERIFY_WITH_TIMEOUT(!h.port->held.isEmpty(), 500);
    physicalButton(b,false);
    if (heldOp == COM_JOG) QCOMPARE(h.port->ops.count(COM_CANCEL), 1);
    h.port->deliver();
    QTRY_VERIFY_WITH_TIMEOUT(!h.pages->locked(), 1000);
    QCOMPARE(h.port->ops.count(COM_START), 0);
    QCOMPARE(h.port->ops.count(COM_JOG), int(heldOp == COM_JOG));
    QVERIFY(!h.confirm->isChecked());
}

void ComEndEffectorTest::connectionColorsAndLegacy() {
    SidebarHost h;
    h.pages->selectBench();
    auto* ports = h.bench->findChild<QComboBox*>("comPort");
    auto* link = h.bench->findChild<QPushButton*>("comConnect");
    auto* jog = h.bench->findChild<QPushButton*>("comScrewForward");
    auto* settings = h.bench->findChild<QToolButton*>("comSettings");
    auto* firstStop = h.bench->findChild<QSpinBox*>("screw_mm");
    QVERIFY(ports && link && jog && settings && firstStop);
    ports->setCurrentText("COM42");
    QCOMPARE(link->property("omniRole").toString(), QString("normal"));
    h.port->legacy = true;
    h.port->holdOp = COM_HELLO;
    link->click();
    QCOMPARE(link->property("omniRole").toString(), QString("pending"));
    const int amber = paintedPercent(*link, [](QRgb p) { return qRed(p)>175 && qGreen(p)>130 && qBlue(p)<100; });
    QVERIFY2(amber >= 60, qPrintable(QString("Only %1% of the checking face is amber").arg(amber)));
    QVERIFY(!h.confirm->isEnabled());
    h.port->deliver();
    QTRY_VERIFY(h.confirm->isEnabled());
    QCOMPARE(link->property("omniRole").toString(), QString("active"));
    const int green = paintedPercent(*link, [](QRgb p) { return qGreen(p)>qRed(p)+65 && qGreen(p)>qBlue(p)+45; });
    QVERIFY2(green >= 60, qPrintable(QString("Only %1% of the verified face is green").arg(green)));
    const auto stop = boundsIn(h.cancel, h.bench);
    settings->click();
    QVERIFY(!firstStop->isVisible());
    QCOMPARE(boundsIn(h.cancel, h.bench), stop);
    settings->click();
    QVERIFY(firstStop->isVisible());
    h.confirm->setChecked(true);
    QVERIFY(!jog->isEnabled() && h.start->isEnabled());
    jog->click();
    h.start->click();
    QTRY_VERIFY(h.status->text().contains("Running"));
    h.cancel->click();
    QTRY_VERIFY(!h.pages->locked());
    QCOMPARE(h.port->ops.count(COM_JOG), 0);
    link->click();
    QCOMPARE(link->property("omniRole").toString(), QString("normal"));
}

void ComEndEffectorTest::jogInterruption_data() {
    QTest::addColumn<int>("fault");
    QTest::newRow("window-deactivated") << 0;
    QTest::newRow("ui-stalled") << 1;
    QTest::newRow("serial-loss") << 2;
    QTest::newRow("finite-end-while-still-held") << 3;
    QTest::newRow("explicit-stop") << 4;
}

void ComEndEffectorTest::jogInterruption() {
    QFETCH(int, fault);
    SidebarHost h;
    prepareJogHost(h);
    auto* b = h.bench->findChild<QPushButton*>("comBeltForward");
    auto* mode = h.bench->findChild<QTabBar*>("comMode");
    h.confirm->setChecked(true);
    physicalButton(b, true);
    QTRY_VERIFY(h.status->text().contains("Jogging"));
    mode->setCurrentIndex(1);
    QCOMPARE(mode->currentIndex(), 0);
    QVERIFY(!h.start->isEnabled());
    if (fault == 0) {
        QEvent e(QEvent::WindowDeactivate);
        QApplication::sendEvent(&h, &e);
    } else if (fault == 1) {
        QThread::msleep(285);
        ComModel_Advance(COM_JOG_LEASE_MS + 20);
    } else if (fault == 2) {
        emit h.port->failed("Simulated cable removal");
        QVERIFY(h.pages->locked() && h.ack->isEnabled() && h.status->text().contains("Motion not confirmed stopped"));
        QCOMPARE(h.bench->findChild<QPushButton*>("comConnect")->property("omniRole").toString(), QString("normal"));
        ComModel_Advance(COM_JOG_LEASE_MS + 20);
    } else if (fault == 3) {
        for (int i = 0; i < 12 && h.pages->locked(); ++i) { ComModel_Advance(75); QTest::qWait(105); }
        QTRY_VERIFY(h.status->text().contains("Jog complete"));
        QCOMPARE(ComModel_Segment(0, 0), uint(COM_JOG_BELT_STEPS));
    } else h.cancel->click();
    if (fault != 2) QTRY_VERIFY(!h.pages->locked());
    const auto stopped = ComModel_Segment(0, 0);
    ComModel_Advance(750);
    QTest::qWait(145);
    QCOMPARE(ComModel_Segment(0, 0), stopped);
    QCOMPARE(h.port->ops.count(COM_JOG), 1);
    QCOMPARE(h.port->ops.count(COM_START), 0);
    physicalButton(b, false);
    if (fault == 2) {
        const int before = h.port->writes;
        h.ack->click();
        QCOMPARE(h.port->writes, before);
        QVERIFY(!h.port->isOpen());
    }
    QVERIFY(!h.confirm->isChecked() && !b->isEnabled());
}

void ComEndEffectorTest::switchingModesDisarms() {
    SidebarHost h;
    prepareJogHost(h);
    auto* mode = h.bench->findChild<QTabBar*>("comMode");
    auto* b = h.bench->findChild<QPushButton*>("comScrewForward");
    h.confirm->setChecked(true);
    QVERIFY(b->isEnabled() && !h.start->isEnabled());
    mode->setCurrentIndex(1);
    QVERIFY(!h.confirm->isChecked() && !h.start->isEnabled() && !b->isVisible());
    h.confirm->setChecked(true);
    QVERIFY(h.start->isEnabled() && !b->isEnabled());
    mode->setCurrentIndex(0);
    QVERIFY(!h.confirm->isChecked() && !b->isEnabled() && !h.start->isEnabled());
    for (auto op : h.port->ops) QVERIFY(op == COM_HELLO || op == COM_CAPS || op == COM_STATUS);
}

QTEST_MAIN(ComEndEffectorTest)
#include "ComEndEffectorTest.moc"
