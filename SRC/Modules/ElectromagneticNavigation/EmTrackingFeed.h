#pragma once

#include <Eigen/Geometry>
#include <QByteArray>
#include <QHostAddress>
#include <QObject>
#include <QTcpSocket>
#include <QTimer>
#include <QVector>

namespace EmNavigation {
struct SensorPose {
    int handle = 0;
    quint32 frame = 0;
    bool valid = false;
    Eigen::Isometry3d trackerFromSensor = Eigen::Isometry3d::Identity();
    double fit = 0;
};
using Frame = QVector<SensorPose>;

// Separate from the optical worker. Only one request may be in flight.
class TrackingFeed final : public QObject {
    Q_OBJECT

public:
    enum class State { Offline, Connecting, Ready, Starting, Tracking, Stopping };
    explicit TrackingFeed(QObject* parent = nullptr);
    ~TrackingFeed() override;

    State state() const { return m_state; }
    void connectTracker(const QHostAddress& address, quint16 port);
    void start();
    void stop(bool disconnect = false);
    static bool decodeFrame(const QByteArray& packet, Frame& frame, QString& error);

signals:
    void stateChanged();
    void sensorsChanged(const QVector<int>& handles);
    void frameReceived(const EmNavigation::Frame& frame);
    void fault(const QString& message);

private:
    enum class Reply { None, Revision, Init, FindNew, Initialize, FindDisabled,
                       Enable, FindEnabled, Start, Track, Stop };
    void setState(State state);
    void request(Reply reply, QByteArray command);
    void receive();
    void handleReply(Reply reply, const QByteArray& body);
    void nextHandle();
    void poll();
    void finishStop();
    void close();
    void fail(QString message);

    QTcpSocket m_socket;
    QTimer m_deadline;
    QTimer m_poll;
    QByteArray m_buffer;
    State m_state = State::Offline;
    Reply m_reply = Reply::None;
    QVector<int> m_pendingHandles;
    bool m_enabling = false;
    bool m_disconnectAfterStop = false;
};
}  // namespace EmNavigation
