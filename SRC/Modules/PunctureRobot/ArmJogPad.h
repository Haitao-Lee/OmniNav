#pragma once

#include "ManualJog.h"
#include <QObject>
#include <QPointer>
#include <QTimer>
#include <array>
#include <memory>

class QPushButton;

class ArmJogPad final : public QObject {
    Q_OBJECT
public:
    using Buttons = std::array<QPushButton*, 12>;  // + then - for X, Y, Z, Rx, Ry, Rz.
    template<class Form> static Buttons buttonsFor(const Form& ui) {
        return {ui.urXPlus_btn, ui.urXMinus_btn, ui.urYPlus_btn, ui.urYMinus_btn,
                ui.urZPlus_btn, ui.urZMinus_btn, ui.urXRotationPlus_btn, ui.urXRotationMinus_btn,
                ui.urYRotationPlus_btn, ui.urYRotationMinus_btn, ui.urZRotationPlus_btn, ui.urZRotationMinus_btn};
    }
    ArmJogPad(const Buttons& buttons, std::shared_ptr<ManualJog::Hold> hold, QObject* parent);
    ~ArmJogPad() override;
    void setAvailable(bool available);
    void resetConnection();
    void acknowledge(quint64 id);
    bool interlocked() const { return press_ != 0; }
signals:
    void changed();
    void released(quint64 id);
protected:
    bool eventFilter(QObject* object, QEvent* event) override;
private:
    void release();
    void updateButtons();
    std::array<QPointer<QPushButton>, 12> buttons_;
    std::shared_ptr<ManualJog::Hold> hold_;
    QPointer<QPushButton> down_;
    QTimer timer_;
    quint64 press_ = 0;
    bool available_ = false;
};
