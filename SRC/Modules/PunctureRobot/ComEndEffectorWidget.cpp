#include "ComEndEffectorWidget.h"
#include "ComEndEffectorHold.h"
#include "ComEndEffectorPort.h"

#include <QCheckBox>
#include <QCloseEvent>
#include <QComboBox>
#include <QLabel>
#include <QPushButton>
#include <QRandomGenerator>
#include <QSpinBox>

namespace {
bool validFeedback(const ComFrame& f) {
    const auto w = [&](unsigned n) { return ComWire_Get(&f, n); };
    const auto status = w(COM_W_STATUS), stage = w(COM_W_STAGE), axis = w(COM_W_AXIS);
    const auto cycle = w(COM_W_CYCLE), ref = w(COM_W_REFERENCE);
    if (axis > 2 || cycle > 3 || ref > 1 ||
        w(COM_W_RESULT) > COM_SEQUENCE_ERROR || w(COM_W_CONTROL_ERROR) > 6 ||
        w(COM_W_SENT) > w(COM_W_PLANNED) || w(COM_W_PLANNED) > 60000 ||
        w(COM_W_SCREW) > 60000 || w(COM_W_BELT) > 10666) return false;
    if (status == COM_JOGGING || status == COM_JOG_COMPLETE || status == COM_JOG_STOPPED) {
        if (stage < COM_JOG_STAGE_FIRST || stage >= COM_JOG_STAGE_FIRST + 4 || cycle || ref ||
            w(COM_W_SCREW) || w(COM_W_BELT) || w(COM_W_CONTROL_ERROR)) return false;
        const auto jogAxis = (stage - COM_JOG_STAGE_FIRST) / 2 + 1;
        if (w(COM_W_PLANNED) != (jogAxis == COM_JOG_SCREW ? COM_JOG_SCREW_STEPS : COM_JOG_BELT_STEPS)) return false;
        if (status == COM_JOG_STOPPED) return !axis || axis == jogAxis;
        return status == COM_JOGGING ? w(COM_W_OWNER) && axis == jogAxis :
            !axis && w(COM_W_SENT) == w(COM_W_PLANNED);
    }
    if (status > 4 || stage > 9) return false;
    switch (status) {
    case 0: return stage == 0 && !axis && !cycle && !ref;
    case 1:
        if (!w(COM_W_OWNER) || !ref) return false;
        if (stage == 1 || stage == 2) return cycle == 0 && axis == (stage == 1 ? 0U : 1U);
        if (cycle == 0) return false;
        if (stage == 3 || stage == 4) return axis == 2;
        if (stage == 5 || stage == 9) return axis == 1;
        return stage == 6 && !axis;
    case 2: return stage == 7 && !axis && cycle && ref && !w(COM_W_SCREW) && !w(COM_W_BELT);
    case 3: return stage == 8 && !ref;  // An already-issued pulse may still be finishing.
    default: return axis == 0;           // A rejected plan may retain a previous stage.
    }
}
}

ComEndEffectorWidget::ComEndEffectorWidget(QWidget* parent, ComEndEffectorPort* port)
    : QWidget(parent), m_port(port ? port : new QtComEndEffectorPort(this)) {
    m_port->setParent(this);
    buildPanel();
    connect(m_refresh, &QPushButton::clicked, this, &ComEndEffectorWidget::refresh);
    connect(m_connect, &QPushButton::clicked, this, [this] {
        m_status->setToolTip({});
        if (m_session) drop("Disconnected");
        else connectPort();
    });
    connect(m_start, &QPushButton::clicked, this, &ComEndEffectorWidget::requestStart);
    connect(m_cancel, &QPushButton::pressed, this, &ComEndEffectorWidget::requestCancel);
    connect(m_hold, &ComEndEffectorHold::pressed, this, &ComEndEffectorWidget::requestJog);
    connect(m_hold, &ComEndEffectorHold::released, this, [this] {
        if (m_jogTarget >= 0) requestCancel();
    });
    connect(m_confirm, &QCheckBox::toggled, this, &ComEndEffectorWidget::updateButtons);
    connect(m_ackStop, &QPushButton::clicked, this, [this] {
        if (!m_uncertain || awaitingStartOrMoving()) return;
        m_uncertain = false;
        m_status->setToolTip({});
        if (m_session) drop("Stop checked by operator. Reconnect for a new run.");
        else {
            badge("Offline", "neutral");
            m_status->setText("Stop checked by operator. Reconnect for a new run.");
            updateButtons();
        }
    });
    connect(m_port, &ComEndEffectorPort::received, this, &ComEndEffectorWidget::receive);
    connect(m_port, &ComEndEffectorPort::failed, this, [this](const QString& reason) {
        drop("Serial error: " + reason);
    });
    m_poll.setInterval(100);
    m_deadline.setSingleShot(true);
    m_deadline.setTimerType(Qt::PreciseTimer);
    connect(&m_poll, &QTimer::timeout, this, [this] {
        if (m_jogTarget >= 0 && !m_hold->live(m_jogTarget) && !m_cancelQueued &&
            m_pending != COM_CANCEL && (m_owned || m_startQueued || m_pending == COM_CLAIM)) {
            requestCancel();
            return;
        }
        if (!m_pending) send(m_owned ? COM_KEEPALIVE : COM_STATUS);
    });
    connect(&m_deadline, &QTimer::timeout, this, [this] {
        drop(m_verified ? "Controller response timed out." :
            "No compatible COM firmware replied. Check the port, wiring and firmware.");
    });
    updatePlan();
}

