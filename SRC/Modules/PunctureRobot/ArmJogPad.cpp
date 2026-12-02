#include "ArmJogPad.h"
#include <QApplication>
#include <QMouseEvent>
#include <QPushButton>

ArmJogPad::ArmJogPad(const Buttons& buttons, std::shared_ptr<ManualJog::Hold> hold, QObject* parent)
    : QObject(parent), hold_(std::move(hold)) {
    for (size_t i = 0; i < buttons.size(); ++i) {
        auto* b = buttons[i];
        buttons_[i] = b;
        b->setAutoRepeat(false);
        b->setToolTip(i < 6 ? "Hold to translate along a base axis. Release to stop; re-press after 2 s." :
            "Hold to rotate about a base axis through the active TCP. Release to stop; re-press after 2 s.");
    }
    updateButtons();
    timer_.setTimerType(Qt::PreciseTimer);
    timer_.setInterval(25);
    connect(&timer_, &QTimer::timeout, this, [this] {
        if (!down_ || !down_->isVisible() || !down_->isEnabled() || !down_->isDown() ||
            down_->window() != QApplication::activeWindow() || QApplication::activeModalWidget() ||
            !(QApplication::mouseButtons() & Qt::LeftButton) || !hold_->renew(press_, ManualJog::now()))
            release();
    });
    qApp->installEventFilter(this);
}

ArmJogPad::~ArmJogPad() {
    qApp->removeEventFilter(this);
    hold_->clear();
}

void ArmJogPad::updateButtons() {
    for (const auto& b : buttons_)
        if (b) b->setEnabled(available_ && (!press_ || down_ == b));
}

void ArmJogPad::setAvailable(bool available) {
    available_ = available;
    if (!available) release();
    updateButtons();
}

void ArmJogPad::resetConnection() {
    setAvailable(false);
    press_ = 0;
    hold_->clear();
}

void ArmJogPad::acknowledge(quint64 id) {
    if (id != press_ || down_) return;
    press_ = 0;
    updateButtons();
}

void ArmJogPad::release() {
    if (!timer_.isActive()) return;
    timer_.stop();
    hold_->clear();
    auto b = down_;
    down_.clear();
    if (b) b->setDown(false);
    updateButtons();
    emit released(press_);
}

bool ArmJogPad::eventFilter(QObject* object, QEvent* event) {
    const auto type = event->type();
    if (down_) {
        const bool own = object == down_.data();
        auto* w = qobject_cast<QWidget*>(object);
        if ((type == QEvent::MouseButtonRelease && static_cast<QMouseEvent*>(event)->button() == Qt::LeftButton) ||
            type == QEvent::ApplicationDeactivate || (type == QEvent::WindowDeactivate && w == down_->window()) ||
            (type == QEvent::Show && w && (w->isModal() || w->windowType() == Qt::Popup)) ||
            ((type == QEvent::Hide || type == QEvent::Close) && w && (own || w->isAncestorOf(down_))) ||
            (own && (type == QEvent::FocusOut || type == QEvent::Leave || type == QEvent::UngrabMouse ||
                     (type == QEvent::EnabledChange && !down_->isEnabled()) ||
                     (type == QEvent::MouseMove && !down_->rect().contains(static_cast<QMouseEvent*>(event)->pos())))))
            release();
    }
    if (type == QEvent::MouseButtonPress && !press_ && available_ && !QApplication::activeModalWidget()) {
        const auto* mouse = static_cast<QMouseEvent*>(event);
        for (int i = 0; i < static_cast<int>(buttons_.size()); ++i) {
            auto b = buttons_[i];
            if (!b || object != b.data() || !b->isEnabled() || !b->isVisible() ||
                b->window() != QApplication::activeWindow() || mouse->buttons() != Qt::LeftButton ||
                mouse->button() != Qt::LeftButton || !b->rect().contains(mouse->pos())) continue;
            press_ = hold_->press(i / 2, i % 2 ? -1 : 1, ManualJog::now());
            if (!press_) break;
            down_ = b;
            timer_.start();
            updateButtons();
            emit changed();
            break;
        }
    }
    return false;
}
