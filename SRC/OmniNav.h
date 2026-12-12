#pragma once

#include <QtWidgets/QMainWindow>
#include <array>
#include <vector>
#include <memory> 
#include <QVector>
#include <QJsonObject>
#include <unordered_map>
#include <QColor>
#include <QElapsedTimer>
#include "Base/Base.h"
#include "BaseModule.h"
#include "DataManager.h" 
#include "OpticalNavigation.h"

class vtkPlane;
class vtkCutter;
#ifdef OMNINAV_ENABLE_COM_EFFECTOR
class ComEndEffectorHostGuard;
#endif

class OmniNav : public Base
{
    Q_OBJECT

public:
    OmniNav();
    ~OmniNav() override;

    OmniNav(const OmniNav&) = delete;
    OmniNav& operator=(const OmniNav&) = delete;

    void init() override;
    bool saveWorkspace(const QString& path, QString& error);
    bool openWorkspace(const QString& path, QString& error);

    template <typename T>
    std::shared_ptr<T> getModule() {
        for (auto& kv : m_Modules) {
            auto casted = std::dynamic_pointer_cast<T>(kv.second);
            if (casted) return casted;
        }
        return nullptr;
    }

private:
    QJsonObject m_config;
#ifdef OMNINAV_ENABLE_COM_EFFECTOR
    ComEndEffectorHostGuard* m_comGuard = nullptr;
#endif
    std::unordered_map<QString, std::shared_ptr<BaseModule>> m_Modules;
    void loadConfig();
    void addModule();
    void createActions();
    void setupElectromagneticNavigation();
    void chooseWorkspaceSave();
    void showDisplaySettings();
    void setDisplayColors(const QColor& top, const QColor& bottom);
    void bindOpacityVolume(vtkVolume* volume);
    void applyVolumeOpacity();
    // Fail closed across pending, connected, and uncertain-disconnect states. Only a new
    // window clears this latch. Workspace restore never probes or disconnects a device.
    bool m_workspaceHardwareUsed = false;
    bool m_quietSelectorRefresh = false;
    vtkSmartPointer<vtkVolume> m_opacityVolume;
    vtkSmartPointer<vtkPiecewiseFunction> m_originalOpacity, m_scaledOpacity;

    // Double-click detection for coordinate picking
    QElapsedTimer m_lastClickTime[4];
    static constexpr int DOUBLE_CLICK_MS = 300;
    bool isDoubleClick(int viewIndex);
    bool filterPaintInput(QObject* watched, QEvent* event);
    bool handlePaintMouse(int viewIdx, const QPointF& localPosition);
    int m_paintStrokeView = -1;
    std::array<vtkSmartPointer<vtkCellPicker>, 4> m_paintPickers;
    std::unique_ptr<QObject> m_paintInput;

    // Measure state
    bool m_measureActive = false;
    int m_measureSign = 0;
    double m_measurePos[2][3] = {{0,0,0},{0,0,0}};
    vtkSmartPointer<vtkActor> m_measureActors[2];
    vtkSmartPointer<vtkActor> m_measureLineActor;

    // Project state
    bool m_projectActive = false;

    // Threshold overlay state
    bool m_thresholdOverlayActive = false;

    // Location mode state
    bool m_locationActive = false;

    // Slice planes state
    bool m_slicePlanesActive = false;
    vtkSmartPointer<vtkImageActor> m_slicePlaneActors[3];

    struct ProjectPipeline {
        vtkSmartPointer<vtkPlane> plane;
        vtkSmartPointer<vtkCutter> cutter;
        vtkSmartPointer<vtkTransform> cachedTransform;
        vtkSmartPointer<vtkMatrix4x4> rotScaleMatrix;
        vtkSmartPointer<vtkActor> actor;
        Model3D* sourceMesh;       // Pointer to source mesh (for visibility check)
        int contourRendererIdx;    // 0=Axial, 2=Coronal, 3=Sagittal
        int normalAxis;            // 0=X(Sagittal), 1=Y(Coronal), 2=Z(Axial)
        double lastOrigin[3];
    };
    std::vector<ProjectPipeline> m_projectPipelines;

    void initProjectPipelines();
    void clearProjectPipelines();
    void updateProjectSlice();
    void syncContourAppearance();
    void updateContourClipping(int view);
    void updateSliceByLeftClicking0(vtkObject* caller, unsigned long eventId, void* callData);
    void updateSliceByLeftClicking1(vtkObject* caller, unsigned long eventId, void* callData);
    void updateSliceByRightClicking1(vtkObject* caller, unsigned long eventId, void* callData);
    void updateSliceByLeftClicking2(vtkObject* caller, unsigned long eventId, void* callData);
    void updateSliceByLeftClicking3(vtkObject* caller, unsigned long eventId, void* callData);

private slots:
    void noteWorkspaceDeviceUse() { m_workspaceHardwareUsed = true; }
    void onModuleSelectionChanged(const QString &moduleName); 
    void on3DColorChanged(QColor top, QColor bottom);
    void onAddImage(Image* img, int row, int last = -1);
    void onDeleteImage(Image* img);
    void onAddMesh(Model3D* Mesh);
    void onDeleteMesh(Model3D* Mesh);
    void onAddLandmark(Landmark* Landmark);
    void onDeleteLandmark(Landmark* landmark);
    void onAddTool(Tool* tool);
    void onDeleteTool(Tool* tool);
    void onAddTransform(OmniTransform* transform);
    void onDeleteTransform(OmniTransform* transform);
    void onChangeVolumeVisualState(bool state);
    void onUpdateSlice(int view_num);
    void onUpdate3DOpacity();
    void onUpdateInfo2OpticalNavigation();
    void onUpdateInfo2PunctureRobot();
    void onUpdateNavigationInfo2DataManager(const QVector<TrackedTool>& tools);
    void onOpenFiles();
    void onOpenFolder();
    void onStopTracking();

    // Measure
    void onMeasureToggled(bool on);
    void updateMeasurePoint(double x, double y, double z);

    // Project
    void onProjectToggled(bool on);

    // Threshold
    void onThresholdToggled(bool on);

    // Location
    void onLocationToggled(bool on);

    // Slice Planes
    void onSlicePlanesToggled(bool on);
    void updateSlicePlanes();

    // Paint Tool
    void onPaintToggled(bool on);

    // Reset Camera
    void onResetCamera();
};
