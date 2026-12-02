#pragma once

#include <QElapsedTimer>
#include <QObject>
#include <QPointer>
#include <QTimer>
#include <array>

class QPushButton;

// One physical left-button press, never a click latch or an auto-repeating command.
class ComEndEffectorHold final : public QObject {
    Q_OBJECT
public:
    ComEndEffectorHold(const std::array<QPushButton*, 4>& buttons, QObject* parent);
    ~ComEndEffectorHold() override;
    bool live(int index) const;
    int index() const { return index_; }
    void clear();
signals:
    void pressed(int index);
    void released();
private:
    bool eventFilter(QObject* object, QEvent* event) override;
    void release();
    std::array<QPointer<QPushButton>, 4> buttons_;
    QTimer timer_;
    QElapsedTimer sinceCheck_, sincePress_;
    int index_ = -1;
};
