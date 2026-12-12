#include "ElectromagneticNavigationAudit.h"

#include "ElectromagneticNavigation.h"
#include "EmNavigationMath.h"
#include "EmTrackingFeed.h"
#include "OmniNav.h"
#include "SystemCRC.h"

#include <QApplication>
#include <QCheckBox>
#include <QDir>
#include <QElapsedTimer>
#include <QLabel>
#include <QTcpServer>
#include <QThread>
#include <QtEndian>
#include <vtkImageData.h>
#include <vtkNew.h>
#include <vtkPropCollection.h>

#include <cstdio>
#include <cstring>
#include <memory>
#include <optional>

namespace {
using EmNavigation::TrackingFeed;
using State = TrackingFeed::State;
const std::vector<Eigen::Vector3d> kDemoPoints{
    {0, 0, 0}, {28, 0, 0}, {0, 31, 0}, {0, 0, 34}};
const Eigen::Vector3d kOffset(43, 18, 42);

bool check(bool result, const char* label) {
    std::printf("em_%s=%d\n", label, result);
    return result;
}

template<class Condition> bool waitFor(Condition done, int timeout = 3200) {
    QElapsedTimer clock;
    clock.start();
    do {
        QApplication::processEvents(QEventLoop::AllEvents, 15);
        if (done()) return true;
        QThread::msleep(4);
    } while (clock.elapsed() < timeout);
    return false;
}

template<class T> void append(QByteArray& bytes, T value) {
    char data[sizeof(T)];
    qToLittleEndian<T>(value, data);
    bytes.append(data, static_cast<int>(sizeof(data)));
}

quint16 crc(const QByteArray& data) {
    return SystemCRC().calculateCRC16(data.constData(), data.size());
}

QByteArray textReply(QByteArray body) {
    const auto checksum = QByteArray::number(crc(body), 16).rightJustified(4, '0').toUpper();
    return body + checksum + '\r';
}

QByteArray binaryReply(quint32 frame, bool visible = true, quint16 systemStatus = 0) {
    QByteArray body = QByteArray::fromHex(visible ? "010101" : "010102");
    if (visible) {
        for (float value : {1.0f, 0.0f, 0.0f, 0.0f, 12.0f, -17.5f, 28.0f, 0.25f}) {
            quint32 bits;
            std::memcpy(&bits, &value, sizeof(bits));
            append<quint32>(body, bits);
        }
    }
    append<quint32>(body, 0x31);
    append<quint32>(body, frame);
    append<quint16>(body, systemStatus);
    QByteArray packet;
    append<quint16>(packet, 0xA5C4);
    append<quint16>(packet, body.size());
    append<quint16>(packet, crc(packet));
    packet += body;
    append<quint16>(packet, crc(body));
    return packet;
}

bool mathAndPacket() {
    using namespace EmNavigation;
    const Eigen::Vector3d tip(9.75, -3.25, 14), pivot(-29, 40, 8);
    std::vector<Eigen::Isometry3d> poses;
    for (int i = 0; i < 40; ++i) {
        Eigen::Isometry3d pose = Eigen::Isometry3d::Identity();
        pose.linear() = (Eigen::AngleAxisd(i * 0.11, Eigen::Vector3d::UnitX()) *
            Eigen::AngleAxisd(i * 0.079, Eigen::Vector3d::UnitY())).toRotationMatrix();
        pose.translation() = pivot - pose.linear() * tip;
        poses.push_back(pose);
    }
    const auto solved = fitPivot(poses);
    if (!solved || !solved->tipInProbe.isApprox(tip, 1e-11) || solved->rms > 1e-10 ||
        fitPivot(std::vector<Eigen::Isometry3d>(40, poses.front()))) return false;
    auto target = kDemoPoints;
    const Eigen::Matrix3d rotation = Eigen::AngleAxisd(0.67, Eigen::Vector3d(1, 2, 3).normalized()).toRotationMatrix();
    for (auto& point : target) point = (rotation * point + kOffset).eval();
    const auto rigid = fitRigid(kDemoPoints, target);
    if (!rigid || !rigid->targetFromSource.linear().isApprox(rotation, 1e-10) ||
        !rigid->targetFromSource.translation().isApprox(kOffset, 1e-10) || rigid->rms > 1e-10)
        return false;
    for (auto& point : target) point.x() *= -1;
    if (fitRigid(kDemoPoints, target)) return false;
    target = kDemoPoints;
    for (auto& point : target) point.z() = 0;
    if (fitRigid(target, target)) return false;

    Frame frame;
    QString error;
    if (!TrackingFeed::decodeFrame(binaryReply(998), frame, error) ||
        frame.size() != 1 || !frame[0].valid || frame[0].frame != 998 ||
        frame[0].trackerFromSensor.translation() != Eigen::Vector3d(12, -17.5, 28) ||
        frame[0].fit != 0.25 ||
        !TrackingFeed::decodeFrame(binaryReply(999, false), frame, error) || frame[0].valid) return false;
    auto corrupt = binaryReply(1000);
    corrupt[10] = static_cast<char>(corrupt.at(10) ^ 1);
    return !TrackingFeed::decodeFrame(corrupt, frame, error) &&
        !TrackingFeed::decodeFrame(binaryReply(1001).chopped(1), frame, error) &&
        !TrackingFeed::decodeFrame(binaryReply(1002, true, 0x0080), frame, error);
}

class Loopback final : public QObject {
public:
    QTcpServer server;
    QStringList commands;
    QByteArray revision = "D.001.007";
    bool withhold = false;
    bool validPose = true;
    quint32 sequence = 0;

