#include "ElectromagneticNavigation.h"
#include "UiTheme.h"

#include <QCheckBox>
#include <QCoreApplication>
#include <QFile>
#include <QHostAddress>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLineEdit>
#include <QListView>
#include <QScrollArea>
#include <QScrollBar>
#include <QSignalBlocker>
#include <QVBoxLayout>
#include <array>
#include <cmath>
#include <utility>

namespace {
constexpr int kFreshMs = 400;

QString coordinates(const Eigen::Vector3d& xyz) {
    return QString("%1, %2, %3 mm").arg(xyz.x(), 0, 'f', 1)
        .arg(xyz.y(), 0, 'f', 1).arg(xyz.z(), 0, 'f', 1);
}
}  // namespace

ElectromagneticNavigation::ElectromagneticNavigation(QWidget* parent) : BaseModule(parent) {
    ui.setupUi(this);
    init();
}

void ElectromagneticNavigation::init() {
    setupForm();
    m_expiry.setSingleShot(true);
    connect(&m_expiry, &QTimer::timeout, this, [this] { loseFrame(tr("No fresh sensor pair")); });
    connect(&m_demoClock, &QTimer::timeout, this, &ElectromagneticNavigation::simulate);
    connect(&m_feed, &EmNavigation::TrackingFeed::stateChanged, this, [this] {
        if (state() == State::Ready || state() == State::Offline || state() == State::Stopping)
            resetMeasurements();
        if (state() == State::Ready) m_linkInfo->setText(tr("Aurora - Connected"));
        else if (state() == State::Tracking) m_linkInfo->setText(tr("Aurora - Tracking"));
        else if (state() == State::Offline) m_linkInfo->setText(tr("Disconnected"));
        updateControls();
    });
    connect(&m_feed, &EmNavigation::TrackingFeed::fault, m_linkInfo, &QLabel::setText);
    connect(&m_feed, &EmNavigation::TrackingFeed::sensorsChanged,
            this, &ElectromagneticNavigation::updateHandles);
    connect(&m_feed, &EmNavigation::TrackingFeed::frameReceived,
            this, &ElectromagneticNavigation::receiveFrame);
    connect(ui.connect_btn, &QPushButton::clicked, this, &ElectromagneticNavigation::connectClicked);
    connect(ui.track_btn, &QPushButton::clicked, this, &ElectromagneticNavigation::trackClicked);
    connect(ui.apply_cali_btn, &QPushButton::clicked, this, &ElectromagneticNavigation::calibrationClicked);
    connect(ui.start_sp_btn, &QPushButton::clicked, this, &ElectromagneticNavigation::capture);
    connect(ui.apply_regis_btn, &QPushButton::clicked, this, &ElectromagneticNavigation::registerPoints);
    connect(m_clear, &QPushButton::clicked, this, &ElectromagneticNavigation::resetPairs);
    connect(m_showTip, &QCheckBox::toggled, this, &ElectromagneticNavigation::showTip);
    connect(m_confirm6D, &QCheckBox::toggled, this, [this] { resetMeasurements(); updateControls(); });
    connect(m_source, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this] {
        m_linkInfo->setText(demo() ? tr("Offline simulation") : tr("Disconnected"));
        updateControls();
    });
    connect(ui.probe_sp_cbb, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int index) {
        const QSignalBlocker lock(ui.probe_cali_cbb);
        ui.probe_cali_cbb->setCurrentIndex(index);
        const QSignalBlocker confirm(m_confirm6D);
        m_confirm6D->setChecked(false);
        resetMeasurements();
        updateControls();
    });
    connect(ui.probe_cali_cbb, QOverload<int>::of(&QComboBox::currentIndexChanged),
            ui.probe_sp_cbb, &QComboBox::setCurrentIndex);
    connect(ui.input_sp_cbb, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this] {
        const QSignalBlocker confirm(m_confirm6D);
        m_confirm6D->setChecked(false);
        resetMeasurements();
        updateControls();
    });
    connect(ui.output_sp_cbb, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &ElectromagneticNavigation::resetPairs);
    updateHandles({});
    updateControls();
}

