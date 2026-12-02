#include "ComEndEffectorHold.h"
#include "control_com_wire.h"
#include <QApplication>
#include <QMouseEvent>
#include <QPushButton>

ComEndEffectorHold::ComEndEffectorHold(const std::array<QPushButton*, 4>& buttons, QObject* parent)
    : QObject(parent) {
    for (int i = 0; i < 4; ++i) buttons_[i] = buttons[i];
    timer_.setInterval(30);
    timer_.setTimerType(Qt::PreciseTimer);
    connect(&timer_, &QTimer::timeout, this, [this] {
        if (!live(index_)) release();
        else sinceCheck_.restart();
    });
    qApp->installEventFilter(this);
}

ComEndEffectorHold::~ComEndEffectorHold() { qApp->removeEventFilter(this); }

bool ComEndEffectorHold::live(int index) const {
    if (index < 0 || index != index_ || !buttons_[index] ||
        sinceCheck_.elapsed() >= 150 || sincePress_.elapsed() >= COM_JOG_MAX_MS) return false;
    auto* b = buttons_[index].data();
    return b->isDown() && b->isEnabled() && b->isVisible() && b->window() == QApplication::activeWindow() &&
        !QApplication::activeModalWidget() && QApplication::mouseButtons() == Qt::LeftButton;
}

void ComEndEffectorHold::clear() {
    if (index_ < 0) return;
    const auto button = buttons_[index_];
    index_ = -1;
    timer_.stop();
    if (button) button->setDown(false);
}

void ComEndEffectorHold::release() {
    if (index_ < 0) return;
    clear();
    emit released();
}

bool ComEndEffectorHold::eventFilter(QObject* object, QEvent* e) {
    const auto type = e->type();
    if (index_ >= 0) {
        auto* b = buttons_[index_].data();
        auto* w = qobject_cast<QWidget*>(object);
        if (!b || type == QEvent::ApplicationDeactivate ||
            (type == QEvent::MouseButtonRelease && static_cast<QMouseEvent*>(e)->button() == Qt::LeftButton) ||
            (type == QEvent::MouseButtonPress && static_cast<QMouseEvent*>(e)->buttons() != Qt::LeftButton) ||
            (type == QEvent::WindowDeactivate && w == b->window()) ||
            (type == QEvent::Show && w && (w->isModal() || w->windowType() == Qt::Popup)) ||
            ((type == QEvent::Hide || type == QEvent::Close) && w && (w == b || w->isAncestorOf(b))) ||
            (w == b && (type == QEvent::FocusOut || type == QEvent::Leave || type == QEvent::UngrabMouse ||
                (type == QEvent::MouseMove && !b->rect().contains(static_cast<QMouseEvent*>(e)->pos()))))) release();
    }
    if (index_ < 0 && type == QEvent::MouseButtonPress && !QApplication::activeModalWidget()) {
        const auto* mouse = static_cast<QMouseEvent*>(e);
        for (int i = 0; i < 4; ++i) {
            auto* b = buttons_[i].data();
            if (!b || object != b || !b->isEnabled() || !b->isVisible() ||
                b->window() != QApplication::activeWindow() || mouse->button() != Qt::LeftButton ||
                mouse->buttons() != Qt::LeftButton || !b->rect().contains(mouse->pos())) continue;
            index_ = i;
            b->setDown(true);
            sincePress_.start();
            sinceCheck_.start();
            timer_.start();
            emit pressed(i);
            break;
        }
    }
    return false;
}
