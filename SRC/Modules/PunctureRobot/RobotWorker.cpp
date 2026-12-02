#include "RobotWorker.h"
#include <QThread>
#include <QDebug>
#include <cmath>
#include <QTcpSocket>

#ifndef PI
#define PI 3.14159265358979323846
#endif

RobotWorker::RobotWorker(QObject *parent, URPorts ports) : QObject(parent), m_ports(ports) {
    m_stopFlag = false;
    for(int i=0; i<6; ++i) m_targetPose[i] = 0.0;
}

RobotWorker::~RobotWorker() { disconnectAll(); }

void RobotWorker::init() {
    m_controlTimer = new QTimer(this);
    m_controlTimer->setInterval(20); // 50Hz Loop
    connect(m_controlTimer, &QTimer::timeout, this, &RobotWorker::onControlLoop);
    
    m_jogTimer = new QTimer(this);
    m_jogTimer->setInterval(16);
    m_jogTimer->setTimerType(Qt::PreciseTimer);
    connect(m_jogTimer, &QTimer::timeout, this, &RobotWorker::checkManualJog);
}

void RobotWorker::connectRobot(const QString& ip) {
    if(m_isRobotConnected) return;
    m_robotIp = ip; 
    emit logMessage("Worker: Connecting to Robot at " + ip);
    m_urRobot = new URController(ip, m_ports);
    if (m_urRobot->Init() && m_urRobot->StartSendingStatus()) {
        m_isRobotConnected = true;
        // Inspect every delivered sample while held, even if two arrive in one socket read.
        connect(m_urRobot, &URController::NewStatus, this, [this] {
            if (m_jog.active() || m_jogHold->read().id) checkManualJog();
        });
        m_jogCheckSince = ManualJog::now();
        m_jogTimer->start();
        emit robotConnStatus(true);
        emit logMessage("Worker: UR Connected");
    } else {
        delete m_urRobot; m_urRobot = nullptr;
        emit robotConnStatus(false);
        emit logMessage("Worker: UR Connection Failed.");
    }
}

#ifndef OMNINAV_ENABLE_COM_EFFECTOR
void RobotWorker::connectStepper(const QString& portName) {
    if(m_isStepperConnected) return;
    int serialNumbers[16];
    int count = UsbDevice_Scan(serialNumbers);
    m_stepperSN = -1;

    if (count <= 0) {
        emit logMessage("Worker: No stepper controller found.");
        emit stepperConnStatus(false);
        return;
    }
    if (count > static_cast<int>(sizeof(serialNumbers) / sizeof(serialNumbers[0]))) {
        emit logMessage("Worker: Invalid stepper device count.");
        emit stepperConnStatus(false);
        return;
    }

    const QString requestedSerial = portName.trimmed();
    if (requestedSerial.isEmpty()) {
        if (count != 1) {
            emit logMessage("Worker: Multiple stepper controllers found. Select an explicit serial.");
            emit stepperConnStatus(false);
            return;
        }
        m_stepperSN = serialNumbers[0];
    } else {
        bool ok = false;
        const int expectedSerial = requestedSerial.toInt(&ok);
        if (!ok) {
            emit logMessage("Worker: Invalid stepper serial: " + requestedSerial);
            emit stepperConnStatus(false);
            return;
        }

        for (int i = 0; i < count; ++i) {
            if (serialNumbers[i] == expectedSerial) {
                m_stepperSN = serialNumbers[i];
                break;
            }
        }

        if (m_stepperSN < 0) {
            emit logMessage(QString("Worker: Stepper serial %1 was not found.").arg(expectedSerial));
            emit stepperConnStatus(false);
            return;
        }
    }

    if (IO_InitPin(m_stepperSN, 1, 1, 0) != 0 ||
        IO_InitPin(m_stepperSN, 2, 1, 0) != 0 ||
        PWM_Init(m_stepperSN, 0, 2, 45000, 22500, 0, 0) != 0) {
        m_stepperSN = -1;
        emit stepperConnStatus(false);
        emit logMessage("Worker: Stepper controller initialization failed.");
        return;
    }
    
    m_isStepperConnected = true;
    emit stepperConnStatus(true);
    emit logMessage(QString("Worker: Stepper Init (SN: %1)").arg(m_stepperSN));
}
#else
void RobotWorker::connectStepper(const QString&) { emit stepperConnStatus(false); }
#endif