    Loopback() {
        connect(&server, &QTcpServer::newConnection, this, [this] {
            auto* peer = server.nextPendingConnection();
            auto rx = std::make_shared<QByteArray>();
            connect(peer, &QTcpSocket::readyRead, this, [this, peer, rx] {
                *rx += peer->readAll();
                for (int end; (end = rx->indexOf('\r')) >= 0;) {
                    const QByteArray command = rx->left(end);
                    rx->remove(0, end + 1);
                    commands.append(QString::fromLatin1(command));
                    if (command == "BX 0001") {
                        if (withhold) continue;
                        const auto packet = binaryReply(++sequence, validPose);
                        peer->write(packet.left(5));
                        QTimer::singleShot(12, peer, [peer, packet] { peer->write(packet.mid(5)); });
                    } else {
                        QByteArray response = "OKAY";
                        if (command == "APIREV ") response = revision;
                        else if (command == "PHSR 02") response = "0101001";
                        else if (command == "PHSR 03") response = "0101011";
                        else if (command == "PHSR 04") response = "0101031";
                        peer->write(textReply(response));
                    }
                }
            });
        });
    }
};

bool network() {
    Loopback device;
    if (!device.server.listen(QHostAddress::LocalHost, 0)) return false;
    TrackingFeed feed;
    QString error;
    bool gotGood = false, gotMissing = false, foundSensor = false;
    QObject::connect(&feed, &TrackingFeed::fault, &feed, [&](const QString& text) { error = text; });
    QObject::connect(&feed, &TrackingFeed::sensorsChanged, &feed, [&](const QVector<int>& handles) {
        if (handles == QVector<int>{1}) foundSensor = true;
    });
    QObject::connect(&feed, &TrackingFeed::frameReceived, &feed, [&](const EmNavigation::Frame& frame) {
        if (frame.size() != 1) return;
        if (frame.front().valid) gotGood = true;
        else gotMissing = true;
    });
    const auto open = [&] { feed.connectTracker(QHostAddress::LocalHost, device.server.serverPort()); };
    device.revision = "G.001.007";
    open();
    if (!waitFor([&] { return !error.isEmpty(); }) || feed.state() != State::Offline ||
        device.commands != QStringList{"APIREV "}) return false;
    device.revision = "D.001.007";
    device.commands.clear();
    error.clear();
    open();
    if (!waitFor([&] { return feed.state() == State::Ready; }) ||
        device.commands != QStringList{"APIREV "}) return false;
    feed.start();
    if (!waitFor([&] { return gotGood; }) || !foundSensor || !error.isEmpty() ||
        device.commands.mid(1, 8) != QStringList{"INIT ", "PHSR 02", "PINIT 01", "PHSR 03",
            "PENA 01D", "PHSR 04", "TSTART ", "BX 0001"}) return false;
    device.validPose = false;
    if (!waitFor([&] { return gotMissing; })) return false;
    feed.stop();
    if (!waitFor([&] { return feed.state() == State::Ready; }) ||
        !device.commands.contains("TSTOP ")) return false;
    device.withhold = true;
    feed.start();
    if (!waitFor([&] { return feed.state() == State::Offline; }) || error.isEmpty()) return false;
    error.clear();
    open();
    if (!waitFor([&] { return feed.state() == State::Ready; })) return false;
    feed.stop(true);
    return feed.state() == State::Offline && error.isEmpty();
}

bool runDemo(ElectromagneticNavigation& page) {
    auto& ui = page.getUi();
    auto* panel = page.getCentralwidget();
    auto* source = panel->findChild<QComboBox*>("emSource");
    auto* show = panel->findChild<QCheckBox*>("emShowTip");
    auto* cal = panel->findChild<QLabel*>("emCalibrationFit");
    auto* fit = panel->findChild<QLabel*>("emRegistrationFit");
    const auto diagnostic = [&](const char* phase) {
        const auto* live = panel->findChild<QLabel*>("emLivePosition");
        const auto* pairs = panel->findChild<QLabel*>("emPairs");
        std::fprintf(stderr, "EM demo failed at %s: probe=%d reference=%d group=%d live=%s calibration=%s pairs=%s registration=%s\n",
            phase, ui.probe_sp_cbb->currentIndex(), ui.input_sp_cbb->currentIndex(),
            ui.output_sp_cbb->currentIndex(), live ? qPrintable(live->text()) : "",
            cal ? qPrintable(cal->text()) : "", pairs ? qPrintable(pairs->text()) : "",
            fit ? qPrintable(fit->text()) : "");
        return false;
    };
    if (!source || !show || !cal || !fit || ui.track_btn->isEnabled() || show->isEnabled() ||
        ui.start_sp_btn->isEnabled()) return diagnostic("initial state");
    source->setCurrentIndex(1);
    ui.connect_btn->click();
    if (ui.connect_btn->property("omniRole") != "active") return diagnostic("connection");
    ui.track_btn->click();
    if (!waitFor([&] { return ui.apply_cali_btn->isEnabled(); })) return diagnostic("start tracking");
    ui.apply_cali_btn->click();
    if (!waitFor([&] { return cal->text() == "Tip fit RMS: 0.00 mm"; }, 4900)) return diagnostic("calibration");
    ui.output_sp_cbb->setCurrentIndex(1);
    for (int i = 0; i < 4; ++i) {
        if (!waitFor([&] { return ui.start_sp_btn->isEnabled(); })) return diagnostic("capture");
        ui.start_sp_btn->click();
    }
    if (!ui.apply_regis_btn->isEnabled()) return diagnostic("apply registration");
    ui.apply_regis_btn->click();
    if (fit->text() != "Registration RMS: 0.00 mm" || !show->isEnabled()) return diagnostic("registration result");
    show->setChecked(true);
    return true;
}
}  // namespace