void ElectromagneticNavigation::setupForm() {
    setWindowTitle(tr("Electromagnetic Navigation"));
    const auto addStatus = [](QWidget* box, const QString& name, const QString& initial) {
        auto* label = new QLabel(initial, box);
        label->setObjectName(name);
        label->setWordWrap(true);
        label->setTextFormat(Qt::PlainText);
        UiTheme::caption(label);
        box->layout()->addWidget(label);
        return label;
    };
    m_source = new QComboBox(ui.init_box);
    m_source->setObjectName("emSource");
    m_source->setAccessibleName(tr("Tracking source"));
    m_source->addItems({tr("Aurora (TCP/IP)"), tr("Offline demo")});
    m_address = new QLineEdit(ui.init_box);
    m_address->setObjectName("emAddress");
    m_address->setAccessibleName(tr("Electromagnetic tracker IP"));
    m_address->setPlaceholderText(tr("Tracker IP address"));
    m_address->setMaxLength(15);
    QFile config(QCoreApplication::applicationDirPath() + "/ElectromagneticNavigation_config.json");
    if (config.open(QIODevice::ReadOnly)) {
        const auto options = QJsonDocument::fromJson(config.read(4096)).object();
        m_address->setText(options["Device_IP"].toString());
        const int port = options["Device_Port"].toInt(8765);
        if (port > 0 && port <= 65535) m_port = static_cast<quint16>(port);
    }
    ui.verticalLayout_3->insertWidget(0, m_source);
    ui.verticalLayout_3->insertWidget(1, m_address);
    m_linkInfo = addStatus(ui.init_box, "emConnectionStatus", tr("Disconnected"));

    ui.input_sp_lb->setText(tr("Reference:"));
    ui.output_sp_lb->setText(tr("CT points:"));
    ui.start_sp_btn->setText(tr("Capture point"));
    m_clear = new QPushButton(tr("Clear"), ui.groupBox_9);
    m_clear->setObjectName("emClearPoints");
    m_clear->setToolTip(tr("Clear captured pairs and registration"));
    ui.horizontalLayout_8->addWidget(m_clear);
    m_live = addStatus(ui.sp_box, "emLivePosition", tr("No tracking data"));
    m_pairs = addStatus(ui.sp_box, "emPairs", tr("No captured points"));
    ui.start_sp_btn->setToolTip(tr("Capture the probe tip for the next CT landmark, in Data Manager row order"));

    ui.groupBox->hide();
    ui.groupBox_4->hide();
    ui.groupBox_2->hide();
    ui.apply_regis_btn->setText(tr("Apply"));
    m_showTip = new QCheckBox(tr("Show tip in 3D"), ui.regis_box);
    m_showTip->setObjectName("emShowTip");
    ui.regis_box->layout()->addWidget(m_showTip);
    m_fitInfo = addStatus(ui.regis_box, "emRegistrationFit", tr("Not registered"));

    ui.groupBox_7->hide();
    ui.groupBox_3->hide();
    m_confirm6D = new QCheckBox(tr("6-DOF probe and reference"), ui.cali_box);
    m_confirm6D->setObjectName("emConfirmSixDof");
    m_confirm6D->setToolTip(tr("Confirm the two selected sensors are 6-DOF. A 5-DOF sensor can be viewed but not used for this workflow."));
    ui.verticalLayout_4->insertWidget(0, m_confirm6D);
    ui.apply_cali_btn->setText(tr("Calibrate tip"));
    m_calInfo = addStatus(ui.cali_box, "emCalibrationFit", tr("Not calibrated"));
    ui.apply_cali_btn->setToolTip(tr("Collect a pivot calibration from paired probe/reference samples"));

    UiTheme::controls(ui.centralwidget);
    UiTheme::field(m_address, UiTheme::Family::Form);
    for (auto* label : {ui.probe_sp_lb, ui.input_sp_lb, ui.output_sp_lb, ui.probe_cali_lb})
        UiTheme::caption(label);
    for (auto* combo : {m_source, ui.probe_sp_cbb, ui.input_sp_cbb, ui.output_sp_cbb, ui.probe_cali_cbb}) {
        UiTheme::field(combo);
        combo->setView(new QListView(combo));
    }

    // Use the optical form and its section styling; scroll only if the sidebar is too short.
    auto* scroll = new QScrollArea(ui.centralwidget);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll->setWidgetResizable(true);
    scroll->verticalScrollBar()->setStyleSheet(UiTheme::rails());
    if (auto* old = ui.centralwidget->layout()->replaceWidget(ui.module_widget, scroll)) delete old;
    scroll->setWidget(ui.module_widget);
}

bool ElectromagneticNavigation::demo() const { return m_source->currentIndex() == 1; }

ElectromagneticNavigation::State ElectromagneticNavigation::state() const {
    return demo() ? m_demoState : m_feed.state();
}

