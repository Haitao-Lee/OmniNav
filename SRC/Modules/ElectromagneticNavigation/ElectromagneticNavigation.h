#pragma once

#include "BaseModule.h"
#include "EmNavigationMath.h"
#include "EmTrackingFeed.h"
#include "ui_OpticalNavigation.h"

#include <QElapsedTimer>
#include <functional>
#include <optional>

class QCheckBox;
class QLineEdit;

class ElectromagneticNavigation final : public BaseModule {
    Q_OBJECT

public:
    struct Targets {
        const void* image = nullptr;
        QString group;
        std::vector<Eigen::Vector3d> points;
    };

    explicit ElectromagneticNavigation(QWidget* parent = nullptr);
    QWidget* getCentralwidget() override { return ui.centralwidget; }
    Ui::OpticalNavigationClass& getUi() { return ui; }
    void init() override;
    void setTargetSource(std::function<Targets(const QString&)> targetSource);
    void updateTargetGroups(const QStringList& groups);
    void validateTargets();

signals:
    void hardwareConnectionRequested();
    void tipMoved(double x, double y, double z, bool demo);
    void tipHidden();

private:
    using State = EmNavigation::TrackingFeed::State;
    static constexpr int kPivotSamples = 40;
    void setupForm();
    void connectClicked();
    void trackClicked();
    void updateControls();
    void updateHandles(const QVector<int>& handles);
    void receiveFrame(const EmNavigation::Frame& frame);
    void simulate();
    void resetMeasurements();
    void resetPairs();
    void loseFrame(const QString& status);
    void calibrationClicked();
    void capture();
    void registerPoints();
    void showTip();
    State state() const;
    bool demo() const;
    bool fresh() const;

    Ui::OpticalNavigationClass ui;
    EmNavigation::TrackingFeed m_feed;
    QTimer m_demoClock, m_expiry;
    QElapsedTimer m_freshness;
    State m_demoState = State::Offline;
    quint32 m_demoFrame = 0;
    quint32 m_lastFrame = 0;
    quint32 m_sampleFrame = 0;
    bool m_haveFrame = false;
    bool m_haveSample = false;
    bool m_calibrating = false;
    Eigen::Isometry3d m_referenceFromProbe = Eigen::Isometry3d::Identity();

    std::vector<Eigen::Isometry3d> m_pivotPoses;
    std::optional<EmNavigation::PivotFit> m_pivot;
    std::optional<EmNavigation::RigidFit> m_registration;
    Targets m_targets;
    std::vector<Eigen::Vector3d> m_samples;
    std::function<Targets(const QString&)> m_targetSource;

    QComboBox* m_source = nullptr;
    QLineEdit* m_address = nullptr;
    QCheckBox* m_confirm6D = nullptr;
    QCheckBox* m_showTip = nullptr;
    QPushButton* m_clear = nullptr;
    QLabel *m_linkInfo = nullptr, *m_live = nullptr, *m_pairs = nullptr;
    QLabel *m_fitInfo = nullptr, *m_calInfo = nullptr;
    quint16 m_port = 8765;
};
