#include "EmTrackingFeed.h"

#include "SystemCRC.h"
#include <QHostAddress>
#include <QRegularExpression>
#include <QtEndian>
#include <cmath>
#include <cstring>

namespace EmNavigation {
namespace {
constexpr int kMaxSensors = 16;
constexpr int kMaxPacket = 6 + 1 + kMaxSensors * 42 + 2 + 2;
constexpr int kMaxText = 512;
constexpr int kPollMs = 40;

bool checkCrc(const char* data, int size, unsigned int expected) {
    const SystemCRC crc;
    return crc.calculateCRC16(data, size) == expected;
}

bool hexNumber(const QByteArray& text, uint& n) {
    for (const char c : text)
        if (!((c >= '0' && c <= '9') || (c >= 'A' && c <= 'F') ||
              (c >= 'a' && c <= 'f'))) return false;
    bool ok = false;
    n = text.toUInt(&ok, 16);
    return ok;
}

bool handles(const QByteArray& body, QVector<int>& result) {
    uint count = 0;
    if (body.size() < 2 || !hexNumber(body.left(2), count) || count > kMaxSensors ||
        body.size() != 2 + 5 * static_cast<int>(count)) return false;
    for (int i = 0; i < static_cast<int>(count); ++i) {
        uint handle = 0, status = 0;
        if (!hexNumber(body.mid(2 + 5 * i, 2), handle) || handle == 0 ||
            !hexNumber(body.mid(4 + 5 * i, 3), status) || result.contains(handle))
            return false;
        result.append(handle);
    }
    return true;
}
}  // namespace

TrackingFeed::TrackingFeed(QObject* parent) : QObject(parent) {
    m_socket.setReadBufferSize(2 * kMaxPacket);
    m_deadline.setSingleShot(true);
    m_poll.setSingleShot(true);
    connect(&m_deadline, &QTimer::timeout, this, [this] { fail(tr("Tracker timed out.")); });
    connect(&m_poll, &QTimer::timeout, this, &TrackingFeed::poll);
    connect(&m_socket, &QTcpSocket::readyRead, this, &TrackingFeed::receive);
    connect(&m_socket, &QTcpSocket::connected, this, [this] {
        request(Reply::Revision, "APIREV ");
    });
    connect(&m_socket, &QTcpSocket::disconnected, this, [this] {
        if (m_state != State::Offline) fail(tr("Tracker disconnected."));
    });
    connect(&m_socket, QOverload<QAbstractSocket::SocketError>::of(&QTcpSocket::error),
            this, [this](QAbstractSocket::SocketError) {
        if (m_state != State::Offline) fail(m_socket.errorString());
    });
}

TrackingFeed::~TrackingFeed() {
    // Process shutdown cannot wait inside the UI thread for a device reply.
    if ((m_state == State::Tracking || m_state == State::Starting) &&
        m_socket.state() == QAbstractSocket::ConnectedState) {
        m_socket.write("TSTOP \r");
        m_socket.flush();
    }
    m_socket.disconnect(this);
}

void TrackingFeed::setState(State state) {
    if (m_state == state) return;
    m_state = state;
    emit stateChanged();
}

void TrackingFeed::connectTracker(const QHostAddress& address, quint16 port) {
    if (m_state != State::Offline || address.isNull() || !port) return;
    setState(State::Connecting);
    m_deadline.start(3000);
    m_socket.connectToHost(address, port);
}

void TrackingFeed::start() {
    if (m_state != State::Ready) return;
    setState(State::Starting);
    request(Reply::Init, "INIT ");
}

void TrackingFeed::stop(bool disconnect) {
    if (m_state == State::Tracking) {
        m_poll.stop();
        m_disconnectAfterStop = disconnect;
        setState(State::Stopping);
        if (m_reply == Reply::None) request(Reply::Stop, "TSTOP ");
    } else if (disconnect && (m_state == State::Ready || m_state == State::Connecting ||
                              m_state == State::Starting)) {
        if (m_reply == Reply::Start && m_socket.state() == QAbstractSocket::ConnectedState) {
            m_socket.write("TSTOP \r");
            m_socket.flush();
        }
        close();
    }
}

void TrackingFeed::close() {
    m_poll.stop();
    m_deadline.stop();
    m_reply = Reply::None;
    m_buffer.clear();
    m_pendingHandles.clear();
    const bool changed = m_state != State::Offline;
    m_state = State::Offline;
    m_socket.abort();
    if (changed) {
        emit sensorsChanged({});
        emit stateChanged();
    }
}

void TrackingFeed::fail(QString message) {
    if ((m_state == State::Tracking || m_state == State::Stopping || m_reply == Reply::Start) &&
        m_socket.state() == QAbstractSocket::ConnectedState) {
        m_socket.write("TSTOP \r");
        m_socket.flush();
    }
    close();
    emit fault(message);
}

void TrackingFeed::request(Reply reply, QByteArray command) {
    if (m_reply != Reply::None || m_socket.state() != QAbstractSocket::ConnectedState) {
        fail(tr("Tracker connection is not ready."));
        return;
    }
    m_reply = reply;
    m_deadline.start(reply == Reply::Track ? 700 : 2500);
    command += '\r';
    if (m_socket.write(command) != command.size()) fail(tr("Cannot send tracker command."));
}

void TrackingFeed::receive() {
    m_buffer += m_socket.readAll();
    const auto reply = m_reply;
    QByteArray body;
    if (reply == Reply::Track) {
        if (m_buffer.size() < 6) return;
        const auto* data = m_buffer.constData();
        const int bytes = qFromLittleEndian<quint16>(data + 2) + 8;
        if (qFromLittleEndian<quint16>(data) != 0xA5C4 || bytes > kMaxPacket || bytes < 11 ||
            !checkCrc(data, 4, qFromLittleEndian<quint16>(data + 4))) {
            fail(tr("Invalid tracking packet header."));
            return;
        }
        if (m_buffer.size() < bytes) return;
        if (m_buffer.size() != bytes) {
            fail(tr("Unexpected extra tracking data."));
            return;
        }
        body.swap(m_buffer);
    } else {
        const int end = m_buffer.indexOf('\r');
        if (reply == Reply::None || m_buffer.size() > kMaxText) {
            fail(tr("Unexpected tracker response."));
            return;
        }
        if (end < 0) return;
        uint crc = 0;
        if (end != m_buffer.size() - 1 || end < 5 ||
            !hexNumber(m_buffer.mid(end - 4, 4), crc) ||
            !checkCrc(m_buffer.constData(), end - 4, crc)) {
            fail(tr("Tracker response checksum failed."));
            return;
        }
        body = m_buffer.left(end - 4);
        m_buffer.clear();
    }
    m_deadline.stop();
    m_reply = Reply::None;
    handleReply(reply, body);
}

void TrackingFeed::handleReply(Reply reply, const QByteArray& body) {
    if (reply != Reply::Track &&
        (body.startsWith("ERROR") || body.startsWith("WARNING"))) {
        fail(tr("Tracker rejected the request: %1").arg(QString::fromLatin1(body)));
        return;
    }
    switch (reply) {
    case Reply::Revision: {
        static const QRegularExpression aurora("^D\\.[0-9]{3}\\.[0-9]{3}$");
        if (!aurora.match(QString::fromLatin1(body)).hasMatch())
            fail(tr("Not a supported Aurora API revision. No tracker settings were changed."));
        else setState(State::Ready);
        break;
    }
    case Reply::Init:
        if (body != "OKAY") { fail(tr("Tracker initialization failed.")); break; }
        request(Reply::FindNew, "PHSR 02");
        break;
    case Reply::FindNew:
    case Reply::FindDisabled:
    case Reply::FindEnabled:
        m_pendingHandles.clear();
        if (!handles(body, m_pendingHandles)) {
            fail(tr("Invalid sensor inventory."));
            break;
        }
        if (reply == Reply::FindEnabled) {
            if (m_pendingHandles.isEmpty()) {
                setState(State::Ready);
                emit fault(tr("No enabled wired sensors. Check the tracker and try again."));
            } else {
                emit sensorsChanged(m_pendingHandles);
                request(Reply::Start, "TSTART ");
            }
            break;
        }
        m_enabling = reply == Reply::FindDisabled;
        nextHandle();
        break;
    case Reply::Initialize:
    case Reply::Enable:
        if (body != "OKAY") { fail(tr("Could not prepare a wired sensor.")); break; }
        nextHandle();
        break;
    case Reply::Start:
        if (body != "OKAY") { fail(tr("Tracking did not start.")); break; }
        setState(State::Tracking);
        poll();
        break;
    case Reply::Track: {
        Frame frame;
        QString error;
        if (!decodeFrame(body, frame, error)) {
            fail(error);
        } else if (m_state == State::Stopping) {
            request(Reply::Stop, "TSTOP ");
        } else {
            emit frameReceived(frame);
            if (m_state == State::Tracking) m_poll.start(kPollMs);
        }
        break;
    }
    case Reply::Stop:
        if (body != "OKAY") { fail(tr("Device stop was not confirmed.")); break; }
        finishStop();
        break;
    case Reply::None:
        break;
    }
}

void TrackingFeed::nextHandle() {
    if (m_pendingHandles.isEmpty()) {
        if (m_enabling) request(Reply::FindEnabled, "PHSR 04");
        else request(Reply::FindDisabled, "PHSR 03");
        return;
    }
    const QByteArray handle = QByteArray::number(m_pendingHandles.takeFirst(), 16)
        .rightJustified(2, '0').toUpper();
    if (m_enabling) request(Reply::Enable, "PENA " + handle + "D");
    else request(Reply::Initialize, "PINIT " + handle);
}

void TrackingFeed::poll() {
    if (m_state == State::Tracking) request(Reply::Track, "BX 0001");
}

void TrackingFeed::finishStop() {
    if (m_disconnectAfterStop) close();
    else setState(State::Ready);
}

bool TrackingFeed::decodeFrame(const QByteArray& packet, Frame& frame, QString& error) {
    const auto* d = packet.constData();
    const auto badPacket = [&] {
        error = tr("Invalid tracking data or checksum.");
        return false;
    };
    if (packet.size() < 11 || packet.size() > kMaxPacket ||
        qFromLittleEndian<quint16>(d) != 0xA5C4 ||
        qFromLittleEndian<quint16>(d + 2) != packet.size() - 8 ||
        !checkCrc(d, 4, qFromLittleEndian<quint16>(d + 4)) ||
        !checkCrc(d + 6, packet.size() - 8, qFromLittleEndian<quint16>(d + packet.size() - 2)))
        return badPacket();

    int cursor = 7;
    const int end = packet.size() - 4;
    const int count = static_cast<unsigned char>(d[6]);
    if (count > kMaxSensors) return badPacket();
    Frame next;
    next.reserve(count);
    bool seen[256]{};
    for (int i = 0; i < count; ++i) {
        if (end - cursor < 2) return badPacket();
        SensorPose pose;
        pose.handle = static_cast<unsigned char>(d[cursor++]);
        const auto status = static_cast<unsigned char>(d[cursor++]);
        if (!pose.handle || seen[pose.handle]) return badPacket();
        seen[pose.handle] = true;
        if (status == 0x04) continue;
        if (status != 0x01 && status != 0x02) return badPacket();
        if (end - cursor < (status == 0x01 ? 40 : 8)) return badPacket();
        if (status == 0x01) {
            double values[8];
            for (double& value : values) {
                const auto bits = qFromLittleEndian<quint32>(d + cursor);
                float raw;
                std::memcpy(&raw, &bits, sizeof(raw));
                value = raw;
                cursor += 4;
            }
            Eigen::Quaterniond q(values[0], values[1], values[2], values[3]);
            const Eigen::Vector3d xyz(values[4], values[5], values[6]);
            pose.fit = values[7];
            pose.valid = q.coeffs().allFinite() && std::abs(q.norm() - 1) < 0.02 &&
                xyz.allFinite() && xyz.cwiseAbs().maxCoeff() < 10000 &&
                std::isfinite(pose.fit) && pose.fit >= 0;
            if (pose.valid) {
                pose.trackerFromSensor.linear() = q.normalized().toRotationMatrix();
                pose.trackerFromSensor.translation() = xyz;
            }
        }
        const quint32 portStatus = qFromLittleEndian<quint32>(d + cursor);
        pose.frame = qFromLittleEndian<quint32>(d + cursor + 4);
        pose.valid = pose.valid && (portStatus & 0x31) == 0x31;
        cursor += 8;
        next.append(pose);
    }
    if (cursor != end) return badPacket();
    // Require rediscovery after any reported hardware/configuration change.
    if (qFromLittleEndian<quint16>(d + end) != 0) {
        error = tr("The tracker reported a system status change. Reconnect before continuing.");
        return false;
    }
    frame.swap(next);
    error.clear();
    return true;
}
}  // namespace EmNavigation
