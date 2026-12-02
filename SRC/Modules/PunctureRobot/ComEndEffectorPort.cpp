#include "ComEndEffectorPort.h"
#include "control_com_wire.h"
#include <QSerialPortInfo>
#include <algorithm>

QtComEndEffectorPort::QtComEndEffectorPort(QObject* parent) : ComEndEffectorPort(parent) {
    connect(&m_port, &QSerialPort::readyRead, this, [this] { emit received(m_port.readAll()); });
    connect(&m_port, &QSerialPort::errorOccurred, this, [this](QSerialPort::SerialPortError code) {
        if (code != QSerialPort::NoError && isOpen()) emit failed(m_port.errorString());
    });
    m_port.setReadBufferSize(4096);
}

QStringList QtComEndEffectorPort::names() const {
    QStringList names;
    // Constructing QSerialPortInfo(name) would rescan the OS for every tooltip.
    m_descriptions.clear();
    for (const auto& info : QSerialPortInfo::availablePorts()) {
        const auto name = info.portName();
        names << name;
        m_descriptions.insert(name, info.description().simplified());
    }
    std::sort(names.begin(), names.end(), [](const QString& a, const QString& b) {
        bool xOk, yOk;
        const auto x = a.mid(3).toUInt(&xOk), y = b.mid(3).toUInt(&yOk);
        const bool xCom = a.startsWith("COM") && xOk, yCom = b.startsWith("COM") && yOk;
        if (xCom != yCom) return xCom;
        if (xCom && x != y) return x < y;
        return a < b;
    });
    return names;
}

QString QtComEndEffectorPort::description(const QString& name) const {
    return m_descriptions.value(name);
}

bool QtComEndEffectorPort::open(const QString& name) {
    m_port.setPortName(name);
    if (!m_port.setBaudRate(COM_WIRE_BAUD) || !m_port.setDataBits(QSerialPort::Data8) ||
        !m_port.setParity(QSerialPort::NoParity) || !m_port.setStopBits(QSerialPort::OneStop) ||
        !m_port.setFlowControl(QSerialPort::NoFlowControl)) return false;
    return m_port.open(QIODevice::ReadWrite);
}

bool QtComEndEffectorPort::write(const QByteArray& bytes) { return m_port.write(bytes) == bytes.size(); }

void QtComEndEffectorPort::close() {
    if (m_port.isOpen()) m_port.close();
}