ComEndEffectorWidget::~ComEndEffectorWidget() {
    m_hold->clear();
    m_port->disconnect(this);
    m_port->close();
}

void ComEndEffectorWidget::refresh() {
    m_scanned = true;
    const auto selected = m_ports->currentData();
    const auto available = m_port->names();
    m_ports->clear();
    m_ports->addItem(available.empty() ? "No COM ports found" : "Select a COM port");
    for (const auto& name : available) {
        const auto desc = m_port->description(name);
        m_ports->addItem(name, name);
        m_ports->setItemData(m_ports->count() - 1, desc, Qt::ToolTipRole);
    }
    m_ports->setCurrentIndex(qMax(0, m_ports->findData(selected)));
    updateButtons();
}

void ComEndEffectorWidget::showEvent(QShowEvent* event) {
    QWidget::showEvent(event);
    if (!m_scanned) refresh();
}

void ComEndEffectorWidget::connectPort() {
    const auto name = m_ports->currentData().toString();
    if (name.isEmpty() || m_session) return;
    m_decoder = {};
    m_capsKnown = m_hasJog = false;
    m_seq = m_tick = 0;
    do { m_token = QRandomGenerator::system()->generate(); } while (!m_token);
    m_session = true;
    if (!m_port->open(name)) {
        drop("Could not open " + name + ": " + m_port->error());
        return;
    }
    if (!m_session) return;
    badge(m_uncertain ? "Stop unconfirmed" : "Checking port", m_uncertain ? "error" : "pending");
    m_status->setText("Checking firmware on " + name + (m_uncertain ?
        ". Previous stop still unconfirmed. Use the independent motor cut-off." : "..."));
    send(COM_HELLO);
}

void ComEndEffectorWidget::requestStart() {
    for (auto* box : m_parameters) box->interpretText();
    if (m_manualMode || !m_start->isEnabled() || !m_confirm->isChecked()) return;
    m_jogTarget = -1;
    for (size_t i = 0; i < m_runPlan.size(); ++i) m_runPlan[i] = m_parameters[i]->value();
    queueMotion();
}

void ComEndEffectorWidget::requestJog(int index) {
    if (index < 0 || index >= 4 || !m_manualMode || !m_capsKnown || !m_hasJog || navigationLocked() ||
        !m_verified || m_otherOwner || !m_confirm->isChecked() || !m_hold->live(index) ||
        (m_pending && m_pending != COM_STATUS)) {
        m_hold->clear();
        return;
    }
    m_jogTarget = index;
    queueMotion();
}

void ComEndEffectorWidget::queueMotion() {
    m_startQueued = true;
    m_confirm->setChecked(false);
    m_status->setText("Checking availability before starting...");
    // Use the current read-only poll as a fresh preflight, not as a reason to lose the click.
    if (!m_pending) send(COM_STATUS);
    updateButtons();
}

void ComEndEffectorWidget::requestCancel() {
    m_hold->clear();
    if (m_startQueued) {
        m_startQueued = false;
        m_jogTarget = -1;
        m_status->setText("Start withdrawn. No motion command sent.");
    } else if (m_owned && m_pending != COM_CANCEL) {
        // Supersede the outstanding reply, never wait for its timeout to send a stop.
        m_pending = 0;
        m_status->setText("Cancel sent. Waiting for controller acknowledgement...");
        send(COM_CANCEL);
    } else if (m_pending == COM_CLAIM) {
        m_cancelQueued = true;
        m_status->setText("Start withdrawn. Releasing the controller...");
    }
    updateButtons();
}