void ElectromagneticNavigation::connectClicked() {
    if (!demo()) {
        if (state() != State::Offline) { m_feed.stop(true); return; }
        const QHostAddress address(m_address->text().trimmed());
        if (address.protocol() != QAbstractSocket::IPv4Protocol ||
            address == QHostAddress::AnyIPv4 || address == QHostAddress::Broadcast || address.isMulticast()) {
            m_linkInfo->setText(tr("Enter the tracker IPv4 address."));
            return;
        }
        emit hardwareConnectionRequested();
        m_linkInfo->setText(tr("Checking Aurora identity..."));
        m_feed.connectTracker(address, m_port);
        return;
    }
    if (m_demoState == State::Offline) {
        m_demoState = State::Ready;
        m_linkInfo->setText(tr("Demo - Connected"));
    } else {
        m_demoClock.stop();
        m_demoState = State::Offline;
        updateHandles({});
        resetMeasurements();
        m_linkInfo->setText(tr("Offline simulation"));
    }
    updateControls();
}

void ElectromagneticNavigation::trackClicked() {
    if (!demo()) {
        if (state() == State::Ready) {
            m_linkInfo->setText(tr("Preparing wired sensors..."));
            m_feed.start();
        } else m_feed.stop();
        return;
    }
    if (state() == State::Ready) {
        m_demoState = State::Tracking;
        updateHandles({1, 2});
        ui.probe_sp_cbb->setCurrentIndex(1);
        ui.input_sp_cbb->setCurrentIndex(2);
        m_demoClock.start(40);
        m_linkInfo->setText(tr("Demo - Tracking"));
    } else if (state() == State::Tracking) {
        m_demoClock.stop();
        m_demoState = State::Ready;
        resetMeasurements();
        m_linkInfo->setText(tr("Demo - Connected"));
    }
    updateControls();
}

void ElectromagneticNavigation::updateControls() {
    const auto s = state();
    const bool offline = s == State::Offline;
    const bool tracking = s == State::Tracking;
    ui.connect_btn->setText(s == State::Connecting ? tr("Connecting") :
                            offline ? tr("Start Connection") : tr("Stop Connection"));
    ui.connect_btn->setEnabled(s != State::Stopping);
    UiTheme::connection(ui.connect_btn, offline ? UiTheme::Link::Offline :
                        s == State::Connecting ? UiTheme::Link::Checking : UiTheme::Link::Online);
    ui.track_btn->setText(s == State::Starting ? tr("Starting") :
                          s == State::Stopping ? tr("Stopping") :
                          tracking ? tr("Stop Tracking") : tr("Start Tracking"));
    ui.track_btn->setEnabled(tracking || s == State::Ready);
    UiTheme::button(ui.track_btn, tracking ? UiTheme::Role::Active : UiTheme::Role::Normal);
    m_source->setEnabled(offline);
    m_address->setVisible(!demo());
    m_address->setEnabled(offline);
    m_confirm6D->setVisible(!demo());
    m_confirm6D->setEnabled(tracking && !m_calibrating);
    const bool ready = fresh() && (demo() || m_confirm6D->isChecked());
    ui.apply_cali_btn->setText(m_calibrating ? tr("Cancel calibration") : tr("Calibrate tip"));
    ui.apply_cali_btn->setEnabled(m_calibrating || ready);
    ui.start_sp_btn->setEnabled(ready && m_pivot.has_value() && !m_calibrating &&
        m_targets.image && m_targets.points.size() >= 4 && m_samples.size() < m_targets.points.size() &&
        (!m_haveSample || m_sampleFrame != m_lastFrame));
    m_clear->setEnabled(!m_samples.empty());
    ui.apply_regis_btn->setEnabled(ready && !m_calibrating && m_samples.size() >= 4 &&
        m_samples.size() == m_targets.points.size());
    m_showTip->setEnabled(m_registration.has_value() && ready);
}

void ElectromagneticNavigation::updateHandles(const QVector<int>& handles) {
    const QSignalBlocker a(ui.probe_sp_cbb), b(ui.probe_cali_cbb), c(ui.input_sp_cbb);
    for (auto* combo : {ui.probe_sp_cbb, ui.probe_cali_cbb, ui.input_sp_cbb}) {
        combo->clear();
        combo->addItem(tr("Select sensor"), 0);
        for (int handle : handles) {
            QString name = tr("Sensor %1").arg(QString::number(handle, 16)
                .rightJustified(2, QLatin1Char('0')).toUpper());
            if (demo()) name = handle == 1 ? tr("Demo probe") : tr("Demo reference");
            combo->addItem(name, handle);
        }
    }
    const QSignalBlocker confirm(m_confirm6D);
    m_confirm6D->setChecked(false);
    resetMeasurements();
    updateControls();
}

void ElectromagneticNavigation::setTargetSource(std::function<Targets(const QString&)> targetSource) {
    m_targetSource = std::move(targetSource);
    resetPairs();
}