void RobotWorker::disconnectAll() {
    if (m_jogTimer) m_jogTimer->stop();
    stopAll();
    if(m_urRobot) { delete m_urRobot; m_urRobot = nullptr; m_isRobotConnected=false; emit robotConnStatus(false); }
    if(m_isStepperConnected) { driver_StepperStop(); m_isStepperConnected=false; emit stepperConnStatus(false); }
    m_jogSettling = m_freeDrive = m_jogMustReconnect = false;
    m_jogStopSince = -1;
    m_releaseToAck = 0;
}

void RobotWorker::startDynamicPuncture() {
    if(!m_isRobotConnected) return;
    if (m_jog.active() || m_jogSettling || m_jogHold->read().id) {
        emit logMessage("Release manual jog and wait for the arm to stop first.");
        return;
    }
    m_stopFlag = false;
    m_hasNewTarget = false; 
    if(!m_controlTimer->isActive()) m_controlTimer->start();
    emit logMessage("Worker: Loop Started.");
}

void RobotWorker::stopAll() {
    m_stopFlag = true;
    if (m_controlTimer) m_controlTimer->stop();
    stopManualJog();
    m_hasNewTarget = false;
    m_targetNeedleVel = 0.0;
    if(m_urRobot) {
        try { m_urRobot->Stop(); } catch(...){}
    }
    driver_StepperStop();
    emit logMessage("Worker: Stopped.");
}

void RobotWorker::updateDynamicTarget(double tx, double ty, double tz, 
                                      double rx, double ry, double rz, 
                                      double needleVel)
{
    if (m_jog.active() || m_jogSettling || m_jogHold->read().id) return;
    QMutexLocker locker(&m_dataMutex);
    m_targetPose[0] = tx; m_targetPose[1] = ty; m_targetPose[2] = tz;
    m_targetPose[3] = rx; m_targetPose[4] = ry; m_targetPose[5] = rz;
    m_targetNeedleVel = needleVel;
    
    // IMPORTANT: Set flag so onControlLoop knows to execute MoveSoftPose
    // If needleVel is 0, it means Robot Motion Command.
    // If needleVel != 0, it is Needle Motion Command.
    m_hasNewTarget = true; 
}

void RobotWorker::updateRobotPose() {
    if(!m_urRobot || !m_isRobotConnected) return;
    auto s = m_urRobot->GetLastStatus();
    if(s) emit robotPoseUpdated(s->actual_TCP_pose[0], s->actual_TCP_pose[1], s->actual_TCP_pose[2], s->actual_TCP_pose[3], s->actual_TCP_pose[4], s->actual_TCP_pose[5]);
}

// =========================================================
// MAIN LOOP: Executioner
// =========================================================
void RobotWorker::onControlLoop()
{
    if (m_stopFlag || !m_urRobot || !m_isRobotConnected) return;

    // 1. Feedback
    auto status = m_urRobot->GetLastStatus();
    if (status) {
        emit robotPoseUpdated(status->actual_TCP_pose[0], status->actual_TCP_pose[1], status->actual_TCP_pose[2],
                              status->actual_TCP_pose[3], status->actual_TCP_pose[4], status->actual_TCP_pose[5]);
    }

    // 2. Read Data
    RobotVector6 cmdPose;
    double cmdVel = 0.0;
    bool triggerRobotMove = false;

    {
        QMutexLocker locker(&m_dataMutex);
        cmdVel = m_targetNeedleVel;
        
        // Execute Robot Move ONLY if new target flag is set
        if (m_hasNewTarget) {
            for(int i=0; i<6; ++i) cmdPose[i] = m_targetPose[i];
            m_hasNewTarget = false; // Clear flag
            triggerRobotMove = true;
        }
    }

    // 3. Robot Execution
    if (triggerRobotMove) {
        try {
            // Using MoveSoftPose as requested. 
            // Since we only call this once per phase (not 50Hz), it will execute properly.
            if (status) {
                double curX = status->actual_TCP_pose[0];
                double curY = status->actual_TCP_pose[1];
                double curZ = status->actual_TCP_pose[2];

                double tgtX = cmdPose[0];
                double tgtY = cmdPose[1];
                double tgtZ = cmdPose[2];

                double distSq = std::pow(tgtX - curX, 2) + 
                                std::pow(tgtY - curY, 2) + 
                                std::pow(tgtZ - curZ, 2);
                double distM = std::sqrt(distSq);
                
                emit logMessage(QString("--------------------------------------------------"));
                emit logMessage(QString("Worker: MOTION PLAN"));
                emit logMessage(QString("   Start: [%1, %2, %3]")
                                .arg(curX, 0, 'f', 4).arg(curY, 0, 'f', 4).arg(curZ, 0, 'f', 4));
                emit logMessage(QString("   Target: [%1, %2, %3]")
                                .arg(tgtX, 0, 'f', 4).arg(tgtY, 0, 'f', 4).arg(tgtZ, 0, 'f', 4));
                
                // Focus on this line: in the Approach phase, this should be around 100 mm.
                emit logMessage(QString("   DISTANCE: %1 mm").arg(distM * 1000.0, 0, 'f', 2));
                emit logMessage(QString("--------------------------------------------------"));

                // [Optional] Software limit protection: if the distance is too far (e.g., > 150 cm), block movement.
                if (distM > 1.50) {
                    emit logMessage("Worker SAFETY STOP: Distance too large (>150cm)! Command Ignored.");
                    return; 
                }
            }
            m_urRobot->MoveSoftPose(cmdPose, 1.0, 0.2); 
        } catch (...) {
            emit logMessage("Worker Error: Robot Move failed.");
        }
    }

    // 4. Stepper Execution (Continuous)
    if (std::abs(cmdVel) > 0.001) {
        driver_StepperMove(cmdVel);
    } else {
        driver_StepperStop();
    }
}