void ComEndEffectorWidget::send(uint32_t op) {
    if (!m_session || m_pending) return;
    if (!m_port->isOpen()) { drop("Serial port closed unexpectedly."); return; }
    if (op == COM_JOG && (!m_hasJog || !m_hold->live(m_jogTarget))) { requestCancel(); return; }
    ComFrame frame{};
    m_seq = ComWire_Next(m_seq);
    ComWire_Set(&frame, COM_W_OP, op);
    ComWire_Set(&frame, COM_W_SEQ, m_seq);
    ComWire_Set(&frame, COM_W_TOKEN, m_token);
    ComWire_Set(&frame, COM_W_TICK, m_tick);
    if (op == COM_START) {
        for (unsigned i = 0; i < m_runPlan.size(); ++i) ComWire_Set(&frame, 5U + i, m_runPlan[i]);
    } else if (op == COM_JOG) {
        ComWire_Set(&frame, 5, m_jogTarget / 2 + 1);
        ComWire_Set(&frame, 6, m_jogTarget % 2 ? COM_FORWARD : COM_REVERSE);
    }
    ComWire_Finish(&frame);
    m_pending = op;
    m_requestTime.start();
    m_deadline.start(op == COM_HELLO ? 1200 : 400);
    if (!m_port->write(QByteArray(reinterpret_cast<const char*>(frame.bytes), COM_WIRE_BYTES))) {
        drop("Serial write failed.");
        return;
    }
    updateButtons();
}

void ComEndEffectorWidget::receive(const QByteArray& bytes) {
    if (!m_session) return;
    for (const char byte : bytes) {
        ComFrame f;
        if (!ComWire_Feed(&m_decoder, static_cast<uint8_t>(byte), &f) || !m_pending ||
            ComWire_Get(&f, COM_W_OP) != (COM_WIRE_REPLY | m_pending) ||
            ComWire_Get(&f, COM_W_SEQ) != m_seq || ComWire_Get(&f, COM_W_TOKEN) != m_token) continue;
        if (m_requestTime.elapsed() >= m_deadline.interval()) {
            drop("Controller response arrived after its deadline.");
            return;
        }
        handleReply(f);
        if (!m_session) return;
    }
}

void ComEndEffectorWidget::handleReply(const ComFrame& reply) {
    ComFrame f = reply;
    if (m_pending == COM_CAPS) {
        const auto tag = ComWire_Get(&f, COM_W_RESULT);
        if (tag != COM_CAPS_JOG_V3 && tag != COM_BAD_REQUEST) {
            drop("Unrecognized controller capabilities. Reconnect explicitly.");
            return;
        }
        m_hasJog = tag == COM_CAPS_JOG_V3;
        m_capsKnown = true;
        // CAPS uses the result word as its type tag; all telemetry fields are still validated.
        ComWire_Set(&f, COM_W_RESULT, COM_OK);
    }
    const auto w = [&](unsigned n) { return ComWire_Get(&f, n); };
    const auto status = w(COM_W_STATUS), axis = w(COM_W_AXIS), owner = w(COM_W_OWNER);
    const auto result = w(COM_W_RESULT), tick = w(COM_W_TICK), op = m_pending;
    const bool moving = status == 1 || status == COM_JOGGING || axis != 0;
    const bool ours = owner == m_token;
    const auto jogStage = m_jogTarget < 0 ? 0U :
        ComWire_JogStage(m_jogTarget / 2 + 1, m_jogTarget % 2 ? COM_FORWARD : COM_REVERSE);
    const bool invalidJogPoll = op == COM_KEEPALIVE && m_jogTarget >= 0 &&
        (result == COM_OK || result == COM_LEASE_EXPIRED) &&
        (w(COM_W_STAGE) != jogStage || (status == COM_JOGGING ? !ours :
            (status != COM_JOG_COMPLETE && status != COM_JOG_STOPPED) || owner != 0));
    if (!validFeedback(f) || (m_verified && (tick - m_tick) > INT32_MAX) ||
        invalidJogPoll ||
        (m_capsKnown && !m_hasJog && status >= COM_JOGGING) ||
        (m_owned && ours && status == COM_JOGGING && w(COM_W_STAGE) != jogStage) ||
        (result == COM_OK && ((op == COM_CLAIM && (!ours || moving)) ||
                              (op == COM_START && (!ours || status != 1)) ||
                              (op == COM_JOG && (!ours || status != COM_JOGGING || w(COM_W_STAGE) != jogStage)) ||
                              (op == COM_CANCEL && (owner || status == 1 || status == COM_JOGGING))))) {
        m_uncertain |= moving;
        drop("Inconsistent controller reply or reboot. Reconnect explicitly.");
        return;
    }
    if (!m_verified && (op != COM_HELLO || (result != COM_OK && result != COM_LEASE_EXPIRED))) {
        drop("Controller did not identify as compatible OmniNav COM firmware.");
        return;
    }
    m_deadline.stop();
    m_pending = 0;
    m_verified = true;
    m_tick = tick;
    m_owned = ours;
    m_otherOwner = owner && !ours;
    m_running = moving;
    if (op == COM_CAPS && !m_hasJog) setManualMode(false);
    if (moving || m_otherOwner) m_confirm->setChecked(false);
    showReadout(f);
    if (op == COM_HELLO) { send(COM_CAPS); return; }
    if (m_owned && result != COM_OK) {
        drop("Controller rejected the command. No command was retried.");
        return;
    }
    if (!m_poll.isActive()) m_poll.start();
    if (m_owned && m_jogTarget >= 0 && (op == COM_JOG || op == COM_KEEPALIVE) && !m_hold->live(m_jogTarget)) {
        requestCancel();
        return;
    }
    if (m_cancelQueued) {
        m_cancelQueued = false;
        if (m_owned) { send(COM_CANCEL); return; }
    } else if (m_startQueued && op == COM_STATUS) {
        m_startQueued = false;
        if (!moving && !owner && (m_jogTarget < 0 || m_hold->live(m_jogTarget)) &&
            (result == COM_OK || result == COM_LEASE_EXPIRED)) {
            send(COM_CLAIM);
            return;
        }
        m_status->setText("Controller unavailable. Start was not sent.");
    } else if (op == COM_CLAIM && result == COM_OK) {
        if (m_jogTarget >= 0 && !m_hold->live(m_jogTarget)) { requestCancel(); return; }
        m_status->setText(m_jogTarget >= 0 ? "Waiting for jog acknowledgement..." : "Waiting for sequence acknowledgement...");
        send(m_jogTarget >= 0 ? COM_JOG : COM_START);
        return;
    }
    if (!m_owned && !m_startQueued && m_jogTarget >= 0) {
        m_hold->clear();
        m_jogTarget = -1;
    }
    updateButtons();
}