void ElectromagneticNavigation::updateTargetGroups(const QStringList& groups) {
    const QString selected = ui.output_sp_cbb->currentData().toString();
    const QSignalBlocker lock(ui.output_sp_cbb);
    ui.output_sp_cbb->clear();
    ui.output_sp_cbb->addItem(tr("Select CT point set"), QString());
    for (const QString& group : groups)
        if (!group.isEmpty()) ui.output_sp_cbb->addItem(group, group);
    ui.output_sp_cbb->setCurrentIndex(qMax(0, ui.output_sp_cbb->findData(selected)));
    validateTargets();
}

void ElectromagneticNavigation::validateTargets() {
    if (!m_targetSource) return;
    const Targets now = m_targetSource(ui.output_sp_cbb->currentData().toString());
    if (m_targets.image != now.image || m_targets.group != now.group || m_targets.points != now.points)
        resetPairs();
}

void ElectromagneticNavigation::resetPairs() {
    m_samples.clear();
    m_registration.reset();
    m_haveSample = fresh();
    m_sampleFrame = m_lastFrame;
    m_targets = m_targetSource ? m_targetSource(ui.output_sp_cbb->currentData().toString()) : Targets{};
    {
        const QSignalBlocker lock(m_showTip);
        m_showTip->setChecked(false);
    }
    m_fitInfo->setText(tr("Not registered"));
    m_pairs->setText(m_targets.points.size() >= 4 ? tr("0 / %1 points").arg(m_targets.points.size()) :
                     tr("Choose a CT point set (4+ points)."));
    emit tipHidden();
    updateControls();
}

void ElectromagneticNavigation::resetMeasurements() {
    m_haveFrame = false;
    m_calibrating = false;
    m_pivotPoses.clear();
    m_pivot.reset();
    m_calInfo->setText(tr("Not calibrated"));
    for (auto* combo : {ui.probe_sp_cbb, ui.input_sp_cbb, ui.probe_cali_cbb})
        UiTheme::field(combo);
    loseFrame(tr("No tracking data"));
    resetPairs();
}

bool ElectromagneticNavigation::fresh() const {
    return state() == State::Tracking && m_haveFrame && m_freshness.isValid() &&
        m_freshness.elapsed() < kFreshMs;
}

void ElectromagneticNavigation::loseFrame(const QString& status) {
    m_freshness.invalidate();
    m_expiry.stop();
    m_live->setText(status);
    if (m_calibrating) {
        m_calibrating = false;
        m_pivotPoses.clear();
        m_calInfo->setText(tr("Calibration canceled: sensor pair lost."));
    }
    emit tipHidden();
    updateControls();
}

void ElectromagneticNavigation::receiveFrame(const EmNavigation::Frame& frame) {
    if (state() != State::Tracking) return;
    const int probeHandle = ui.probe_sp_cbb->currentData().toInt();
    const int referenceHandle = ui.input_sp_cbb->currentData().toInt();
    const EmNavigation::SensorPose* probe = nullptr;
    const EmNavigation::SensorPose* reference = nullptr;
    for (const auto& pose : frame) {
        if (pose.handle == probeHandle) probe = &pose;
        if (pose.handle == referenceHandle) reference = &pose;
    }
    if (probeHandle) {
        UiTheme::tracking(ui.probe_sp_cbb, probe && probe->valid);
        UiTheme::tracking(ui.probe_cali_cbb, probe && probe->valid);
    }
    if (referenceHandle) UiTheme::tracking(ui.input_sp_cbb, reference && reference->valid);
    if (!probe || !probe->valid) { loseFrame(tr("Probe not tracked")); return; }
    m_live->setText(tr("Probe: %1").arg(coordinates(probe->trackerFromSensor.translation())));
    if (!reference || !reference->valid || referenceHandle == probeHandle ||
        reference->frame != probe->frame) {
        loseFrame(tr("Probe: %1\nNo matching reference").arg(coordinates(probe->trackerFromSensor.translation())));
        return;
    }
    if (m_haveFrame && static_cast<qint32>(probe->frame - m_lastFrame) <= 0) {
        if (!fresh()) loseFrame(tr("No fresh sensor pair"));
        return;
    }
    m_haveFrame = true;
    m_lastFrame = probe->frame;
    m_referenceFromProbe = reference->trackerFromSensor.inverse() * probe->trackerFromSensor;
    m_freshness.restart();
    m_expiry.start(kFreshMs);
    if (m_calibrating) {
        m_pivotPoses.push_back(m_referenceFromProbe);
        m_calInfo->setText(tr("%1 / %2 samples").arg(m_pivotPoses.size()).arg(kPivotSamples));
        if (m_pivotPoses.size() == kPivotSamples) {
            m_pivot = EmNavigation::fitPivot(m_pivotPoses);
            m_calibrating = false;
            m_pivotPoses.clear();
            // This pose finished calibration; a point capture must use a later frame.
            m_freshness.invalidate();
            m_calInfo->setText(m_pivot ? tr("Tip fit RMS: %1 mm").arg(m_pivot->rms, 0, 'f', 2) :
                                         tr("Insufficient rotation. Try again."));
        }
    }
    updateControls();
    if (m_showTip->isChecked()) showTip();
}

