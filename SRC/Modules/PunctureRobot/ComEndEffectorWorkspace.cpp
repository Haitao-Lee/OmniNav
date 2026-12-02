#include "ComEndEffectorWorkspace.h"
#include "ComEndEffectorWidget.h"
#include "UiTheme.h"

#include <QCloseEvent>
#include <QComboBox>
#include <QSignalBlocker>
#include <QSplitter>
#include <QTabBar>

ComEndEffectorWorkspace::ComEndEffectorWorkspace(QWidget* arm, QWidget* parent, ComEndEffectorPort* port)
    : QTabWidget(parent), m_bench(new ComEndEffectorWidget(this, port)) {
    setObjectName("robotControlPages");
    setDocumentMode(true);
    setStyleSheet("QTabWidget::pane {border:none; background:#323232;}");
    tabBar()->setExpanding(true);
    UiTheme::field(tabBar());
    addTab(arm, "Robot arm");
    addTab(m_bench, "End effector");
    setTabToolTip(1, "Independent COM control. Disconnect the robot arm to use this page.");
    connect(m_bench, &ComEndEffectorWidget::navigationLockChanged, this, [this](bool locked) {
        syncTabs();
        emit navigationLockChanged(locked);
    });
    connect(this, &QTabWidget::currentChanged, this, [this](int index) {
        if (locked() && index != 1) { selectBench(); return; }
        if (m_armBusy && index == 1 && !locked()) { setCurrentIndex(0); return; }
        if (index == 0) m_bench->leaveIdle();
        updateGeometry();
    });
}

QSize ComEndEffectorWorkspace::minimumSizeHint() const {
    if (currentIndex() != 1) return QTabWidget::minimumSizeHint();
    // QTabWidget normally includes the hidden arm page's minimum in the sidebar width.
    const QSize page = m_bench->minimumSizeHint(), tabs = tabBar()->sizeHint();
    return {qMax(page.width(), tabs.width()), page.height() + tabs.height()};
}

bool ComEndEffectorWorkspace::locked() const { return m_bench->navigationLocked(); }

void ComEndEffectorWorkspace::syncTabs() {
    const bool pinned = locked();
    setTabEnabled(1, pinned || !m_armBusy);
    if (pinned) setCurrentIndex(1);
    setTabEnabled(0, !pinned);
    if (!pinned && m_armBusy) setCurrentIndex(0);
}

void ComEndEffectorWorkspace::setArmLinkBusy(bool busy) {
    m_armBusy = busy;
    syncTabs();
}

void ComEndEffectorWorkspace::selectBench() {
    if (!m_armBusy || locked()) setCurrentIndex(1);
}

bool ComEndEffectorWorkspace::leaveModule() {
    if (locked()) {
        selectBench();
        m_bench->explainLock();
        return false;
    }
    m_bench->leaveIdle();
    return true;
}

ComEndEffectorHostGuard::ComEndEffectorHostGuard(ComEndEffectorWorkspace* pages, QWidget* host,
    QComboBox* modules, const QList<QWidget*>& actions, QSplitter* columns, QSplitter* rows)
    : QObject(host), m_pages(pages), m_host(host), m_modules(modules), m_columns(columns), m_rows(rows) {
    m_controls.append(modules);
    for (auto* action : actions) m_controls.append(action);
    host->installEventFilter(this);
    connect(pages, &ComEndEffectorWorkspace::navigationLockChanged, this,
        &ComEndEffectorHostGuard::setLocked);
    connect(pages, &QObject::destroyed, this, [this] { setLocked(false); });
}

void ComEndEffectorHostGuard::setLocked(bool locked) {
    if (locked == m_locked) return;
    m_locked = locked;
    if (locked) {
        m_enabled.clear();
        for (const auto& w : m_controls) {
            m_enabled.append(w && w->isEnabled());
            if (w) w->setEnabled(false);
        }
        if (m_columns && m_columns->count() > 0) {
            m_leftCollapsible = m_columns->isCollapsible(0);
            m_minWidth = m_columns->widget(0)->minimumWidth();
            m_columns->widget(0)->setMinimumWidth(qMax(265, m_minWidth));
            m_columns->setCollapsible(0, false);
        }
        if (m_rows && m_rows->count() > 1) {
            m_bodyCollapsible = m_rows->isCollapsible(1);
            m_minHeight = m_rows->widget(1)->minimumHeight();
            m_rows->widget(1)->setMinimumHeight(qMax(335, m_minHeight));
            m_rows->setCollapsible(1, false);
        }
    } else {
        for (int i = 0; i < m_controls.size(); ++i) {
            if (m_controls[i]) m_controls[i]->setEnabled(m_enabled.value(i));
        }
        if (m_columns && m_columns->count() > 0) {
            m_columns->widget(0)->setMinimumWidth(m_minWidth);
            m_columns->setCollapsible(0, m_leftCollapsible);
        }
        if (m_rows && m_rows->count() > 1) {
            m_rows->widget(1)->setMinimumHeight(m_minHeight);
            m_rows->setCollapsible(1, m_bodyCollapsible);
        }
    }
}

bool ComEndEffectorHostGuard::allowModule(const QString& module) {
    if (!m_pages || module == "PunctureRobot" || m_pages->leaveModule()) return true;
    if (m_modules) {
        QSignalBlocker block(m_modules);
        m_modules->setCurrentText("PunctureRobot");
    }
    return false;
}

bool ComEndEffectorHostGuard::eventFilter(QObject* object, QEvent* event) {
    if (object == m_host && event->type() == QEvent::Close && m_pages && m_pages->locked()) {
        m_pages->leaveModule();
        static_cast<QCloseEvent*>(event)->ignore();
        return true;
    }
    return QObject::eventFilter(object, event);
}