// =========================================================
// Stepper Driver
// =========================================================
#ifndef OMNINAV_ENABLE_COM_EFFECTOR
void RobotWorker::driver_StepperMove(double velocity_mm_s)
{
    if (!m_isStepperConnected || m_stepperSN < 0) return;
    if (std::abs(velocity_mm_s) < 0.1) { driver_StepperStop(); return; }

    if (velocity_mm_s > 0) { IO_WritePin(m_stepperSN, 1, 1); IO_WritePin(m_stepperSN, 2, 0); } 
    else { IO_WritePin(m_stepperSN, 1, 0); IO_WritePin(m_stepperSN, 2, 0); }

    double absVel = std::abs(velocity_mm_s);
    double targetFreq = (absVel / MOTOR_PITCH_MM) * MOTOR_STEPS_PER_REV * MOTOR_MICROSTEPS;
    if (targetFreq > 6400.0) targetFreq = 6400.0; 
    if (targetFreq < 20.0) targetFreq = 20.0;

    if (std::abs(targetFreq - m_lastAppliedFreq) < 5.0) return;

    int precision = (int)(1000000.0 / targetFreq);
    if (precision > 65535) precision = 65535;
    if (precision < 2) precision = 2;

    int ret = PWM_Init(m_stepperSN, 0, 72, precision, precision/2, 0, 0);
    if (ret >= 0) { PWM_Start(m_stepperSN, 0, 0); m_lastAppliedFreq = targetFreq; }
}

void RobotWorker::driver_StepperStop() {
    if (!m_isStepperConnected) return;
    PWM_Stop(m_stepperSN, 0); m_lastAppliedFreq = 0.0;
}
#else
void RobotWorker::driver_StepperMove(double) {}
void RobotWorker::driver_StepperStop() {}
#endif

// =========================================================
// Jog & Manual
// =========================================================
void RobotWorker::setFreeDriveMode(bool e) {
    if (!m_isRobotConnected) return;
    if (m_jog.active() || m_jogSettling || m_jogHold->read().id) {
        emit logMessage("Release manual jog and wait for the arm to stop first.");
        return;
    }
    m_freeDrive = e;
    sendURScript(e ? "def f():\n freedrive_mode()\nend\n" : "def f():\n end_freedrive_mode()\nend\n");
}
void RobotWorker::sendURScript(const QString& s) { QTcpSocket sock; sock.connectToHost(m_robotIp, m_ports.script); if(sock.waitForConnected(200)) { sock.write(s.toUtf8()); sock.close(); } }
void RobotWorker::manualControlStepper(double v) { 
    if (v != 0 && (m_jog.active() || m_jogSettling || m_jogHold->read().id)) return;
    QMutexLocker locker(&m_dataMutex); m_targetNeedleVel = v; 
    if(abs(v)>0.001) driver_StepperMove(v); else driver_StepperStop();
}
void RobotWorker::setJogReady(bool ready) {
    if (m_jogReady == ready) return;
    m_jogReady = ready;
    emit manualJogAvailable(ready);
}