bool ComEndEffectorWidget::awaitingStartOrMoving() const {
    return m_startQueued || m_owned || m_pending == COM_CLAIM || m_pending == COM_START || m_pending == COM_JOG || m_running;
}

void ComEndEffectorWidget::drop(const QString& reason) {
    // errorOccurred can run synchronously inside write(), which can also return false.
    if (!m_session) return;
    m_session = false;
    m_uncertain |= m_running || m_owned || m_pending == COM_START || m_pending == COM_JOG;
    m_poll.stop();
    m_deadline.stop();
    m_pending = 0;
    m_verified = m_running = m_owned = m_otherOwner = m_cancelQueued = m_startQueued = false;
    m_capsKnown = m_hasJog = false;
    m_jogTarget = -1;
    m_hold->clear();
    m_port->close();
    m_decoder = {};
    m_confirm->setChecked(false);
    clearReadout();
    badge(m_uncertain ? "Stop unconfirmed" : "Offline", m_uncertain ? "error" : "neutral");
    m_status->setToolTip(m_uncertain ? reason : QString());
    m_status->setText(m_uncertain ? "Motion not confirmed stopped. Cut motor power and verify the stop." : reason);
    updateButtons();
}

bool ComEndEffectorWidget::navigationLocked() const {
    return awaitingStartOrMoving() || m_uncertain;
}

void ComEndEffectorWidget::leaveIdle() {
    if (navigationLocked()) return;
    if (m_session) drop("Disconnected");
    m_scanned = false;
    m_ports->setCurrentIndex(0);
    m_status->setText("Disconnected");
    m_status->setToolTip({});
    m_confirm->setChecked(false);
}

void ComEndEffectorWidget::explainLock() {
    if (m_uncertain) m_status->setText("Motion not confirmed stopped. Cut motor power and verify the stop.");
    else if (m_otherOwner) m_status->setText("Another session is running. Wait for it to stop.");
    else if (m_pending == COM_CANCEL || m_cancelQueued) m_status->setText("Waiting for the controller to confirm cancellation.");
    else m_status->setText("Press Stop and wait for the controller before leaving.");
}

void ComEndEffectorWidget::closeEvent(QCloseEvent* event) {
    if (navigationLocked()) {
        explainLock();
        event->ignore();
        return;
    }
    leaveIdle();
    QWidget::closeEvent(event);
}