void ElectromagneticNavigation::calibrationClicked() {
    if (m_calibrating) {
        m_pivotPoses.clear();
        m_calibrating = false;
        m_calInfo->setText(tr("Calibration canceled."));
    } else if (fresh() && (demo() || m_confirm6D->isChecked())) {
        m_pivot.reset();
        resetPairs();
        m_pivotPoses.clear();
        m_calibrating = true;
        m_calInfo->setText(tr("Collecting pivot samples..."));
    }
    updateControls();
}

void ElectromagneticNavigation::capture() {
    validateTargets();
    if (!fresh() || !m_pivot || m_calibrating || (!demo() && !m_confirm6D->isChecked()) ||
        !m_targets.image || m_targets.points.size() < 4 || m_samples.size() >= m_targets.points.size() ||
        (m_haveSample && m_sampleFrame == m_lastFrame)) return;
    const Eigen::Vector3d point = m_referenceFromProbe * m_pivot->tipInProbe;
    for (const auto& previous : m_samples) {
        if ((previous - point).norm() < 1e-4) {
            m_pairs->setText(tr("Repeated point. Move to the next landmark."));
            return;
        }
    }
    m_samples.push_back(point);
    m_sampleFrame = m_lastFrame;
    m_haveSample = true;
    m_pairs->setText(tr("%1 / %2 points").arg(m_samples.size()).arg(m_targets.points.size()));
    updateControls();
}

void ElectromagneticNavigation::registerPoints() {
    validateTargets();
    if (!fresh() || (!demo() && !m_confirm6D->isChecked()) || !m_pivot ||
        m_samples.size() != m_targets.points.size()) return;
    m_registration = EmNavigation::fitRigid(m_samples, m_targets.points);
    m_fitInfo->setText(m_registration ? tr("Registration RMS: %1 mm").arg(m_registration->rms, 0, 'f', 2) :
                                       tr("Invalid pair geometry. Clear and resample."));
    updateControls();
    showTip();
}

void ElectromagneticNavigation::showTip() {
    if (!m_showTip->isChecked() || !m_registration || !fresh() || !m_pivot) {
        emit tipHidden();
        return;
    }
    validateTargets();
    if (!m_registration) return;
    const Eigen::Vector3d xyz = m_registration->targetFromSource *
        (m_referenceFromProbe * m_pivot->tipInProbe);
    if (xyz.allFinite()) emit tipMoved(xyz.x(), xyz.y(), xyz.z(), demo());
    else emit tipHidden();
}

void ElectromagneticNavigation::simulate() {
    using EmNavigation::SensorPose;
    SensorPose probe, reference;
    probe.handle = 1;
    reference.handle = 2;
    probe.frame = reference.frame = ++m_demoFrame;
    probe.valid = reference.valid = true;
    const double t = m_demoFrame * 0.08;
    const Eigen::Matrix3d rotation = (Eigen::AngleAxisd(std::sin(t), Eigen::Vector3d::UnitX()) *
        Eigen::AngleAxisd(std::cos(1.6 * t), Eigen::Vector3d::UnitY())).toRotationMatrix();
    const std::array<Eigen::Vector3d, 4> points = {
        Eigen::Vector3d(0, 0, 0), Eigen::Vector3d(28, 0, 0),
        Eigen::Vector3d(0, 31, 0), Eigen::Vector3d(0, 0, 34)};
    const Eigen::Vector3d tip = m_calibrating ? Eigen::Vector3d(12, 19, 32) :
        m_samples.size() < points.size() ? points[m_samples.size()] :
        Eigen::Vector3d(10 + 4 * std::cos(t), 12 + 7 * std::sin(t), 16);
    reference.trackerFromSensor.translation() = Eigen::Vector3d(90, 10, 50);
    probe.trackerFromSensor.linear() = rotation;
    probe.trackerFromSensor.translation() = reference.trackerFromSensor.translation() +
        tip - rotation * Eigen::Vector3d(2, -3, 12);
    receiveFrame({probe, reference});
}
