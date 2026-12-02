#pragma once

#include <QPointer>
#include <QTabWidget>

class ComEndEffectorPort;
class ComEndEffectorWidget;
class QComboBox;
class QSplitter;

// Both pages live in the existing module sidebar. Changing tabs never creates a window.
class ComEndEffectorWorkspace final : public QTabWidget {
    Q_OBJECT
public:
    ComEndEffectorWorkspace(QWidget* arm, QWidget* parent, ComEndEffectorPort* port = nullptr);
    QSize minimumSizeHint() const override;
    void setArmLinkBusy(bool busy);
    void selectBench();
    bool leaveModule();
    bool locked() const;
    ComEndEffectorWidget* bench() const { return m_bench; }
signals:
    void navigationLockChanged(bool locked);
private:
    void syncTabs();
    ComEndEffectorWidget* m_bench;
    bool m_armBusy = false;
};

class ComEndEffectorHostGuard final : public QObject {
public:
    ComEndEffectorHostGuard(ComEndEffectorWorkspace* pages, QWidget* host,
        QComboBox* modules, const QList<QWidget*>& actions, QSplitter* columns, QSplitter* rows);
    bool allowModule(const QString& module);
protected:
    bool eventFilter(QObject* object, QEvent* event) override;
private:
    void setLocked(bool locked);
    QPointer<ComEndEffectorWorkspace> m_pages;
    QPointer<QWidget> m_host;
    QPointer<QComboBox> m_modules;
    QList<QPointer<QWidget>> m_controls;
    QList<bool> m_enabled;
    QPointer<QSplitter> m_columns, m_rows;
    int m_minWidth = 0, m_minHeight = 0;
    bool m_leftCollapsible = true, m_bodyCollapsible = true, m_locked = false;
};
