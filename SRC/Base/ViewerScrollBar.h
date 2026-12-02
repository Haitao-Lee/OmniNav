#pragma once

#include <QScrollBar>
#include <QStyle>

// Only the paint changes: Qt still handles dragging, steps, wheel and keyboard input.
class ViewerScrollBar final : public QScrollBar {
public:
    explicit ViewerScrollBar(QWidget* parent = nullptr);
protected:
    void paintEvent(QPaintEvent* event) override;
    bool event(QEvent* event) override;
private:
    QStyle::SubControl hovered_ = QStyle::SC_None;
    bool keyboardFocus_ = false;
};
