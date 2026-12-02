#pragma once

#include <QComboBox>
#include <QPointer>
#include <QPushButton>

namespace ModuleShortcuts {
// A shortcut uses the same guarded selector as a manual module switch.
// It never clicks a target button or connects to a device.
inline void bind(QPushButton* button, QComboBox* selector, QString module,
                 QString action, QWidget* focus = nullptr) {
    const bool available = selector->findText(module) >= 0;
    button->setCheckable(false);
    button->setEnabled(available);
    button->setAccessibleName(action);
    button->setToolTip(available ? action :
        QObject::tr("%1 (module not loaded)").arg(action));
    QObject::connect(button, &QPushButton::clicked, selector,
        [selector, module, focus = QPointer<QWidget>(focus)] {
            const int index = selector->findText(module);
            if (index < 0 || !selector->isEnabled()) return;
            selector->setCurrentIndex(index);
            if (selector->currentIndex() == index && focus && focus->isVisible() && focus->isEnabled())
                focus->setFocus(Qt::OtherFocusReason);
        });
}
}