bool verifyElectromagneticNavigation() {
    if (!check(mathAndPacket(), "math_packet") || !check(network(), "tcp_workflow")) return false;
    ElectromagneticNavigation page;
    int targetIdentity = 2;
    auto targets = kDemoPoints;
    for (auto& p : targets) p += kOffset;
    page.setTargetSource([&](const QString& group) {
        return ElectromagneticNavigation::Targets{&targetIdentity, group, group.isEmpty() ?
                                                   decltype(targets){} : targets};
    });
    page.updateTargetGroups({"EM Demo"});
    bool marked = false, hidden = true, requestedHardware = false;
    Eigen::Vector3d latest = Eigen::Vector3d::Zero();
    QObject::connect(&page, &ElectromagneticNavigation::hardwareConnectionRequested,
                     &page, [&] { requestedHardware = true; });
    QObject::connect(&page, &ElectromagneticNavigation::tipMoved, &page,
        [&](double x, double y, double z, bool demo) { marked = demo; hidden = false; latest = {x, y, z}; });
    QObject::connect(&page, &ElectromagneticNavigation::tipHidden, &page, [&] { hidden = true; });
    page.resize(365, 850);
    page.setAttribute(Qt::WA_DontShowOnScreen);
    page.show();
    if (!check(runDemo(page) && waitFor([&] {
        return marked && !hidden && (latest - kOffset - Eigen::Vector3d(10, 12, 16)).norm() < 9.5;
    }) && !requestedHardware, "demo_workflow"))
        return false;
    const auto directory = qEnvironmentVariable("OMNINAV_UI_PREVIEW_DIR");
    if (!directory.isEmpty() && (!QDir().mkpath(directory) ||
        !page.getCentralwidget()->grab().save(QDir(directory).filePath("electromagnetic-demo.png"))))
        return false;
    targets[0].x() += 1;
    page.validateTargets();
    auto* show = page.getCentralwidget()->findChild<QCheckBox*>("emShowTip");
    if (!check(hidden && !show->isChecked() && !show->isEnabled(), "changed_target_hides_tip"))
        return false;
    page.getUi().track_btn->click();
    page.getUi().connect_btn->click();
    return check(!requestedHardware && page.getUi().connect_btn->property("omniRole") == "normal" &&
                 !page.getUi().start_sp_btn->isEnabled(), "demo_stop");
}