void RobotWorker::requestJogNeutral() {
    m_jogHold->clear();
    m_jog.reset();
    const auto s = m_urRobot->GetLastStatus();
    m_jogStopStamp = s ? s->timestamp : -1;
    m_jogSettling = true;
    m_jogStopSince = ManualJog::now();
    if (!m_urRobot->SendManualJog({ManualJog::Action::Stop})) {
        m_jogMustReconnect = true;
        m_jogStopSince = -1;
        emit logMessage("Jog stop not confirmed. Check the arm locally and verify a stop before reconnecting.");
    }
}

void RobotWorker::stopManualJog() {
    if (m_jog.active() && m_urRobot) requestJogNeutral();
    else m_jogHold->clear();
    setJogReady(false);
}

void RobotWorker::finishManualPress(quint64 id) {
    m_releaseToAck = id;
    checkManualJog();
}

void RobotWorker::checkManualJog() {
    if (!m_isRobotConnected || !m_urRobot) return;
    const auto t = ManualJog::now();
    const auto s = m_urRobot->GetLastStatus();
    ManualJog::Feedback f;
    if (s) {
        f.robotTime = s->timestamp;
        f.ticket = s->jogTicket;
        f.permitted = ManualJog::fresh(s->jogReceivedMs, t, ManualJog::kFeedbackMs) &&
            s->robot_mode == URStatus::ROBOT_MODE_RUNNING && s->runtime_state == URStatus::RUNTIME_STATUS_PLAYING &&
            (s->safety_mode == URStatus::SAFETY_MODE_NORMAL || s->safety_mode == URStatus::SAFETY_MODE_REDUCED) &&
            !m_controlTimer->isActive() && !m_freeDrive && m_targetNeedleVel == 0;
        f.still = !s->isMoving;
        for (int i = 0; i < 6; ++i) {
            f.permitted &= std::isfinite(s->actual_TCP_pose[i]) && std::isfinite(s->actual_TCP_speed[i]) &&
                           std::isfinite(s->actual_qd[i]);
            f.still &= std::abs(s->actual_TCP_speed[i]) < 0.001 && std::abs(s->actual_qd[i]) < 0.002;
        }
    }
    if (m_jogSettling && !m_jogMustReconnect && ManualJog::Session::ready(f) && f.robotTime > m_jogStopStamp) {
        m_jogSettling = false;
        m_jogStopSince = -1;
    }
    f.permitted &= !m_jogSettling;
    const auto press = m_jogHold->read();
    const auto cmd = m_jog.step(press, f, t);
    using ManualJog::Action;
    if (cmd.action == Action::Stop) {
        requestJogNeutral();
        if (press.id && !m_jogMustReconnect) emit logMessage("Manual jog ended. Release the button before pressing again.");
    } else if (cmd.action != Action::None && !m_urRobot->SendManualJog(cmd)) {
        stopManualJog();
        emit logMessage("Manual jog interrupted. Check the robot and link before pressing again.");
    }
    setJogReady(!m_jogSettling && (m_jog.active() || ManualJog::Session::ready(f)));
    if (m_jogSettling && m_jogStopSince >= 0 && t - m_jogStopSince >= 750) {
        m_jogStopSince = -1;
        emit logMessage("Jog stop not confirmed by fresh stationary feedback. Check the arm locally.");
    }
    if (m_jogReady) m_jogCheckSince = -1;
    if (m_jogCheckSince >= 0 && t - m_jogCheckSince > 1500) {
        m_jogCheckSince = -1;
        if (!m_controlTimer->isActive() && !m_freeDrive) {
            if (!f.permitted) emit logMessage("Manual jog unavailable: check live robot feedback, program and safety status.");
            else if (f.ticket != ManualJog::kReady) emit logMessage("Manual jog unavailable: the matching robot script is not ready.");
            else emit logMessage("Manual jog requires a stationary arm.");
        }
    }
    if (m_releaseToAck && m_jogReady && !m_jog.active() && !m_jogHold->read().id) {
        const auto id = m_releaseToAck;
        m_releaseToAck = 0;
        emit manualJogIdle(id);
    }
}
