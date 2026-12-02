#pragma once

#include "control_com_wire.h"
#include <QWidget>
#include <QElapsedTimer>
#include <QTimer>
#include <array>

class ComEndEffectorPort;
class ComEndEffectorHold;
class QCheckBox;
class QFrame;
class QGridLayout;
class QProgressBar;
class QScrollArea;
class QCloseEvent;
class QComboBox;
class QLabel;
class QPushButton;
class QSpinBox;
class QToolButton;
class QStackedLayout;
class QStackedWidget;
class QTabBar;

// Bench-only controller. It never issues commands to RobotWorker.
class ComEndEffectorWidget final : public QWidget {
    Q_OBJECT
public:
    explicit ComEndEffectorWidget(QWidget* parent, ComEndEffectorPort* port = nullptr);
    ~ComEndEffectorWidget() override;
    QSize minimumSizeHint() const override;
    bool navigationLocked() const;
    void leaveIdle();
    void explainLock();

signals:
    void navigationLockChanged(bool locked);

protected:
    void closeEvent(QCloseEvent* event) override;
    void showEvent(QShowEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    bool eventFilter(QObject* object, QEvent* event) override;

private:
    void refresh();
    void buildPanel();
    void reflow(int width);
    void arrangeJog(bool stacked);
    void badge(const QString& text, const char* tone);
    void clearReadout();
    void showReadout(const ComFrame& frame);
    void requestStart();
    void requestJog(int index);
    void queueMotion();
    void requestCancel();
    void connectPort();
    void drop(const QString& reason);
    void send(uint32_t op);
    void receive(const QByteArray& bytes);
    void handleReply(const ComFrame& frame);
    void updateButtons();
    void updatePlan();
    void setManualMode(bool manual);
    bool awaitingStartOrMoving() const;

    ComEndEffectorPort* m_port;
    QTimer m_poll;
    QTimer m_deadline;
    QElapsedTimer m_requestTime;
    ComDecoder m_decoder{};
    uint32_t m_pending = 0, m_token = 0, m_seq = 0, m_tick = 0;
    bool m_verified = false, m_running = false, m_owned = false, m_otherOwner = false;
    bool m_cancelQueued = false, m_startQueued = false, m_session = false, m_uncertain = false;
    bool m_lastLock = false, m_scanned = false;
    bool m_capsKnown = false, m_hasJog = false;
    bool m_manualMode = true;
    int m_jogTarget = -1;
    std::array<uint32_t, 6> m_runPlan{};
    QComboBox* m_ports;
    std::array<QSpinBox*, 6> m_parameters;
    QLabel* m_plan;
    QWidget* m_planSummary;
    QLabel* m_planStops;
    QLabel* m_planStroke;
    QLabel* m_status;
    QLabel* m_progress;
    QLabel* m_badge;
    QLabel* m_reference;
    QLabel* m_axis;
    QLabel* m_cycle;
    QLabel* m_screw;
    QLabel* m_belt;
    QProgressBar* m_meter;
    QScrollArea* m_scroll;
    QWidget* m_editor;
    QLabel* m_jogHelp;
    QLabel* m_commandHint;
    QTabBar* m_mode;
    QWidget* m_reviewPage;
    std::array<QWidget*, 2> m_axisLabels{};
    QGridLayout* m_commandGrid;
    QWidget* m_commandDeck;
    QFrame* m_actionRule;
    int m_axisWidth = 0, m_inlineWidth = 0, m_stackedJog = -1;
    QStackedWidget* m_primaryAction;
    QLabel* m_screwCaption;
    QLabel* m_beltCaption;
    QFrame* m_divider;
    QStackedLayout* m_confirmationRow;
    QToolButton* m_settings;
    std::array<QPushButton*, 4> m_jogButtons{};
    ComEndEffectorHold* m_hold = nullptr;
    QGridLayout* m_inputs;
    std::array<QLabel*, 6> m_captions;
    std::array<int, 2> m_columnNeeds{};
    bool m_measureInputs = true;
    QWidget* m_sequence;
    QWidget* m_feedback;
    QGridLayout* m_cards;
    int m_wide = -1;
    QCheckBox* m_confirm;
    QPushButton* m_connect;
    QPushButton* m_refresh;
    QPushButton* m_start;
    QPushButton* m_cancel;
    QWidget* m_ackRow;
    QPushButton* m_ackStop;
};