bool verifyElectromagneticScene(OmniNav& window) {
    const auto page = window.getModule<ElectromagneticNavigation>();
    const auto manager = window.getModule<DataManager>();
    const auto renderer = window.getRenderers()[1];
    if (!page || !manager || !renderer) return false;

    vtkNew<vtkImageData> image;
    image->SetDimensions(80, 74, 100);
    image->AllocateScalars(VTK_SHORT, 1);
    auto* voxels = static_cast<short*>(image->GetScalarPointer());
    for (int z = 0; z < 100; ++z) {
        for (int y = 0; y < 74; ++y) {
            for (int x = 0; x < 80; ++x) {
                const int dx = x - 45, dy = y - 37, dz = z - 49;
                *voxels++ = dx * dx + dy * dy + dz * dz < 34 * 34 ? 250 : -1000;
            }
        }
    }
    if (!manager->addWorkspaceImage(image, "Synthetic EM volume", "", "fixture", "IJK") ||
        !manager->activateWorkspaceImage(0)) return false;
    for (const auto& source : kDemoPoints) {
        const Eigen::Vector3d point = kOffset + source;
        double world[] = {point.x(), point.y(), point.z()};
        if (!manager->addLandmark(world, "EM Demo", "IJK")) return false;
    }
    auto* selector = window.findChild<QComboBox*>("modules_cbb");
    if (!selector || selector->findText("ElectromagneticNavigation") < 0) return false;
    selector->setCurrentText("ElectromagneticNavigation");
    if (page->getCentralwidget()->isHidden()) return false;
    const int initialActors = renderer->GetViewProps()->GetNumberOfItems();
    const auto directory = qEnvironmentVariable("OMNINAV_UI_PREVIEW_DIR");
    if (!directory.isEmpty()) {
        QString error;
        if (!QDir().mkpath(directory) ||
            !window.saveWorkspace(QDir(directory).filePath("electromagnetic-demo.omnw"), error)) {
            std::fprintf(stderr, "EM fixture workspace not saved: %s\n", qPrintable(error));
            return false;
        }
    }
    std::optional<Eigen::Vector3d> tip;
    QObject observation;
    QObject::connect(page.get(), &ElectromagneticNavigation::tipMoved, &observation,
        [&tip](double x, double y, double z, bool demo) {
            if (demo) tip.emplace(x, y, z);
        });
    if (!runDemo(*page) || renderer->GetViewProps()->GetNumberOfItems() != initialActors + 1 ||
        !manager->getTools().empty() || !manager->getOmniTransforms().empty()) return false;
    if (!waitFor([&] {
        return tip && (*tip - kOffset - Eigen::Vector3d(10, 12, 16)).norm() < 9.5;
    })) return false;
    if (!directory.isEmpty()) {
        // Keep the CT slices; hide the opaque 3D volume so the tip can be seen.
        manager->getUi().volume_cbox->setChecked(false);
        if (!waitFor([&] { return !manager->getImages()[0]->getActors()[1]->GetVisibility(); }))
            return false;
        window.getVtkRenderWindows()[1]->Render();
        QApplication::processEvents();
        if (!QDir().mkpath(directory) ||
            !window.grab().save(QDir(directory).filePath("electromagnetic-workbench.png"))) return false;
    }
    if (!manager->deleteLandmark(0)) return false;
    return check(renderer->GetViewProps()->GetNumberOfItems() == initialActors - 1 &&
                 !page->getCentralwidget()->findChild<QCheckBox*>("emShowTip")->isChecked(),
                 "scene_overlay_isolated");
}
