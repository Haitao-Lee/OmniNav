#include "UiTheme.h"
#include "OmniNav.h"
#include "WorkspaceActions.h"
#include "ModuleShortcuts.h"
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QGridLayout>
#include <QScopedValueRollback>
#include <optional>
#include <QStandardPaths>
#include <QSpinBox>
#include <QColorDialog>
#include <QCloseEvent>
#include <QMouseEvent>
#include <QApplication>
#include <functional>
#include <vtkPropCollection.h>
#include <QMessageBox>
#include <QJsonDocument>
#include <QJsonArray>
#include <QJsonObject>
#include <QSignalBlocker>
#include <QSet>
#include <QDebug>
#include <vtkVolumeCollection.h>
#include <vtkImageActor.h>
#include <vtkImageMapper3D.h>
#include <QFile>
#include <QCoreApplication>
#include "DataManager.h"
#include "PunctureRobot.h"
#ifdef OMNINAV_ENABLE_COM_EFFECTOR
#include "ComEndEffectorWorkspace.h"
#endif
#include "OpticalNavigation.h"
#include "Tool.h"
#include "ElectromagneticNavigation.h"
#include <map>
#include <vtkMatrix4x4.h>
#include "VisualizationUtils.h"
#include <vtkSTLWriter.h>
#include <vtkSphereSource.h>
#include <vtkLineSource.h>
#include <vtkPolyDataMapper.h>
#include <vtkProperty.h>
#include <vtkActor.h>
#include <vtkCellPicker.h>
#include <vtkPlane.h>
#include <vtkCutter.h>
#include <vtkCompositePolyDataMapper.h>
#include "GeometryUtils.h"
#include <cmath>

OmniNav::OmniNav()
{
    loadConfig();
    addModule();
    init();
    createActions();
}

OmniNav::~OmniNav()
{
    m_Modules.clear();
}

void OmniNav::init()
{
    auto dataManager = getModule<DataManager>();

    if (!dataManager) return;

    // Base has already resolved and validated the display configuration.
    const auto* top = m_renderers[VIEW3D]->GetBackground2();
    const auto* bottom = m_renderers[VIEW3D]->GetBackground();
    const QColor topColor = QColor::fromRgbF(top[0], top[1], top[2]);
    const QColor botColor = QColor::fromRgbF(bottom[0], bottom[1], bottom[2]);

    dataManager->setTop3DColor(topColor);
    dataManager->setBottom3DColor(botColor);

    UiTheme::swatch(dataManager->getUi().color3D_btn_top, topColor);
    UiTheme::swatch(dataManager->getUi().color3D_btn_bot, botColor);

    on3DColorChanged(topColor, botColor);
}

void OmniNav::loadConfig()
{
    QString path = QCoreApplication::applicationDirPath() + "/OmniNav_config.json";
    QFile file(path);

    if (file.open(QIODevice::ReadOnly)) {
        QByteArray data = file.readAll();
        QJsonDocument doc = QJsonDocument::fromJson(data);
        
        if (doc.isObject()) {
            m_config = doc.object();
        }
        file.close();
    } else {
        qWarning() << "Failed to load config file:" << path;
    }
}

void OmniNav::addModule()
{
    m_Modules.insert({ "Welcome to OmniNavigator", std::make_shared<BaseModule>() });    
    onModuleSelectionChanged("Welcome to OmniNavigator");
    
    if (!m_config.contains("modules")) {
        qWarning() << "Config JSON missing 'modules' array.";
        return;
    }

    QJsonArray modulesArray = m_config["modules"].toArray();

    for (const QJsonValue &value : modulesArray) {
        QString moduleName = value.toString();

        if (m_Modules.contains(moduleName)) {
            continue;
        }

        std::shared_ptr<BaseModule> module = nullptr;

        if (moduleName == "DataManager") {
            module = std::make_shared<DataManager>();
        }
        else if (moduleName == "OpticalNavigation") {
            module = std::make_shared<OpticalNavigation>();
        }
        else if (moduleName == "ElectromagneticNavigation") {
            module = std::make_shared<ElectromagneticNavigation>();
        }
        else if (moduleName == "PunctureRobot") {
            module = std::make_shared<PunctureRobot>();
        }
        else {
            qWarning() << "Unknown module name:" << moduleName;
            continue;
        }

        m_Modules.insert({ moduleName, module });

        ui.modules_cbb->addItem(moduleName);
    }
}

bool OmniNav::isDoubleClick(int viewIndex)
{
    if (viewIndex < 0 || viewIndex >= 4) return false;

    qint64 elapsed = m_lastClickTime[viewIndex].isValid()
        ? m_lastClickTime[viewIndex].elapsed()
        : DOUBLE_CLICK_MS + 1;  // First click is always single

    m_lastClickTime[viewIndex].start();

    return (elapsed < DOUBLE_CLICK_MS);
}


void OmniNav::createActions()
{
#ifdef OMNINAV_ENABLE_COM_EFFECTOR
    if (auto robot = getModule<PunctureRobot>()) {
        m_comGuard = new ComEndEffectorHostGuard(robot->controlPages(), this, ui.modules_cbb,
            {ui.file_btn, ui.folder_btn, ui.save_btn, ui.setting_btn}, oper_vis_hsplitter, whole_vsplitter);
    }
#endif
    connect(ui.modules_cbb, &QComboBox::currentTextChanged, this, &OmniNav::onModuleSelectionChanged);
    connect(ui.file_btn, &QPushButton::clicked, this, &OmniNav::onOpenFiles);
    connect(ui.folder_btn, &QPushButton::clicked, this, &OmniNav::onOpenFolder);
    ui.file_btn->setToolTip(tr("Open a workspace or import a data file"));
    ui.save_btn->setAccessibleName(tr("Save workspace"));
    ui.save_btn->setToolTip(tr("Save workspace: images, meshes, landmarks and display settings (no hardware)"));
    ui.setting_btn->setAccessibleName(tr("Display settings"));
    ui.setting_btn->setToolTip(tr("Display settings: layout, background and volume opacity"));
    connect(ui.save_btn, &QPushButton::clicked, this, &OmniNav::chooseWorkspaceSave);
    connect(ui.setting_btn, &QPushButton::clicked, this, &OmniNav::showDisplaySettings);
    auto* opacity = m_uiDisplays[VIEW3D]->getUi().scrollbar;
    opacity->setAccessibleName(tr("3D volume opacity"));
    opacity->setRange(0, 100);
    opacity->setValue(100);
    bindOpacityVolume(nullptr);

    connect(m_uiDisplays[0]->getUi().scrollbar, &QSlider::valueChanged, this, [this](int value) { this->onUpdateSlice(0); });
    connect(m_uiDisplays[1]->getUi().scrollbar, &QSlider::valueChanged, this, &OmniNav::onUpdate3DOpacity);
    connect(m_uiDisplays[2]->getUi().scrollbar, &QSlider::valueChanged, this, [this](int value) { this->onUpdateSlice(2); });
    connect(m_uiDisplays[3]->getUi().scrollbar, &QSlider::valueChanged, this, [this](int value) { this->onUpdateSlice(3); });

    for (int i = 0; i < m_irens.size(); ++i)
    {
        if (!m_irens[i]) continue;

        if (i == 0) {
            // Axial: single-click to rotate, double-click to pick coordinates
            vtkNew<vtkCallbackCommand> callback;
            callback->SetClientData(this);
            callback->SetCallback([](vtkObject* caller, unsigned long eventId, void* clientData, void* callData){
                auto* self = static_cast<OmniNav*>(clientData);
                if (self->isDoubleClick(0)) {
                    self->updateSliceByLeftClicking0(caller, eventId, callData);
                }
            });
            m_irens[i]->AddObserver(vtkCommand::LeftButtonPressEvent, callback);
        }
        else if (i == 1) {
            // 3D view: single-click for rotation, double-click for picking, right-click for measurement
            vtkNew<vtkCallbackCommand> callbackL;
            callbackL->SetClientData(this);
            callbackL->SetCallback([](vtkObject* caller, unsigned long eventId, void* clientData, void* callData){
                auto* self = static_cast<OmniNav*>(clientData);
                if (self->isDoubleClick(1)) {
                    self->updateSliceByLeftClicking1(caller, eventId, callData);
                }
            });
            m_irens[i]->AddObserver(vtkCommand::LeftButtonPressEvent, callbackL);

            vtkNew<vtkCallbackCommand> callbackR;
            callbackR->SetClientData(this);
            callbackR->SetCallback([](vtkObject* caller, unsigned long eventId, void* clientData, void* callData){
                static_cast<OmniNav*>(clientData)->updateSliceByRightClicking1(caller, eventId, callData);
            });
            m_irens[i]->AddObserver(vtkCommand::RightButtonPressEvent, callbackR);
        }
        else if (i == 2) {
            // Coronal: single-click to rotate, double-click to pick coordinates
            vtkNew<vtkCallbackCommand> callback;
            callback->SetClientData(this);
            callback->SetCallback([](vtkObject* caller, unsigned long eventId, void* clientData, void* callData){
                auto* self = static_cast<OmniNav*>(clientData);
                if (self->isDoubleClick(2)) {
                    self->updateSliceByLeftClicking2(caller, eventId, callData);
                }
            });
            m_irens[i]->AddObserver(vtkCommand::LeftButtonPressEvent, callback);
        }
        else if (i == 3) {
            // Sagittal: single-click to rotate, double-click to pick coordinates
            vtkNew<vtkCallbackCommand> callback;
            callback->SetClientData(this);
            callback->SetCallback([](vtkObject* caller, unsigned long eventId, void* clientData, void* callData){
                auto* self = static_cast<OmniNav*>(clientData);
                if (self->isDoubleClick(3)) {
                    self->updateSliceByLeftClicking3(caller, eventId, callData);
                }
            });
            m_irens[i]->AddObserver(vtkCommand::LeftButtonPressEvent, callback);
        }

    }

    auto dataManager = getModule<DataManager>();
    if (dataManager) {
        auto optical = getModule<OpticalNavigation>();
        ModuleShortcuts::bind(dataManager->getUi().callibration_btn, ui.modules_cbb,
            "OpticalNavigation", tr("Open optical tool calibration"),
            optical ? optical->getUi().probe_cali_cbb : nullptr);
        ModuleShortcuts::bind(dataManager->getUi().robotics_btn, ui.modules_cbb,
            "PunctureRobot", tr("Open robot controls (no connection or motion)"));
        connect(dataManager.get(), &DataManager::signalDataNamesChanged, this, [this] {
            QScopedValueRollback<bool> quiet(m_quietSelectorRefresh, true);
            onUpdateInfo2OpticalNavigation();
            onUpdateInfo2PunctureRobot();
        });
        connect(dataManager.get(), &DataManager::color3DChanged, this, &OmniNav::on3DColorChanged);
        connect(dataManager.get(), &DataManager::signalUpdateViews, this, [this]() {
            if (m_projectActive) syncContourAppearance();
            updateViews();
        });
        connect(dataManager.get(), &DataManager::signalUpdateSliceAppearance, this,
                [this](bool update3DSlicePlanes) {
            requestRender({AXIAL, CORNAL, SAGITA});
            if (update3DSlicePlanes && m_slicePlanesActive) requestRender({VIEW3D});
        });
        connect(dataManager.get(), &DataManager::signalUpdateVolumeAppearance, this,
                [this]() { applyVolumeOpacity(); requestRender({VIEW3D}); });
        connect(dataManager.get(), &DataManager::signalAddImage, this, &OmniNav::onAddImage);
        connect(dataManager.get(), &DataManager::signalDeleteImage, this, &OmniNav::onDeleteImage);
        connect(dataManager.get(), &DataManager::signalAddMesh, this, &OmniNav::onAddMesh);
        connect(dataManager.get(), &DataManager::signalDeleteMesh, this, &OmniNav::onDeleteMesh);
        connect(dataManager.get(), &DataManager::signalAddLandmark, this, &OmniNav::onAddLandmark);
        connect(dataManager.get(), &DataManager::signalDeleteLandmark, this, &OmniNav::onDeleteLandmark);
        connect(dataManager.get(), &DataManager::signalAddTool, this, &OmniNav::onAddTool);
        connect(dataManager.get(), &DataManager::signalDeleteTool, this, &OmniNav::onDeleteTool);
        connect(dataManager.get(), &DataManager::signalAddOmniTransform, this, &OmniNav::onAddTransform);
        connect(dataManager.get(), &DataManager::signalDeleteOmniTransform, this, &OmniNav::onDeleteTransform);
        connect(dataManager.get(), &DataManager::signalChangeVolumeVisualState, this, &OmniNav::onChangeVolumeVisualState);
        connect(dataManager.get(), &DataManager::signalMeasureToggled, this, &OmniNav::onMeasureToggled);
        connect(dataManager.get(), &DataManager::signalProjectToggled, this, &OmniNav::onProjectToggled);
        connect(dataManager.get(), &DataManager::signalThresholdToggled, this, &OmniNav::onThresholdToggled);
        connect(dataManager.get(), &DataManager::signalLocationToggled, this, &OmniNav::onLocationToggled);
        connect(dataManager.get(), &DataManager::signalSlicePlanesToggled, this, &OmniNav::onSlicePlanesToggled);
        connect(dataManager.get(), &DataManager::signalPaintToggled, this, &OmniNav::onPaintToggled);
        connect(dataManager.get(), &DataManager::signalResetCamera, this, &OmniNav::onResetCamera);
    }

    setupElectromagneticNavigation();
    auto opticalNavigation = getModule<OpticalNavigation>();
    if (opticalNavigation) {
        connect(opticalNavigation.get(), &OpticalNavigation::reqConnectDevice, this, &OmniNav::noteWorkspaceDeviceUse);
        connect(opticalNavigation.get(), &OpticalNavigation::reqStartCollecting, this, &OmniNav::noteWorkspaceDeviceUse);
        connect(opticalNavigation.get(), &OpticalNavigation::reqAddTools, this, &OmniNav::noteWorkspaceDeviceUse);
        connect(opticalNavigation.get(), &OpticalNavigation::signalAllToolsUpdated, this, &OmniNav::onUpdateNavigationInfo2DataManager);
        connect(opticalNavigation.get(), &OpticalNavigation::signalStopTracking, this, &OmniNav::onStopTracking);
        connect(opticalNavigation.get(), &OpticalNavigation::signalSamplingStatus, ui.visual_label, &QLabel::setText);
    }

    if (dataManager && opticalNavigation) {
        connect(opticalNavigation.get(), &OpticalNavigation::reqGetTools, [=](std::vector<Tool*>& tools){
            tools = dataManager->getTools(); 
        });

        connect(opticalNavigation.get(), &OpticalNavigation::reqAddLandmark, [=](QString name, double x, double y, double z){
            double coords[3] = {x, y, z};
            dataManager->addLandmark(coords, name.toStdString(), "IJK");
            updateViews();
        });

        connect(opticalNavigation.get(), &OpticalNavigation::reqGetLandmarks, [=](std::vector<Landmark*>& landmarks, QString pointSetName){
            landmarks.clear();
            const std::vector<Landmark*>& allLandmarks = dataManager->getLandmarks();
            
            for (auto lm : allLandmarks) {
                if (lm && QString::fromStdString(lm->getPointset()) == pointSetName) {
                    landmarks.push_back(lm);
                }
            }
        });

        connect(opticalNavigation.get(), &OpticalNavigation::reqLandmarksColorUpdate, [=](){
            QString inputPSName = opticalNavigation->getInputPointSetName();
            QString outputPSName = opticalNavigation->getOutputPointSetName();
            
            if (inputPSName.isEmpty() || outputPSName.isEmpty()) return;

            const std::vector<Landmark*>& allLandmarks = dataManager->getLandmarks();
            auto table = dataManager->getUi().landmark_tw;

            int countN = 0;
            for (auto lm : allLandmarks) {
                if (lm && QString::fromStdString(lm->getPointset()) == outputPSName) {
                    countN++;
                }
            }

            int currentInputIndex = 0;
            for (size_t i = 0; i < allLandmarks.size(); ++i) {
                Landmark* lm = allLandmarks[i];
                if (!lm) continue;

                if (QString::fromStdString(lm->getPointset()) != inputPSName) continue;

                currentInputIndex++;

                double color[3] = {1.0, 0.0, 0.0}; 

                if (currentInputIndex <= countN) {
                    color[0] = 0.0; color[1] = 1.0; color[2] = 0.0;
                } else if (currentInputIndex == countN + 1) {
                    color[0] = 1.0; color[1] = 1.0; color[2] = 0.0;
                }

                lm->setColor(color);

                if (i < table->rowCount()) {
                    QWidget* container = table->cellWidget(i, 2);
                    if (container) {
                        QPushButton* btn = container->findChild<QPushButton*>();
                        if (btn) {
                            UiTheme::swatch(btn, QColor::fromRgbF(color[0], color[1], color[2]));
                        }
                    }
                }
            }
            updateViews();
        });

        connect(opticalNavigation.get(), &OpticalNavigation::setToolRegisTransform, [=](QString name, Eigen::Matrix4d mat){
            auto toolCache = dataManager->getToolCache(); 
            if (toolCache.contains(name)) {
                vtkSmartPointer<vtkMatrix4x4> vtkMat = vtkSmartPointer<vtkMatrix4x4>::New();
                for (int r = 0; r < 4; ++r) {
                    for (int c = 0; c < 4; ++c) {
                        vtkMat->SetElement(r, c, mat(r, c));
                    }
                }
                Tool* tool = toolCache[name];
                if(tool) tool->setRegistrationMatrix(vtkMat);
                qDebug() << "Registration Matrix updated for tool:" << name;
            }
        });

        connect(opticalNavigation.get(), &OpticalNavigation::reqUpdateTransform, [=](QString name, Eigen::Matrix4d mat){
            dataManager->setOmniTransform(name, mat);
        });

        connect(opticalNavigation.get(), &OpticalNavigation::setToolCalibrationTransform, [=](QString name, Eigen::Matrix4d mat){
            auto toolCache = dataManager->getToolCache(); 
            if (toolCache.contains(name)) {
                vtkSmartPointer<vtkMatrix4x4> vtkMat = vtkSmartPointer<vtkMatrix4x4>::New();
                for (int r = 0; r < 4; ++r) {
                    for (int c = 0; c < 4; ++c) {
                        vtkMat->SetElement(r, c, mat(r, c));
                    }
                }
                Tool* tool = toolCache[name];
                if(tool) tool->setCalibrationMatrix(vtkMat);
                qDebug() << "Calibration Matrix updated for tool:" << name;
            }
        });
        
    }

    auto punctureRobot = getModule<PunctureRobot>();
    if (punctureRobot) {
        connect(punctureRobot.get(), &PunctureRobot::reqConnectRobot, this, &OmniNav::noteWorkspaceDeviceUse);
        connect(punctureRobot.get(), &PunctureRobot::reqConnectEndEffector, this, &OmniNav::noteWorkspaceDeviceUse);
        connect(punctureRobot.get(), &PunctureRobot::reqStartDynamicPuncture, this, &OmniNav::noteWorkspaceDeviceUse);
#ifdef OMNINAV_ENABLE_COM_EFFECTOR
        if (auto* pages=punctureRobot->controlPages()) {
            if (auto* link=pages->findChild<QPushButton*>("comConnect"))
                connect(link,&QPushButton::pressed,this,&OmniNav::noteWorkspaceDeviceUse);
            else noteWorkspaceDeviceUse(); // Unknown bench UI: cannot certify an offline session.
            connect(pages,&ComEndEffectorWorkspace::navigationLockChanged,this,[this](bool locked){ if(locked) noteWorkspaceDeviceUse(); });
        }
#endif
    }
    if (punctureRobot && opticalNavigation && dataManager) 
    {
        connect(opticalNavigation.get(), &OpticalNavigation::signalAllToolsUpdated, punctureRobot.get(), &PunctureRobot::onToolsUpdated);
        connect(punctureRobot.get(), &PunctureRobot::reqAdd3DTrajectory, this, [=](const double entry[3], const double target[3], QString pointSetName) {
            Eigen::Vector3d pStart(entry[0], entry[1], entry[2]);
            Eigen::Vector3d pEnd(target[0], target[1], target[2]);
            // if (dataManager->getUi().orientation_cbb->currentText() == "RAS") { 
            //     Eigen::Vector3d pStart(-entry[0], -entry[1], entry[2]);
            //     Eigen::Vector3d pEnd(-target[0], -target[1], target[2]);
            // }

            auto tubePoly = VisualizationUtils::getTubePolyData(pStart, pEnd, 2.0);
            QString fullPath = QCoreApplication::applicationDirPath() + "/" + pointSetName + ".stl";
            auto writer = vtkSmartPointer<vtkSTLWriter>::New();
            writer->SetFileName(fullPath.toStdString().c_str());
            writer->SetInputData(tubePoly);
            writer->Write();
            dataManager->add3Dmodel(fullPath.toStdString(), "IJK");
            updateViews();
        });

        connect(punctureRobot.get(), &PunctureRobot::reqGetLandmarks, [=](std::vector<Landmark*>& landmarks, QString pointSetName){
            landmarks.clear();
            const std::vector<Landmark*>& allLandmarks = dataManager->getLandmarks();
            
            for (auto lm : allLandmarks) {
                if (lm && QString::fromStdString(lm->getPointset()) == pointSetName) {
                    landmarks.push_back(lm);
                }
            }
        });

        connect(punctureRobot.get(), &PunctureRobot::reqAddLandmark, [=](QString name, double x, double y, double z){
            double coords[3] = {x, y, z};
            dataManager->addLandmark(coords, name.toStdString(), "IJK");
            updateViews();
        });

        connect(punctureRobot.get(), &PunctureRobot::reqGetTools, [=](std::vector<Tool*>& tools){
            tools = dataManager->getTools(); 
        });
    }
}


void OmniNav::setupElectromagneticNavigation()
{
    const auto em = getModule<ElectromagneticNavigation>();
    if (!em) return;
    connect(em.get(), &ElectromagneticNavigation::hardwareConnectionRequested,
            this, &OmniNav::noteWorkspaceDeviceUse);
    const auto data = getModule<DataManager>();
    if (data) {
        em->setTargetSource([manager = data.get()](const QString& group) {
            ElectromagneticNavigation::Targets targets;
            const int row = manager->getCurrentVisualImageIndex();
            const auto& images = manager->getImages();
            if (group.isEmpty() || row < 0 || row >= static_cast<int>(images.size())) return targets;
            targets.image = images[row];
            targets.group = group;
            for (const auto* point : manager->getLandmarks()) {
                if (!point || QString::fromStdString(point->getPointset()) != group) continue;
                if (targets.points.size() == 128 || !point->getActor()) return ElectromagneticNavigation::Targets{};
                const double* p = point->getCoordinates();
                double local[] = {p[0], p[1], p[2], 1.0}, world[4];
                point->getActor()->GetMatrix()->MultiplyPoint(local, world);
                if (!std::isfinite(world[3]) || world[3] == 0) return ElectromagneticNavigation::Targets{};
                const Eigen::Vector3d xyz(world[0] / world[3], world[1] / world[3], world[2] / world[3]);
                if (!xyz.allFinite()) return ElectromagneticNavigation::Targets{};
                targets.points.push_back(xyz);
            }
            return targets;
        });
        const auto refreshGroups = [page = em.get(), manager = data.get()] {
            QStringList groups;
            QSet<QString> seen;
            for (const auto* point : manager->getLandmarks()) {
                if (!point) continue;
                const auto name = QString::fromStdString(point->getPointset());
                if (!seen.contains(name)) { seen.insert(name); groups.append(name); }
            }
            page->updateTargetGroups(groups);
        };
        connect(data.get(), &DataManager::signalAddLandmark, em.get(), refreshGroups);
        connect(data.get(), &DataManager::signalDeleteLandmark, em.get(), refreshGroups);
        connect(data.get(), &DataManager::signalDataNamesChanged, em.get(), refreshGroups);
        connect(data.get(), &DataManager::signalAddImage, em.get(), &ElectromagneticNavigation::validateTargets);
        connect(data.get(), &DataManager::signalDeleteImage, em.get(), &ElectromagneticNavigation::validateTargets);
        connect(data.get(), &DataManager::signalUpdateViews, em.get(), &ElectromagneticNavigation::validateTargets);
        refreshGroups();
    }

    // A separate actor: this feature never writes into an optical or robot tool.
    vtkNew<vtkSphereSource> sphere;
    sphere->SetRadius(2.0);
    vtkNew<vtkPolyDataMapper> mapper;
    mapper->SetInputConnection(sphere->GetOutputPort());
    auto tip = vtkSmartPointer<vtkActor>::New();
    tip->SetMapper(mapper);
    tip->SetUseBounds(false);
    tip->PickableOff();
    connect(em.get(), &ElectromagneticNavigation::tipMoved, this,
        [this, tip](double x, double y, double z, bool demo) {
            auto* renderer = m_renderers[VIEW3D].GetPointer();
            tip->SetPosition(x, y, z);
            tip->GetProperty()->SetColor(demo ? 0.20 : 1.0, demo ? 0.8 : 0.64, demo ? 0.94 : 0.12);
            if (!renderer->HasViewProp(tip)) renderer->AddActor(tip);
            requestRender({VIEW3D});
        });
    connect(em.get(), &ElectromagneticNavigation::tipHidden, this, [this, tip] {
        auto* renderer = m_renderers[VIEW3D].GetPointer();
        if (!renderer->HasViewProp(tip)) return;
        renderer->RemoveActor(tip);
        requestRender({VIEW3D});
    });
}

void OmniNav::onModuleSelectionChanged(const QString &moduleName)
{
#ifdef OMNINAV_ENABLE_COM_EFFECTOR
    if (m_comGuard && !m_comGuard->allowModule(moduleName)) return;
#endif
    if (!m_Modules.contains(moduleName)) {
        return;
    }

    auto module = m_Modules[moduleName];
    if (!module) return;

    QWidget* newView = module->getCentralwidget();
    if (!newView) {
        qWarning() << "Module" << moduleName << "returned a null widget.";
        return;
    }

    QWidget* container = ui.module_widget;
    
    if (!container->layout()) {
        QVBoxLayout* layout = new QVBoxLayout(container);
        layout->setContentsMargins(0, 0, 0, 0); 
        layout->setSpacing(0);
        container->setLayout(layout);
    }

    QLayout* layout = container->layout();
    if (layout->count() == 1 && layout->itemAt(0)->widget() == newView) return;
    QLayoutItem* item;
    while ((item = layout->takeAt(0)) != nullptr) {
        if (item->widget()) {
            item->widget()->hide();
        }
        delete item;
    }

    layout->addWidget(newView);
    newView->show();
    
}

void OmniNav::onOpenFiles()
{
    auto dm=getModule<DataManager>(); if(!dm) return;
    const auto path=QFileDialog::getOpenFileName(this,tr("Open workspace or data file"),
        QStandardPaths::writableLocation(QStandardPaths::DesktopLocation),
        tr("Workspaces and data (*.omnw *.stl *.obj *.ply *.vtk *.vtp *.g *.json *.nii *.nii.gz *.nrrd *.mhd *.mha *.dcm *.rom *.txt);;OmniNav workspace (*.omnw);;All files (*)"));
    if (path.isEmpty() || !ui.file_btn->isEnabled()) return;
    if (!path.endsWith(".omnw",Qt::CaseInsensitive)) { dm->importSelectedFile(path); return; }
    QString error;
    if (!openWorkspace(path,error)) QMessageBox::warning(this,tr("Workspace not opened"),error);
    else dm->printInfo(tr("Opened workspace: %1").arg(path));
}

void OmniNav::onOpenFolder()
{
    auto dataManager = getModule<DataManager>();
    if (dataManager) {
        dataManager->importFolder();
    }
}


namespace {
QString workspaceScope() {
    return QObject::tr("Includes embedded image volumes, all meshes (including reconstructed meshes), "
        "landmark groups and appearance, and viewer settings. May contain patient names and source labels. "
        "Does not save original DICOM files, tools, named transforms, device links, commands or live sessions.");
}
QJsonArray numbers(const double* p, int n) {
    QJsonArray a; for (int i=0;i<n;++i) a.append(p[i]); return a;
}
void unpack(const QJsonValue& value, double* out) {
    auto a=value.toArray(); for (int i=0;i<a.size();++i) out[i]=a[i].toDouble();
}
QJsonArray matrixValues(vtkMatrix4x4* mat) {
    QJsonArray a;
    for(int r=0;r<4;++r) for(int c=0;c<4;++c) a.append(mat->GetElement(r,c));
    return a;
}
void restoreMatrix(vtkActor* actor, QJsonArray a) {
    vtkNew<vtkMatrix4x4> m; bool identity=true;
    for(int r=0;r<4;++r) for(int c=0;c<4;++c) {
        double v=a[4*r+c].toDouble(); m->SetElement(r,c,v); identity &= v==(r==c?1.:0.);
    }
    if (!identity) actor->SetUserMatrix(m);
}
QJsonArray colorState(const QColor& c) { return {c.redF(),c.greenF(),c.blueF()}; }
QColor readColor(QJsonValue v) {
    const auto a=v.toArray(); return QColor::fromRgbF(a[0].toDouble(),a[1].toDouble(),a[2].toDouble());
}
QJsonObject cameraState(vtkCamera* c) {
    return {{"position",numbers(c->GetPosition(),3)},{"focus",numbers(c->GetFocalPoint(),3)},
        {"up",numbers(c->GetViewUp(),3)},{"clip",numbers(c->GetClippingRange(),2)},
        {"parallel",bool(c->GetParallelProjection())},{"scale",c->GetParallelScale()},{"angle",c->GetViewAngle()}};
}
void restoreCamera(vtkCamera* c,QJsonObject state) {
    double p[3]; unpack(state["position"],p); c->SetPosition(p); unpack(state["focus"],p); c->SetFocalPoint(p);
    unpack(state["up"],p); c->SetViewUp(p); unpack(state["clip"],p); c->SetClippingRange(p);
    c->SetParallelProjection(state["parallel"].toBool()); c->SetParallelScale(state["scale"].toDouble());
    c->SetViewAngle(state["angle"].toDouble());
}
}

void OmniNav::bindOpacityVolume(vtkVolume* volume)
{
    if (m_opacityVolume && m_originalOpacity)
        m_opacityVolume->GetProperty()->SetScalarOpacity(m_originalOpacity);
    m_opacityVolume=volume;
    m_originalOpacity=volume ? volume->GetProperty()->GetScalarOpacity() : nullptr;
    auto* bar=m_uiDisplays[VIEW3D]->getUi().scrollbar;
    bar->setEnabled(m_originalOpacity!=nullptr);
    applyVolumeOpacity();
}

void OmniNav::applyVolumeOpacity()
{
    auto* bar=m_uiDisplays[VIEW3D]->getUi().scrollbar;
    bar->setToolTip(m_originalOpacity ? tr("3D volume opacity: %1% of configured opacity").arg(bar->value())
                                     : tr("3D volume opacity: display an image first"));
    if (!m_originalOpacity || !m_opacityVolume) return;
    auto* prop=m_opacityVolume->GetProperty();
    if (bar->value()==100) { prop->SetScalarOpacity(m_originalOpacity); return; }
    if (!m_scaledOpacity) m_scaledOpacity=vtkSmartPointer<vtkPiecewiseFunction>::New();
    // Always scale the original nodes, not last frame's scaled opacity.
    m_scaledOpacity->DeepCopy(m_originalOpacity);
    for (int i=0;i<m_originalOpacity->GetSize();++i) {
        double node[4]; m_originalOpacity->GetNodeValue(i,node);
        node[1]*=bar->value()/100.0; m_scaledOpacity->SetNodeValue(i,node);
    }
    prop->SetScalarOpacity(m_scaledOpacity);
}

void OmniNav::setDisplayColors(const QColor& top,const QColor& bottom)
{
    if(auto dm=getModule<DataManager>()) {
        dm->setTop3DColor(top); dm->setBottom3DColor(bottom);
        UiTheme::swatch(dm->getUi().color3D_btn_top,top);
        UiTheme::swatch(dm->getUi().color3D_btn_bot,bottom);
    }
    on3DColorChanged(top,bottom);
}

void OmniNav::showDisplaySettings()
{
    QDialog dialog(this); dialog.setObjectName("workspaceDisplaySettings"); dialog.setWindowTitle(tr("Display settings"));
    auto* form=new QFormLayout(&dialog);
    auto* choices=new QComboBox(&dialog); choices->setObjectName("workspaceLayout");
    for(int i=0;i<ui.layout_cbb->count();++i) choices->addItem(ui.layout_cbb->itemIcon(i),ui.layout_cbb->itemText(i));
    choices->setCurrentIndex(ui.layout_cbb->currentIndex()); form->addRow(tr("Viewer layout"),choices);
    auto* renderer=m_renderers[VIEW3D].GetPointer();
    auto color=[](const double* c){return QColor::fromRgbF(c[0],c[1],c[2]);};
    QColor top=color(renderer->GetBackground2()),bottom=color(renderer->GetBackground());
    auto addColor=[&](const QString& label,QColor& current){
        auto* button=new QPushButton(&dialog);
        auto refresh=[button](const QColor& c){button->setText(c.name()); UiTheme::swatch(button,c);};
        refresh(current); form->addRow(label,button);
        connect(button,&QPushButton::clicked,&dialog,[&current,&dialog,label,refresh]{
            const auto c=QColorDialog::getColor(current,&dialog,label);
            if(c.isValid()) {current=c; refresh(c);}
        });
    };
    addColor(tr("3D background - top"),top); addColor(tr("3D background - bottom"),bottom);
    auto* bar=m_uiDisplays[VIEW3D]->getUi().scrollbar;
    auto* opacity=new QSpinBox(&dialog); opacity->setObjectName("workspaceOpacity");
    opacity->setRange(0,100); opacity->setSuffix("%"); opacity->setValue(bar->value());
    opacity->setEnabled(bar->isEnabled()); form->addRow(tr("3D volume opacity"),opacity);
    auto* buttons=new QDialogButtonBox(QDialogButtonBox::Ok|QDialogButtonBox::Cancel,&dialog);
    form->addRow(buttons);
    connect(buttons,&QDialogButtonBox::accepted,&dialog,&QDialog::accept);
    connect(buttons,&QDialogButtonBox::rejected,&dialog,&QDialog::reject);
    if(dialog.exec()!=QDialog::Accepted || !ui.setting_btn->isEnabled()) return;
    ui.layout_cbb->setCurrentIndex(choices->currentIndex()); setDisplayColors(top,bottom);
    if(bar->isEnabled()) bar->setValue(opacity->value());
}

void OmniNav::chooseWorkspaceSave()
{
    auto dm=getModule<DataManager>(); if(!dm) return;
    QFileDialog dlg(this,tr("Save workspace"),QString(),tr("OmniNav workspace (*.omnw)"));
    dlg.setAcceptMode(QFileDialog::AcceptSave); dlg.setDefaultSuffix("omnw");
    dlg.setOption(QFileDialog::DontUseNativeDialog,true);
    auto* scope=new QLabel(workspaceScope()+tr(" Excluded in this scene: %1 tool(s), %2 named transform(s).")
        .arg(dm->getTools().size()).arg(dm->getOmniTransforms().size()),&dlg); scope->setWordWrap(true);
    if(auto* grid=qobject_cast<QGridLayout*>(dlg.layout())) grid->addWidget(scope,grid->rowCount(),0,1,grid->columnCount());
    if(dlg.exec()!=QDialog::Accepted || dlg.selectedFiles().isEmpty() || !ui.save_btn->isEnabled()) return;
    auto path=dlg.selectedFiles().front();
    if(!path.endsWith(".omnw",Qt::CaseInsensitive)) {
        QMessageBox::warning(this,tr("Workspace not saved"),tr("Choose a filename ending in .omnw.")); return;
    }
    QString error; if(!saveWorkspace(path,error)) QMessageBox::warning(this,tr("Workspace not saved"),error);
    else dm->printInfo(tr("Saved workspace: %1").arg(path));
}


bool OmniNav::saveWorkspace(const QString& path, QString& error)
{
    auto dm=getModule<DataManager>();
    if (!dm || !ui.save_btn->isEnabled()) { error=tr("Workspace saving is unavailable."); return false; }
    if (!path.endsWith(".omnw",Qt::CaseInsensitive)) { error=tr("A workspace filename must end in .omnw."); return false; }
    if (dm->isPaintActive() || m_thresholdOverlayActive || m_measureActive) {
        error=tr("Finish painting, threshold reconstruction or measurement before saving. No file was replaced."); return false;
    }
    WorkspaceActions::Scene scene;
    auto& panel=dm->getUi();
    QJsonArray images, meshes, points, cameras, slices, lines;
    for (auto* img:dm->getImages()) {
        auto* item=panel.image_tw->item(images.size(),0);
        if (!img || !img->getImageData() || !item) {error=tr("An image or its table row is missing."); return false;}
        QJsonArray actors;
        for(const auto& actor:img->getActors()) {
            if(!actor) {error=tr("An image has an incomplete display pipeline."); return false;}
            actors.append(bool(actor->GetVisibility()));
        }
        QJsonArray axes;
        for(const auto& reslice:img->getReslices()) {
            if(!reslice || !reslice->GetResliceAxes()) {error=tr("Missing image slice geometry."); return false;}
            axes.append(matrixValues(reslice->GetResliceAxes()));
        }
        images.append(QJsonObject{{"name",QString::fromStdString(img->getName())},{"age",QString::fromStdString(img->getAge())},{"axes",axes},
            {"orientation",QString::fromStdString(img->getOrientation())},{"source",QString::fromStdString(img->getPath())},
            {"checked",item->checkState()==Qt::Checked},{"actors",actors}});
        scene.images.push_back(img->getImageData());
    }
    for (auto* mesh:dm->getMeshes()) {
        if(!mesh || !mesh->getActor() || !mesh->getPolydata()) {error=tr("A model is missing geometry or an actor."); return false;}
        meshes.append(QJsonObject{{"name",QString::fromStdString(mesh->getName())},{"source",QString::fromStdString(mesh->getPath())},
            {"orientation",QString::fromStdString(mesh->getOrientation())},{"color",numbers(mesh->getColor(),3)},
            {"visible",bool(mesh->getVisible())},{"opacity",mesh->getOpacity()},{"matrix",matrixValues(mesh->getActor()->GetMatrix())}});
        scene.meshes.push_back(mesh->getPolydata());
    }
    for(auto* lm:dm->getLandmarks()) {
        if(!lm || !lm->getActor()) {error=tr("A landmark is missing."); return false;}
        points.append(QJsonObject{{"name",QString::fromStdString(lm->getPointset())},{"xyz",numbers(lm->getCoordinates(),3)},
            {"orientation",QString::fromStdString(lm->getOrientation())},{"radius",lm->getRadius()},{"opacity",lm->getOpacity()},
            {"color",numbers(lm->getColor(),3)},{"visible",bool(lm->getVisible())},{"matrix",matrixValues(lm->getActor()->GetMatrix())}});
    }
    for(int i=0;i<4;++i) cameras.append(cameraState(m_renderers[i]->GetActiveCamera()));
    for(const auto& line:m_lineActors) {
        if(!line) {error=tr("Missing crosshair geometry."); return false;}
        lines.append(numbers(line->GetPosition(),3));
    }
    for(int i:{AXIAL,CORNAL,SAGITA}) slices.append(m_uiDisplays[i]->getUi().scrollbar->value());
    int maximized=ALLWIN;
    // Base embeds the child display inside a separate outer viewport.
    if (m_viewMode!=ALLWIN) {
        QWidget* boxes[]={ui.view_box0,ui.view_box1,ui.view_box2,ui.view_box3};
        for(int i=0;i<4;++i) if(!boxes[i]->isHidden()) {maximized=i;break;}
    }
    QJsonObject display{{"active",dm->getCurrentVisualImageIndex()},{"selected",panel.image_tw->currentRow()},
        {"opacity",m_uiDisplays[VIEW3D]->getUi().scrollbar->value()},{"volume",panel.volume_cbox->isChecked()},
        {"orientation",panel.orientation_cbb->currentText()},{"crosshair",m_cross_line_sign},{"maxView",maximized},
        {"contours",panel.project_btn->isChecked()},{"planes",panel.sliceplanes_btn->isChecked()},
        {"layout",ui.layout_cbb->currentIndex()},{"levels",QJsonArray{dm->getLower2DValue(),dm->getUpper2DValue(),dm->getLower3DValue(),dm->getUpper3DValue()}},
        {"top",colorState(dm->getTop3DColor())},{"bottom",colorState(dm->getBottom3DColor())},
        {"profile",dm->workspaceVolumeProfile()},
        {"slices",slices},{"cameras",cameras},{"center",numbers(m_lineCenter,3)},{"lines",lines}};
    scene.manifest={{"version",1},{"images",images},{"meshes",meshes},{"landmarks",points},{"display",display}};
    return WorkspaceActions::save(path,scene,error);
}

bool OmniNav::openWorkspace(const QString& path, QString& error)
{
    auto dm=getModule<DataManager>();
    if (!dm || !ui.file_btn->isEnabled() || m_workspaceHardwareUsed) {
        error=tr("Open a workspace in a fresh session before using device controls. No devices were disconnected."); return false;
    }
    if (!dm->getImages().empty() || !dm->getMeshes().empty() || !dm->getLandmarks().empty() ||
        !dm->getTools().empty() || !dm->getOmniTransforms().empty() || dm->isPaintActive() || m_measureActive || m_thresholdOverlayActive) {
        error=tr("Open in an empty scene. Existing work has not been changed."); return false;
    }
    WorkspaceActions::Scene s;
    if(!WorkspaceActions::read(path,s,error)) return false;
    const auto d=s.manifest["display"].toObject();
    auto& panel=dm->getUi();
    const auto levels=d["levels"].toArray();
    QSpinBox* boxes[]={panel.lower2Dbox,panel.upper2Dbox,panel.lower3Dbox,panel.upper3Dbox};
    for(int i=0;i<4;++i) if(levels[i].toInt()<boxes[i]->minimum() || levels[i].toInt()>boxes[i]->maximum()) {
        error=tr("Saved intensity limits are unsupported by this configuration."); return false;
    }
    if(d["layout"].toInt()>=ui.layout_cbb->count() || d["lines"].toArray().size()!=m_lineActors.size() ||
        panel.orientation_cbb->findText(d["orientation"].toString())<0) {
        error=tr("Unsupported workspace display settings."); return false;
    }
    // No event pumping, dialogs, hardware slots, or reads from provenance paths during hydration.
    // A registration failure can roll back only rows created here: the entry guard requires an empty scene.
    auto rollback=[&] {
        while(!dm->getLandmarks().empty()) dm->deleteLandmark(int(dm->getLandmarks().size())-1);
        while(!dm->getMeshes().empty()) dm->delete3Dmodel(int(dm->getMeshes().size())-1);
        while(!dm->getImages().empty()) dm->deleteImage(int(dm->getImages().size())-1);
        error=tr("Cannot register a workspace item; no imported items were kept."); return false;
    };
    QScopedValueRollback<bool> restoring(m_quietSelectorRefresh,true);
    const auto images=s.manifest["images"].toArray(), meshes=s.manifest["meshes"].toArray();
    for(int i=0;i<images.size();++i) {
        auto o=images[i].toObject();
        if(!dm->addWorkspaceImage(s.images[i],o["name"].toString(),o["age"].toString(),o["source"].toString(),o["orientation"].toString())) return rollback();
    }
    for(int i=0;i<meshes.size();++i) {
        auto o=meshes[i].toObject(); double color[3]; unpack(o["color"],color);
        if(!dm->addWorkspaceMesh(s.meshes[i],o["name"].toString(),o["source"].toString(),o["orientation"].toString(),
            color,o["opacity"].toDouble(),o["visible"].toBool())) return rollback();
        restoreMatrix(dm->getMeshes().back()->getActor(),o["matrix"].toArray());
    }
    for(const auto& v:s.manifest["landmarks"].toArray()) {
        auto o=v.toObject(); double world[3],color[3]; unpack(o["xyz"],world); unpack(o["color"],color);
        if(!dm->addWorkspaceLandmark(world,o["name"].toString(),o["orientation"].toString(),color,o["opacity"].toDouble(),
            o["visible"].toBool(),o["radius"].toDouble())) return rollback();
        restoreMatrix(dm->getLandmarks().back()->getActor(),o["matrix"].toArray());
    }
    const int active=d["active"].toInt();
    if(active>=0 && !dm->activateWorkspaceImage(active)) return rollback();
    panel.orientation_cbb->setCurrentText(d["orientation"].toString());
    for(int i=0;i<4;++i) boxes[i]->setValue(levels[i].toInt());
    dm->restoreWorkspaceVolumeProfile(d["profile"].toArray());
    auto slices=d["slices"].toArray();
    if(active>=0) {
        int n=0; for(int i:{AXIAL,CORNAL,SAGITA}) {
            auto* bar=m_uiDisplays[i]->getUi().scrollbar;
            const QSignalBlocker quiet(bar); bar->setValue(slices[n++].toInt());
        }
    }
    // An untouched even-sized image can be centered between integer slice stops.
    // Restore the actual axes and crosshair positions instead of reconstructing from the rails.
    unpack(d["center"],m_lineCenter);
    for(int i=0;i<m_lineActors.size();++i) {
        double p[3]; unpack(d["lines"].toArray()[i],p); m_lineActors[i]->SetPosition(p);
    }
    panel.volume_cbox->setChecked(d["volume"].toBool());
    m_uiDisplays[VIEW3D]->getUi().scrollbar->setValue(d["opacity"].toInt());
    for(int i=0;i<images.size();++i) {
        const auto o=images[i].toObject();
        const QSignalBlocker block(panel.image_tw);
        panel.image_tw->item(i,0)->setCheckState(o["checked"].toBool()?Qt::Checked:Qt::Unchecked);
        const auto actors=dm->getImages()[i]->getActors(); auto flags=o["actors"].toArray();
        for (int j=0;j<4;++j) actors[j]->SetVisibility(flags[j].toBool());
        const auto& reslices=dm->getImages()[i]->getReslices();
        const auto axes=o["axes"].toArray();
        for(int j=0;j<3;++j) {
            double values[16]; unpack(axes[j],values);
            reslices[j]->GetResliceAxes()->DeepCopy(values);
        }
    }
    const int selected=d["selected"].toInt();
    if(selected>=0) panel.image_tw->selectRow(selected); else panel.image_tw->setCurrentCell(-1,-1);
    dm->setCurrentImageIndex(selected);
    while(m_cross_line_sign!=d["crosshair"].toInt()) onCrossLinesUpdate();
    panel.project_btn->setChecked(d["contours"].toBool()); panel.sliceplanes_btn->setChecked(d["planes"].toBool());
    setDisplayColors(readColor(d["top"]),readColor(d["bottom"]));
    ui.layout_cbb->setCurrentIndex(d["layout"].toInt()); onLayoutChanged(ui.layout_cbb->currentIndex());
    switch(d["maxView"].toInt()) {case 0:onZoomView0();break; case 1:onZoomView1();break;
        case 2:onZoomView2();break; case 3:onZoomView3();break; default:break;}
    const auto cameras=d["cameras"].toArray();
    for(int i=0;i<4;++i) restoreCamera(m_renderers[i]->GetActiveCamera(),cameras[i].toObject());
    updateViews(); return true;
}

void OmniNav::on3DColorChanged(QColor top, QColor bottom)
{
    int view3DIndex = Base::VIEW3D;

    if (getRenderers().size() > view3DIndex && getRenderers()[view3DIndex]) {
        QString styleSheet = QString("background-color: %1;").arg(top.name());
        m_uiDisplays[view3DIndex]->getUi().box->setStyleSheet(styleSheet);
        getRenderers()[view3DIndex]->SetBackground(bottom.redF(), bottom.greenF(), bottom.blueF());
        getRenderers()[view3DIndex]->SetBackground2(top.redF(), top.greenF(), top.blueF());
        getRenderers()[view3DIndex]->SetGradientBackground(true);
    }

    requestRender({VIEW3D});
}


void OmniNav::onAddImage(Image* dicom, int row, int last)
{
    auto dataManager = getModule<DataManager>();
    if (!dataManager)  return;
    dataManager->setCurrentImageIndex(row);

    vtkImageData* vtk_img = dicom->getImageData();
    int extent[6];
    vtk_img->GetExtent(extent);
    double spacing[3];
    vtk_img->GetSpacing(spacing);
    double origin[3];
    vtk_img->GetOrigin(origin);

    int extent_range[4];
    extent_range[0] = extent[5] - extent[4];
    extent_range[1] = 100;
    extent_range[2] = extent[1] - extent[0];
    extent_range[3] = extent[3] - extent[2];

    dataManager->getUi().volume_cbox->setChecked(true);


    if (last != -1 && last < dataManager->getImages().size()) {
        std::vector<vtkSmartPointer<vtkProp>> lastActors = dataManager->getImages()[last]->getActors();
        if (lastActors.size() > 1) {
            m_renderers[1]->RemoveViewProp(lastActors[1]);
        }
    }

    int views2D[] = {0, 2, 3};
    for (int i : views2D) {
        m_renderers[i]->RemoveAllViewProps();
    }

    std::vector<vtkSmartPointer<vtkProp>> currentActors = dicom->getActors();
    bindOpacityVolume(vtkVolume::SafeDownCast(currentActors[VIEW3D]));
    int viewOrder[] = {0, 2, 3, 1};
    
    double viewUp[4][3] = {
        {0.0, -1.0, 0.0},
        {0.0, 0.0, -1.0},
        {0.0, 0.0, 1.0},
        {0.0, 0.0, 1.0}
    };

    for (int i : viewOrder) {
        if (i == 1) {
            resetCamera(m_renderers[0], 1, viewUp[0]);
            resetCamera(m_renderers[2], 1, viewUp[2]);
            resetCamera(m_renderers[3], 1, viewUp[3]);
            m_renderers[i]->AddViewProp(currentActors[i]);
            
            int num_of_actors = m_renderers[i]->GetViewProps()->GetNumberOfItems();
            if (num_of_actors > 0) {
                resetCamera(m_renderers[i], 0, viewUp[i]);
            }
        } else {
            // Swap scrollbar[2] and [3] max values to match onUpdateSlice mapping:
            // scrollbar[2] controls Y → needs Y range; scrollbar[3] controls X → needs X range.
            int maxVal = extent_range[i];
            if (i == 2) maxVal = extent_range[3];  // scrollbar[2] gets Y range
            if (i == 3) maxVal = extent_range[2];  // scrollbar[3] gets X range
            auto* scroll = m_uiDisplays[i]->getUi().scrollbar;
            const QSignalBlocker block(scroll);
            scroll->setMaximum(maxVal);
            scroll->setValue(maxVal / 2);
            m_renderers[i]->AddViewProp(currentActors[i]);
        }
    }

    double tmp_lineCenter[3] = {0.0, 0.0, 0.0};
    tmp_lineCenter[2] = spacing[2] * (m_uiDisplays[0]->getUi().scrollbar->value() + extent[4]) + origin[2];
    tmp_lineCenter[0] = spacing[0] * (m_uiDisplays[3]->getUi().scrollbar->value() + extent[0]) + origin[0];
    tmp_lineCenter[1] = spacing[1] * (m_uiDisplays[2]->getUi().scrollbar->value() + extent[2]) + origin[1];

    double diff[3];
    diff[0] = tmp_lineCenter[0] - m_lineCenter[0];
    diff[1] = tmp_lineCenter[1] - m_lineCenter[1];
    diff[2] = tmp_lineCenter[2] - m_lineCenter[2];

    for (int i = 0; i < 3; ++i) {
        if (m_lineActors.size() > i && m_lineActors[i]) {
            m_lineActors[i]->AddPosition(diff[0], diff[1], diff[2]);
        }
    }

    m_lineCenter[0] = tmp_lineCenter[0];
    m_lineCenter[1] = tmp_lineCenter[1];
    m_lineCenter[2] = tmp_lineCenter[2];

    reposition2DLineActors();
    
    onResetCammera0();
    onResetCammera2();
    onResetCammera3();
    onResetCammera1();

    if (m_projectActive) initProjectPipelines();
    if (m_slicePlanesActive) {
        onSlicePlanesToggled(true);
    } else {
        // Hidden plane mappers would otherwise retain the previous CT pipeline.
        for (auto& plane : m_slicePlaneActors) plane = nullptr;
    }
    updateViews();
}

void OmniNav::onDeleteImage(Image* dicom)
{
    bindOpacityVolume(nullptr);
    const auto actors = dicom->getActors();
    for (size_t i = 0; i < actors.size() && i < static_cast<size_t>(m_renderers.size()); ++i) {
        m_renderers[static_cast<int>(i)]->RemoveViewProp(actors[i]);
    }
    for (int view : {AXIAL, CORNAL, SAGITA}) {
        auto* scroll = m_uiDisplays[view]->getUi().scrollbar;
        const QSignalBlocker block(scroll);
        scroll->setRange(0, 0);
    }
    for (auto& plane : m_slicePlaneActors) plane = nullptr;
    clearProjectPipelines();
    updateViews();
}


void OmniNav::onAddMesh(Model3D* Mesh)
{
    m_renderers[1]->AddActor(Mesh->getActor());
    if (m_projectActive) {
        initProjectPipelines();
        requestRender({AXIAL, CORNAL, SAGITA});
    }
    requestRender({VIEW3D});
}

void OmniNav::onDeleteMesh(Model3D* Mesh)
{
    if (!Mesh) {
        return;
    }

    if (m_renderers.size() > 1 && m_renderers[1]) {
        m_renderers[1]->RemoveActor(Mesh->getActor());
    }

    // Remove legacy prjActors from contour renderers.
    const auto& prjActors = Mesh->getPrjActors();
    if (m_contourRenderers.size() >= 4) {
        if (prjActors.size() > 0 && prjActors[0] && m_contourRenderers[2]) {
            m_contourRenderers[2]->RemoveActor(prjActors[0]);
        }
        if (prjActors.size() > 1 && prjActors[1] && m_contourRenderers[3]) {
            m_contourRenderers[3]->RemoveActor(prjActors[1]);
        }
        if (prjActors.size() > 2 && prjActors[2] && m_contourRenderers[0]) {
            m_contourRenderers[0]->RemoveActor(prjActors[2]);
        }
    }

    // Remove project pipeline entries for this mesh.
    if (m_projectActive) {
        m_projectPipelines.erase(
            std::remove_if(m_projectPipelines.begin(), m_projectPipelines.end(),
                [this, Mesh](const ProjectPipeline& p) {
                    if (p.sourceMesh != Mesh) return false;
                    m_contourRenderers[p.contourRendererIdx]->RemoveActor(p.actor);
                    return true;
                }),
            m_projectPipelines.end());
        syncContourAppearance();
    }

    updateViews();
}

void OmniNav::onAddLandmark(Landmark* Landmark)
{
    m_renderers[1]->AddActor(Landmark->getActor());
    onUpdateInfo2OpticalNavigation();
    onUpdateInfo2PunctureRobot();
    requestRender({VIEW3D});
}

void OmniNav::onDeleteLandmark(Landmark* landmark)
{
    if (!landmark) {
        return;
    }

    if (m_renderers.size() > 1 && m_renderers[1]) {
        m_renderers[1]->RemoveActor(landmark->getActor());
    }

    const auto& prjActors = landmark->getPrjActors();

    if (m_contourRenderers.size() >= 4) {
        if (prjActors.size() > 0 && prjActors[0] && m_contourRenderers[2]) {
            m_contourRenderers[2]->RemoveActor(prjActors[0]);
        }

        if (prjActors.size() > 1 && prjActors[1] && m_contourRenderers[3]) {
            m_contourRenderers[3]->RemoveActor(prjActors[1]);
        }

        if (prjActors.size() > 2 && prjActors[2] && m_contourRenderers[0]) {
            m_contourRenderers[0]->RemoveActor(prjActors[2]);
        }
    }

    onUpdateInfo2OpticalNavigation();
    onUpdateInfo2PunctureRobot();
    updateViews();
}

void OmniNav::onAddTool(Tool* tool)
{
    if (m_renderers[1] && tool->getActor()) {
        m_renderers[1]->AddActor(tool->getActor());
    }
    onUpdateInfo2OpticalNavigation();
    onUpdateInfo2PunctureRobot();
    requestRender({VIEW3D});
}

void OmniNav::onDeleteTool(Tool* tool)
{
    if (!tool) {
        return;
    }

    if (m_renderers.size() > 1 && m_renderers[1]) {
        m_renderers[1]->RemoveActor(tool->getActor());
    }

    const auto& prjActors = tool->getPrjActors();

    if (m_contourRenderers.size() >= 4) {
        if (prjActors.size() > 0 && prjActors[0] && m_contourRenderers[2]) {
            m_contourRenderers[2]->RemoveActor(prjActors[0]);
        }

        if (prjActors.size() > 1 && prjActors[1] && m_contourRenderers[3]) {
            m_contourRenderers[3]->RemoveActor(prjActors[1]);
        }

        if (prjActors.size() > 2 && prjActors[2] && m_contourRenderers[0]) {
            m_contourRenderers[0]->RemoveActor(prjActors[2]);
        }
    }

    onUpdateInfo2OpticalNavigation();
    onUpdateInfo2PunctureRobot();
    updateViews();
}


void OmniNav::onAddTransform(OmniTransform* transform)
{    
    onUpdateInfo2OpticalNavigation();
    onUpdateInfo2PunctureRobot();
    updateViews();
}


void OmniNav::onDeleteTransform(OmniTransform* transform)
{
    onUpdateInfo2OpticalNavigation();
    onUpdateInfo2PunctureRobot();
    updateViews();
}

void OmniNav::onUpdateInfo2OpticalNavigation()
{
    auto opticalNavigation = getModule<OpticalNavigation>();
    auto dataManager = getModule<DataManager>();
    if (!dataManager || !opticalNavigation) return;

    auto syncComboBox = [this](QComboBox* cb, const QStringList& validNames, int fixedCount) {
        std::optional<QSignalBlocker> quiet;
        if (m_quietSelectorRefresh) quiet.emplace(cb);
        QString currentText = cb->currentText();
        for (const QString& name : validNames) {
            if (cb->findText(name) == -1) cb->addItem(name);
        }
        for (int i = cb->count() - 1; i >= fixedCount; --i) {
            if (!validNames.contains(cb->itemText(i))) cb->removeItem(i);
        }
        int index = cb->findText(currentText);
        if (index != -1) cb->setCurrentIndex(index);
        else if (m_quietSelectorRefresh) cb->setCurrentIndex(0);  // Never implicitly select a different target.
    };

    auto getNames = [](QTableWidget* table) {
        QStringList names;
        for (int i = 0; i < table->rowCount(); ++i) {
            auto item = table->item(i, 0);
            if (item) names.append(item->text());
        }
        return names;
    };

    QStringList landmarkNames = getNames(dataManager->getUi().landmark_tw);
    QStringList toolNames = getNames(dataManager->getUi().tool_tw);
    QStringList transformNames = getNames(dataManager->getUi().transform_tw);

    auto& ui = opticalNavigation->getUi();
    syncComboBox(ui.probe_sp_cbb, toolNames, 1);
    syncComboBox(ui.input_sp_cbb, landmarkNames, 1);
    syncComboBox(ui.output_sp_cbb, landmarkNames, 2);
    syncComboBox(ui.source_regis_cbb, landmarkNames, 1);
    syncComboBox(ui.target_regis_cbb, landmarkNames, 1);
    syncComboBox(ui.output_regis_cbb, transformNames, 2);
    syncComboBox(ui.probe_cali_cbb, toolNames, 1);
    syncComboBox(ui.tool_cali_cbb, toolNames, 1);
    syncComboBox(ui.output_cali_cbb, transformNames, 2);
}

void OmniNav::onUpdateInfo2PunctureRobot()
{
    auto punctureRobot = getModule<PunctureRobot>();
    auto dataManager = getModule<DataManager>();
    if (!dataManager || !punctureRobot) return;

    auto syncComboBox = [this](QComboBox* cb, const QStringList& validNames, int fixedCount) {
        std::optional<QSignalBlocker> quiet;
        if (m_quietSelectorRefresh) quiet.emplace(cb);
        QString currentText = cb->currentText();
        for (const QString& name : validNames) {
            if (cb->findText(name) == -1) cb->addItem(name);
        }
        for (int i = cb->count() - 1; i >= fixedCount; --i) {
            if (!validNames.contains(cb->itemText(i))) cb->removeItem(i);
        }
        int index = cb->findText(currentText);
        if (index != -1) cb->setCurrentIndex(index);
        else if (m_quietSelectorRefresh) cb->setCurrentIndex(0);  // Never implicitly select a different target.
    };

    auto getNames = [](QTableWidget* table) {
        QStringList names;
        for (int i = 0; i < table->rowCount(); ++i) {
            auto item = table->item(i, 0);
            if (item) names.append(item->text());
        }
        return names;
    };

    QStringList landmarkNames = getNames(dataManager->getUi().landmark_tw);
    QStringList toolNames = getNames(dataManager->getUi().tool_tw);

    auto& ui = punctureRobot->getUi();
    syncComboBox(ui.probeTool_cbb, toolNames, 1);
    syncComboBox(ui.efToolPrepare_cbb, toolNames, 1);
    syncComboBox(ui.baseTool_cbb, toolNames, 1);
    syncComboBox(ui.patientTool_cbb, toolNames, 1);
    syncComboBox(ui.efTool_cbb, toolNames, 1);
    syncComboBox(ui.trajPointset_cbb, landmarkNames, 1);
}


void OmniNav::onUpdateNavigationInfo2DataManager(const QVector<TrackedTool>& tools)
{
    auto dataManager = getModule<DataManager>();
    if (!dataManager) return;

    const auto& toolCache = dataManager->getToolCache();
    const auto& tableToolRowCache = dataManager->getTableToolRowCache();
    auto table = dataManager->getUi().tool_tw;

    // -------------------------------------------------------------
    // Part 1: Update the tool table (UI display only; keep unchanged).
    // -------------------------------------------------------------
    for (const auto& data : tools) {
        const int row = tableToolRowCache.value(data.name, -1);
        if (row >= 0) {

            // 1. Update the handle.
            QTableWidgetItem* handleItem = table->item(row, 8);
            if (!handleItem) { 
                handleItem = new QTableWidgetItem();
                handleItem->setTextAlignment(Qt::AlignCenter);
                table->setItem(row, 8, handleItem);
            }
            QString newHandle = QString::number(data.portHandle);
            if (handleItem->text() != newHandle) handleItem->setText(newHandle);

            // 2. Update the RMSE.
            QTableWidgetItem* rmseItem = table->item(row, 9); 
            if (!rmseItem) {
                rmseItem = new QTableWidgetItem();
                rmseItem->setTextAlignment(Qt::AlignCenter);
                table->setItem(row, 9, rmseItem);
            }
            QString newRMSE = QString::number(data.error, 'f', 4);
            if (rmseItem->text() != newRMSE) {
                rmseItem->setText(newRMSE);
                rmseItem->setForeground(data.error > 0.5 ? Qt::red : Qt::white);
            }

            // 3. Update the matrix display (tooltip).
            QTableWidgetItem* transItem = table->item(row, 7);
            if (!transItem) {
                transItem = new QTableWidgetItem();
                transItem->setTextAlignment(Qt::AlignLeft | Qt::AlignVCenter);
                table->setItem(row, 7, transItem);
            }

            // Snapshot only the displayed rows before changing any table item.
            Tool* tool = toolCache.value(data.name);
            const auto finalMat = tool ? tool->getFinalMatrix() : vtkSmartPointer<vtkMatrix4x4>{};
            double displayMatrix[3][4];
            for (int i = 0; i < 3; ++i)
                for (int j = 0; j < 4; ++j)
                    displayMatrix[i][j] = finalMat ? finalMat->GetElement(i,j) : data.matrix(i,j);

            QString posStr = QString("T:[%1, %2, %3]")
                             .arg(displayMatrix[0][3], 0, 'f', 2)
                             .arg(displayMatrix[1][3], 0, 'f', 2)
                             .arg(displayMatrix[2][3], 0, 'f', 2);

            if (transItem->text() != posStr) {
                transItem->setText(posStr);
                QString fullMatStr = QString(
                    "R0: [%1, %2, %3, %4]\n"
                    "R1: [%5, %6, %7, %8]\n"
                    "R2: [%9, %10, %11, %12]\n"
                    "R3: [0, 0, 0, 1]")
                    .arg(displayMatrix[0][0], 0,'f',2).arg(displayMatrix[0][1], 0,'f',2).arg(displayMatrix[0][2], 0,'f',2).arg(displayMatrix[0][3], 0,'f',2)
                    .arg(displayMatrix[1][0], 0,'f',2).arg(displayMatrix[1][1], 0,'f',2).arg(displayMatrix[1][2], 0,'f',2).arg(displayMatrix[1][3], 0,'f',2)
                    .arg(displayMatrix[2][0], 0,'f',2).arg(displayMatrix[2][1], 0,'f',2).arg(displayMatrix[2][2], 0,'f',2).arg(displayMatrix[2][3], 0,'f',2);
                transItem->setToolTip(fullMatStr);
            }

            // 4. Update the online status color.
            QTableWidgetItem* nameItem = table->item(row, 0);
            if (nameItem) {
                 QBrush targetColor = data.isVisible ? QBrush(Qt::green) : QBrush(Qt::red);
                 if (nameItem->foreground() != targetColor) {
                     nameItem->setForeground(targetColor);
                 }
            }
        }
    }

    // // -------------------------------------------------------------
    // // Part 2: Update the mesh transform (keep SetUserMatrix).
    // // Meshes are typically large; setting the matrix directly is faster.
    // // -------------------------------------------------------------
    // for (int i = 0; i < meshTable->rowCount(); ++i) {
    //     if (i >= meshes.size()) break;

    //     Model3D* mesh = meshes[i];
    //     QWidget* widget = meshTable->cellWidget(i, 5); // Column 5 is Tool ComboBox
    //     if (!widget) continue;

    //     QComboBox* cbb = widget->findChild<QComboBox*>();
    //     if (!cbb) continue;

    //     QString selectedToolName = cbb->currentText();
    //     vtkSmartPointer<vtkMatrix4x4> mat = vtkSmartPointer<vtkMatrix4x4>::New(); // Identity

    //     if (selectedToolName != "None") {
    //         if (toolCache.contains(selectedToolName)) {
    //             Tool* tool = toolCache[selectedToolName];
    //             vtkMatrix4x4* toolMat = tool->getFinalMatrix();
    //             if (toolMat) {
    //                 mat->DeepCopy(toolMat);
    //             }
    //         }
    //     }
        
    //     if (mesh->getActor()) {
    //         mesh->getActor()->SetUserMatrix(mat);
    //     }
    // }

    // // -------------------------------------------------------------
    // // Part 3: Update landmark coordinates (directly modify values; the actor will move).
    // // -------------------------------------------------------------
    // for (int i = 0; i < landmarkTable->rowCount(); ++i) {
    //     if (i >= landmarks.size()) break;

    //     Landmark* lm = landmarks[i];
    //     QWidget* widget = landmarkTable->cellWidget(i, 6); // Column 6 is Tool ComboBox
    //     if (!widget) continue;

    //     QComboBox* cbb = widget->findChild<QComboBox*>();
    //     if (!cbb) continue;

    //     QString selectedToolName = cbb->currentText();
        
    //     // Only update coordinates when a tool is bound.
    //     if (selectedToolName != "None") {
    //         if (toolCache.contains(selectedToolName)) {
    //             Tool* tool = toolCache[selectedToolName];
    //             vtkMatrix4x4* toolMat = tool->getFinalMatrix();
                
    //             if (toolMat) {
    //                 // [Key change]. 
    //                 // Assume the landmark represents the tool tip at local coordinates (0, 0, 0).
    //                 // If the landmark has a fixed local offset, use lm->getLocalCoordinates(). 
    //                 // Typically, a tool-driven point uses the tool matrix translation as its world coordinates.
                    
    //                 double x = toolMat->GetElement(0, 3);
    //                 double y = toolMat->GetElement(1, 3);
    //                 double z = toolMat->GetElement(2, 3);
                    
    //                 // 1. Set the actor transform to identity (we directly modify vertex coordinates, so no extra matrix is needed).
    //                 vtkSmartPointer<vtkMatrix4x4> identity = vtkSmartPointer<vtkMatrix4x4>::New();
    //                 if (lm->getActor()) {
    //                     lm->getActor()->SetUserMatrix(identity);
    //                 }

    //                 // 2. Directly update the landmark coordinates; the actor will move accordingly.
    //                 double newCoords[3] = {x, y, z};
    //                 lm->setCoordinates(newCoords); 

    //                 // 3. Sync the UI table (use blockSignals to prevent recursive edits).
    //                 QTableWidgetItem* coordItem = landmarkTable->item(i, 1);
    //                 if (coordItem) {
    //                     QString newCoordStr = QString("%1, %2, %3")
    //                         .arg(x, 0, 'f', 2)
    //                         .arg(y, 0, 'f', 2)
    //                         .arg(z, 0, 'f', 2);
                        
    //                     if (coordItem->text() != newCoordStr) {
    //                         landmarkTable->blockSignals(true); // Block signals.
    //                         coordItem->setText(newCoordStr);
    //                         landmarkTable->blockSignals(false); // Unblock signals.
    //                     }
    //                 }
    //             }
    //         }
    //     } 
    //     else {
    //         // [New] If the name is None, set identity (reset).
    //         // Semantics: if not following a tool, keep the current position or reset to the origin.
    //         // Since the code requires identity, ensure the actor has no leftover UserMatrix.
    //         vtkSmartPointer<vtkMatrix4x4> identity = vtkSmartPointer<vtkMatrix4x4>::New();
    //         if (lm->getActor()) {
    //             lm->getActor()->SetUserMatrix(identity);
    //         }
    //         // Note: setCoordinates is not reset here, so it remains at the last followed position.
    //         // If you want it to return to the origin (0, 0, 0), call lm->setCoordinates({0, 0, 0}) here.
    //     }
    // }

    // Tracked tool actors live in the 3D renderer, not in the CT views.
    requestRender({VIEW3D});
}


void OmniNav::onStopTracking()
{
    auto dataManager = getModule<DataManager>();
    if (!dataManager) return;

    auto table = dataManager->getUi().tool_tw;
    table->blockSignals(true);

    for (int i = 0; i < table->rowCount(); ++i) {
        QTableWidgetItem* nameItem = table->item(i, 0);
        if (nameItem) {
            nameItem->setData(Qt::ForegroundRole, QVariant());
        }

        QTableWidgetItem* handleItem = table->item(i, 6);
        if (handleItem) {
            handleItem->setText("N/A");
        }
    }

    table->blockSignals(false);
}

// ============================================================
// Measure: 3D distance measurement
// ============================================================
void OmniNav::onMeasureToggled(bool on)
{
    m_measureActive = on;
    m_measureSign = 0;

    auto renderers = getRenderers();
    if (renderers.size() < 2 || !renderers[1]) return;

    if (on) {
        // Create two sphere actors at origin.
        for (int i = 0; i < 2; ++i) {
            auto sphereSrc = vtkSmartPointer<vtkSphereSource>::New();
            sphereSrc->SetRadius(2.0);
            sphereSrc->SetCenter(0, 0, 0);
            sphereSrc->Update();

            auto mapper = vtkSmartPointer<vtkPolyDataMapper>::New();
            mapper->SetInputConnection(sphereSrc->GetOutputPort());

            m_measureActors[i] = vtkSmartPointer<vtkActor>::New();
            m_measureActors[i]->SetMapper(mapper);
            m_measureActors[i]->GetProperty()->SetColor(i == 0 ? 1.0 : 0.0, i == 0 ? 0.0 : 1.0, 0.0);
            m_measureActors[i]->GetProperty()->SetPointSize(8);
            m_measureActors[i]->SetVisibility(0);

            renderers[1]->AddActor(m_measureActors[i]);
        }

        // Create line actor between the two points.
        auto lineSrc = vtkSmartPointer<vtkLineSource>::New();
        lineSrc->SetPoint1(0, 0, 0);
        lineSrc->SetPoint2(0, 0, 0);
        lineSrc->Update();

        auto lineMapper = vtkSmartPointer<vtkPolyDataMapper>::New();
        lineMapper->SetInputConnection(lineSrc->GetOutputPort());

        m_measureLineActor = vtkSmartPointer<vtkActor>::New();
        m_measureLineActor->SetMapper(lineMapper);
        m_measureLineActor->GetProperty()->SetColor(1.0, 1.0, 0.0);
        m_measureLineActor->GetProperty()->SetLineWidth(2);
        m_measureLineActor->SetVisibility(0);

        renderers[1]->AddActor(m_measureLineActor);
    } else {
        // Remove all measure actors.
        for (int i = 0; i < 2; ++i) {
            if (m_measureActors[i]) {
                renderers[1]->RemoveActor(m_measureActors[i]);
                m_measureActors[i] = nullptr;
            }
        }
        if (m_measureLineActor) {
            renderers[1]->RemoveActor(m_measureLineActor);
            m_measureLineActor = nullptr;
        }
    }

    updateViews();
}

void OmniNav::updateMeasurePoint(double x, double y, double z)
{
    if (!m_measureActive) return;

    // Update the current sphere position.
    if (m_measureActors[m_measureSign]) {
        m_measureActors[m_measureSign]->SetPosition(x, y, z);
        m_measureActors[m_measureSign]->SetVisibility(1);
    }

    m_measurePos[m_measureSign][0] = x;
    m_measurePos[m_measureSign][1] = y;
    m_measurePos[m_measureSign][2] = z;

    m_measureSign = (m_measureSign + 1) % 2;

    // Update line between the two points.
    if (m_measureLineActor && m_measureActors[0] && m_measureActors[1]) {
        auto lineSrc = vtkSmartPointer<vtkLineSource>::New();
        lineSrc->SetPoint1(m_measurePos[0]);
        lineSrc->SetPoint2(m_measurePos[1]);
        lineSrc->Update();

        auto lineMapper = vtkSmartPointer<vtkPolyDataMapper>::New();
        lineMapper->SetInputConnection(lineSrc->GetOutputPort());
        m_measureLineActor->SetMapper(lineMapper);
        m_measureLineActor->SetVisibility(1);
    }

    // Notify DataManager to display the distance.
    auto dataManager = getModule<DataManager>();
    if (dataManager) {
        dataManager->receiveMeasurePoint(x, y, z);
    }

    updateViews();
}

// ============================================================
// Project: 2D projection of 3D meshes onto slice views
// ============================================================
void OmniNav::onProjectToggled(bool on)
{
    m_projectActive = on;

    if (!on) {
        clearProjectPipelines();
    } else {
        initProjectPipelines();
    }

    requestRender({AXIAL, CORNAL, SAGITA});
}

// ============================================================
// Threshold: mask overlay in 2D views
// ============================================================
void OmniNav::onThresholdToggled(bool on)
{
    m_thresholdOverlayActive = on;
    auto dataManager = getModule<DataManager>();
    if (!dataManager) return;

    auto contourRenderers = getContourRenderers();
    // Renderer mapping: reslice[0]=Axial→renderer[0], reslice[1]=Coronal→renderer[2], reslice[2]=Sagittal→renderer[3]
    int rendererIdx[3] = { 0, 2, 3 };

    for (int i = 0; i < 3; ++i) {
        vtkImageActor* overlayActor = dataManager->getThresholdOverlayActor(i);
        if (!overlayActor) continue;
        int ri = rendererIdx[i];
        if (ri < contourRenderers.size() && contourRenderers[ri]) {
            if (on) {
                contourRenderers[ri]->AddActor(overlayActor);
            } else {
                contourRenderers[ri]->RemoveActor(overlayActor);
            }
        }
    }

    requestRender({AXIAL, CORNAL, SAGITA});
}

void OmniNav::onLocationToggled(bool on)
{
    m_locationActive = on;
}

// ============================================================
// Slice Planes: show/hide slice planes in 3D view
// ============================================================
void OmniNav::onSlicePlanesToggled(bool on)
{
    m_slicePlanesActive = on;

    if (on) {
        // Create slice plane actors from current reslice output
        auto dataManager = getModule<DataManager>();
        if (!dataManager || dataManager->getCurrentVisualImageIndex() < 0) return;

        Image* img = dataManager->getImages()[dataManager->getCurrentVisualImageIndex()];
        const auto& reslices = img->getReslices();
        const auto& colormaps = img->getColormaps();

        for (int i = 0; i < 3 && i < (int)reslices.size(); ++i) {
            if (!m_slicePlaneActors[i]) {
                m_slicePlaneActors[i] = vtkSmartPointer<vtkImageActor>::New();
            }
            // Use the colormap output (which has the window/level applied)
            if (i < (int)colormaps.size() && colormaps[i]) {
                m_slicePlaneActors[i]->GetMapper()->SetInputConnection(
                    colormaps[i]->GetOutputPort());
            }
            m_slicePlaneActors[i]->SetVisibility(1);

            // Position the plane in 3D space using the reslice axes
            vtkMatrix4x4* axes = reslices[i]->GetResliceAxes();
            m_slicePlaneActors[i]->SetPosition(
                axes->GetElement(0, 3), axes->GetElement(1, 3), axes->GetElement(2, 3));

            m_renderers[1]->AddActor(m_slicePlaneActors[i]);
        }
    } else {
        // Remove slice plane actors
        for (int i = 0; i < 3; ++i) {
            if (m_slicePlaneActors[i]) {
                m_renderers[1]->RemoveActor(m_slicePlaneActors[i]);
            }
        }
    }

    requestRender({VIEW3D});
}

void OmniNav::updateSlicePlanes()
{
    if (!m_slicePlanesActive) return;

    auto dataManager = getModule<DataManager>();
    if (!dataManager || dataManager->getCurrentVisualImageIndex() < 0) return;

    Image* img = dataManager->getImages()[dataManager->getCurrentVisualImageIndex()];
    const auto& reslices = img->getReslices();

    for (int i = 0; i < 3 && i < (int)reslices.size(); ++i) {
        if (m_slicePlaneActors[i]) {
            vtkMatrix4x4* axes = reslices[i]->GetResliceAxes();
            m_slicePlaneActors[i]->SetPosition(
                axes->GetElement(0, 3), axes->GetElement(1, 3), axes->GetElement(2, 3));
        }
    }
}

// ============================================================
// Paint Tool: mouse handling in 2D views
// ============================================================
namespace {
class PaintInputFilter final : public QObject {
public:
    explicit PaintInputFilter(std::function<bool(QObject*, QEvent*)> f) : filter(std::move(f)) {}
private:
    std::function<bool(QObject*, QEvent*)> filter;
    bool eventFilter(QObject* target, QEvent* event) override { return filter(target, event); }
};
}

void OmniNav::onPaintToggled(bool on)
{
    m_paintStrokeView = -1;
    if (m_paintInput) qApp->removeEventFilter(m_paintInput.get());
    for (auto& picker : m_paintPickers) picker = nullptr;
    // Paint overlay actors are managed by DataManager
    auto dataManager = getModule<DataManager>();
    if (!dataManager) return;

    auto contourRenderers = getContourRenderers();
    int rendererIdx[3] = { 0, 2, 3 };
    const int row = dataManager->getCurrentVisualImageIndex();
    if (on && row >= 0 && row < static_cast<int>(dataManager->getImages().size())) {
        // Observe foreign releases/grab loss too, but only while the paint tool is enabled.
        if (!m_paintInput) m_paintInput = std::make_unique<PaintInputFilter>(
            [this](QObject* target, QEvent* e) { return filterPaintInput(target, e); });
        qApp->installEventFilter(m_paintInput.get());
        const auto actors = dataManager->getImages()[row]->getActors();
        for (int view : rendererIdx) {
            if (view >= static_cast<int>(actors.size()) || !actors[view]) continue;
            auto& picker = m_paintPickers[view];
            picker = vtkSmartPointer<vtkCellPicker>::New();
            picker->PickFromListOn();
            picker->AddPickList(actors[view]);
        }
    }

    for (int i = 0; i < 3; ++i) {
        vtkImageActor* overlayActor = dataManager->getPaintOverlayActor(i);
        if (!overlayActor) continue;
        int ri = rendererIdx[i];
        if (ri < contourRenderers.size() && contourRenderers[ri]) {
            if (on) {
                contourRenderers[ri]->AddActor(overlayActor);
            } else {
                contourRenderers[ri]->RemoveActor(overlayActor);
            }
        }
    }

    requestRender({AXIAL, CORNAL, SAGITA});
}

bool OmniNav::filterPaintInput(QObject* watched, QEvent* event)
{
    const auto type = event->type();
    if ((watched == this && (type == QEvent::WindowDeactivate || type == QEvent::Hide ||
                             type == QEvent::WindowBlocked || type == QEvent::Close)) ||
        type == QEvent::ApplicationDeactivate) {
        m_paintStrokeView = -1;
        return false;
    }
    const bool pointer = type == QEvent::MouseButtonPress || type == QEvent::MouseButtonDblClick ||
                         type == QEvent::MouseMove || type == QEvent::MouseButtonRelease;
    const bool cancel = type == QEvent::FocusOut || type == QEvent::Leave || type == QEvent::Hide ||
                        type == QEvent::UngrabMouse || type == QEvent::WindowDeactivate ||
                        type == QEvent::TouchCancel || type == QEvent::EnabledChange;
    if (!pointer && !cancel) return false;
    if (pointer && watched->isWidgetType() && m_paintStrokeView >= 0 &&
        watched != m_uiDisplays[m_paintStrokeView]->getUi().view) m_paintStrokeView = -1;
    for (int view : {AXIAL, CORNAL, SAGITA}) {
        if (!m_paintPickers[view] || watched != m_uiDisplays[view]->getUi().view) continue;
        if (cancel) {
            if (m_paintStrokeView == view) m_paintStrokeView = -1;
            break;
        }
        auto* mouse = static_cast<QMouseEvent*>(event);
        if (type == QEvent::MouseButtonPress || type == QEvent::MouseButtonDblClick) {
            m_paintStrokeView = -1;
            if (mouse->button() != Qt::LeftButton || mouse->buttons() != Qt::LeftButton) break;
            if (handlePaintMouse(view, mouse->localPos())) m_paintStrokeView = view;
            return true; // A paint press must not also start the VTK navigation gesture.
        }
        if (m_paintStrokeView != view) break;
        if (type == QEvent::MouseButtonRelease || mouse->buttons() != Qt::LeftButton) {
            m_paintStrokeView = -1;
            return type == QEvent::MouseButtonRelease && mouse->button() == Qt::LeftButton;
        }
        if (!handlePaintMouse(view, mouse->localPos())) m_paintStrokeView = -1;
        return true;
    }
    return false;
}

bool OmniNav::handlePaintMouse(int view, const QPointF& local)
{
    auto manager = getModule<DataManager>();
    auto* widget = m_uiDisplays[view]->getUi().view;
    auto* renderer = m_renderers[view].GetPointer();
    auto* picker = m_paintPickers[view].GetPointer();
    if (!manager || !manager->isPaintActive() || !widget->isVisible() || !widget->isEnabled() ||
        !renderer || !picker || !(local.x() >= 0 && local.x() < widget->width() &&
                                 local.y() >= 0 && local.y() < widget->height())) return false;
    auto* imageProp = picker->GetPickList()->GetLastProp();
    if (!imageProp || !imageProp->GetVisibility() || !imageProp->GetPickable() || !renderer->HasViewProp(imageProp)) return false;
    // Qt positions are logical, top-left; VTK picks framebuffer pixels from the bottom-left.
    const auto* size = m_vtkRenderWindows[view]->GetSize();
    if (size[0] <= 0 || size[1] <= 0) return false;
    const int x = static_cast<int>(local.x() * size[0] / widget->width());
    const int y = size[1] - 1 - static_cast<int>(local.y() * size[1] / widget->height());
    if (!picker->Pick(x, y, 0, renderer) || picker->GetViewProp() != imageProp) return false;
    return manager->paintSliceHit(view, imageProp, picker->GetMapperPosition());
}

// ============================================================
// Reset Camera
// ============================================================
void OmniNav::onResetCamera()
{
    for (const auto& renderer : m_renderers) {
        resetCameraToBounds(renderer);
    }
    updateViews();
}

void OmniNav::clearProjectPipelines()
{
    auto contourRenderers = getContourRenderers();
    for (auto& p : m_projectPipelines) {
        if (p.actor && p.contourRendererIdx >= 0 && p.contourRendererIdx < contourRenderers.size()) {
            if (contourRenderers[p.contourRendererIdx]) {
                contourRenderers[p.contourRendererIdx]->RemoveActor(p.actor);
            }
        }
    }
    m_projectPipelines.clear();
}

void OmniNav::initProjectPipelines()
{
    if (!m_projectActive) return;

    auto dataManager = getModule<DataManager>();
    if (!dataManager) return;

    auto contourRenderers = getContourRenderers();
    if (contourRenderers.size() < 4) return;

    // Remove old pipelines.
    clearProjectPipelines();

    const std::vector<Model3D*>& meshes = dataManager->getMeshes();
    if (meshes.empty()) return;

    // Read zOffset from config.
    double zOffset = 0.0;
    QJsonObject baseConfig = getConfig();
    if (baseConfig.contains("display") && baseConfig["display"].isObject()) {
        QJsonObject displayObj = baseConfig["display"].toObject();
        if (displayObj.contains("geometry") && displayObj["geometry"].isObject()) {
            QJsonObject geoObj = displayObj["geometry"].toObject();
            if (geoObj.contains("line_actor_z_offset")) {
                zOffset = geoObj["line_actor_z_offset"].toDouble();
            }
        }
    }

    // Cutting normals and target contour renderer indices.
    double normals[3][3] = {{0, 0, 1}, {1, 0, 0}, {0, 1, 0}};
    // n=0 (Axial) → renderer 0, n=1 (Sagittal/X) → renderer 3, n=2 (Coronal/Y) → renderer 2
    int rendererIdx[3] = {0, 3, 2};

    const double* cc = getLineCenter();

    // Compute image center (reslice origin base).
    double center_x = 0, center_y = 0, center_z = 0;
    const auto& images = dataManager->getImages();
    int visIdx = dataManager->getCurrentVisualImageIndex();
    if (visIdx >= 0 && visIdx < (int)images.size() && images[visIdx]) {
        vtkImageData* img = images[visIdx]->getImageData();
        if (img) {
            double imgOrigin[3], imgSpacing[3];
            int imgExtent[6];
            img->GetOrigin(imgOrigin);
            img->GetSpacing(imgSpacing);
            img->GetExtent(imgExtent);
            center_x = imgOrigin[0] + 0.5 * (imgExtent[0] + imgExtent[1]) * imgSpacing[0];
            center_y = imgOrigin[1] + 0.5 * (imgExtent[2] + imgExtent[3]) * imgSpacing[1];
            center_z = imgOrigin[2] + 0.5 * (imgExtent[4] + imgExtent[5]) * imgSpacing[2];
        }
    }

    for (Model3D* mesh : meshes) {
        if (!mesh || !mesh->getPolydata() || !mesh->getActor()) continue;
        if (!mesh->getActor()->GetVisibility()) continue;

        vtkPolyData* polyData = mesh->getPolydata();
        const double* c = mesh->getColor();

        for (int n = 0; n < 3; ++n) {
            ProjectPipeline p;

            // 1. Plane (origin set below to reslice origin).
            p.plane = vtkSmartPointer<vtkPlane>::New();
            p.plane->SetNormal(normals[n][0], normals[n][1], normals[n][2]);

            // 2. Cutter.
            p.cutter = vtkSmartPointer<vtkCutter>::New();
            p.cutter->SetCutFunction(p.plane);
            p.cutter->SetInputData(polyData);

            // 3. Mapper — connect directly to cutter (no transform filter).
            auto mapper = vtkSmartPointer<vtkPolyDataMapper>::New();
            mapper->SetInputConnection(p.cutter->GetOutputPort());

            // 4. Actor with UserTransform for coordinate mapping.
            p.actor = vtkSmartPointer<vtkActor>::New();
            p.actor->SetMapper(mapper);
            p.actor->GetProperty()->SetLineWidth(4);
            p.actor->GetProperty()->SetColor(c[0], c[1], c[2]);
            p.actor->GetProperty()->SetOpacity(mesh->getOpacity());

            p.contourRendererIdx = rendererIdx[n];
            p.normalAxis = n == 0 ? 2 : (n == 1 ? 0 : 1);

            // Compute reslice origin (matches adjustActors: only one component updated per reslice).
            double cx = cc[0], cy = cc[1], cz = cc[2];
            double rcx, rcy, rcz;
            if (p.normalAxis == 2) {
                // Axial: Z updated by scrollbar[0], X/Y at image center.
                rcx = center_x; rcy = center_y; rcz = cz;
            } else if (p.normalAxis == 0) {
                // Sagittal: X updated by scrollbar[3], Y/Z at image center.
                rcx = cx; rcy = center_y; rcz = center_z;
            } else {
                // Coronal: Y updated by scrollbar[2], X/Z at image center.
                rcx = center_x; rcy = cy; rcz = center_z;
            }

            p.plane->SetOrigin(rcx, rcy, rcz);

            // Precompute rotation+scale matrix (constant for each view).
            auto rs = vtkSmartPointer<vtkTransform>::New();
            rs->PostMultiply();
            if (p.normalAxis == 2) {
                rs->Scale(1, -1, 1);
            } else if (p.normalAxis == 0) {
                rs->RotateZ(-90);
                rs->RotateX(-90);
                rs->Scale(-1, 1, 1);
            } else {
                rs->RotateX(-90);
                rs->Scale(-1, 1, 1);
            }
            p.rotScaleMatrix = vtkSmartPointer<vtkMatrix4x4>::New();
            p.rotScaleMatrix->DeepCopy(rs->GetMatrix());

            // Create cached transform with initial translation.
            p.cachedTransform = vtkSmartPointer<vtkTransform>::New();
            p.cachedTransform->SetMatrix(p.rotScaleMatrix);
            p.cachedTransform->Translate(-rcx, -rcy, -rcz);

            p.actor->SetUserTransform(p.cachedTransform);
            p.sourceMesh = mesh;

            // Store initial origin for change detection.
            p.lastOrigin[0] = rcx;
            p.lastOrigin[1] = rcy;
            p.lastOrigin[2] = rcz;

            // Add to contour renderer.
            if (contourRenderers[p.contourRendererIdx]) {
                contourRenderers[p.contourRendererIdx]->AddActor(p.actor);
            }

            m_projectPipelines.push_back(p);
        }
    }

    syncContourAppearance();
}

void OmniNav::updateProjectSlice()
{
    if (!m_projectActive || m_projectPipelines.empty()) return;

    auto dataManager = getModule<DataManager>();
    if (!dataManager) return;

    const double* cc = getLineCenter();
    double cx = cc[0], cy = cc[1], cz = cc[2];

    // Compute the reslice origin for each view.
    // adjustActors only updates one component per reslice:
    //   Axial (i=0):   origin = (center_x, center_y, cz)
    //   Coronal (i=1): origin = (center_x, cy, cz)
    //   Sagittal (i=2): origin = (cx, center_y, cz)
    // The contour must be cut at the reslice origin to align with the image.
    const auto& images = dataManager->getImages();
    int visIdx = dataManager->getCurrentVisualImageIndex();
    double center_x = 0, center_y = 0, imageCenterZ = 0;
    if (visIdx >= 0 && visIdx < (int)images.size() && images[visIdx]) {
        vtkImageData* img = images[visIdx]->getImageData();
        if (img) {
            double origin[3], spacing[3];
            int extent[6];
            img->GetOrigin(origin);
            img->GetSpacing(spacing);
            img->GetExtent(extent);
            center_x = origin[0] + 0.5 * (extent[0] + extent[1]) * spacing[0];
            center_y = origin[1] + 0.5 * (extent[2] + extent[3]) * spacing[1];
            imageCenterZ = origin[2] + 0.5 * (extent[4] + extent[5]) * spacing[2];
        }
    }

    // Read actual reslice origins (adjustActors only updates one component per reslice).
    // Axial (i=0):   origin = (center_x, center_y, cz)  — Z updated by adjustActors
    // Coronal (i=1): origin = (center_x, cy, center_z)  — Y updated, Z stays at image center
    // Sagittal (i=2): origin = (cx, center_y, center_z) — X updated, Z stays at image center
    double resliceOrigins[3][3] = {
        {center_x, center_y, cz},      // Axial: Z from scrollbar[0]
        {center_x, cy, imageCenterZ},  // Coronal: Y from scrollbar[2]
        {cx, center_y, imageCenterZ}   // Sagittal: X from scrollbar[3]
    };

    std::bitset<ALLWIN> changedViews;

    for (auto& p : m_projectPipelines) {
        // Use reslice origin (not crosshair) so contour aligns with image.
        double rcx, rcy, rcz;
        if (p.normalAxis == 2) {
            rcx = resliceOrigins[0][0]; rcy = resliceOrigins[0][1]; rcz = resliceOrigins[0][2];
        } else if (p.normalAxis == 0) {
            rcx = resliceOrigins[2][0]; rcy = resliceOrigins[2][1]; rcz = resliceOrigins[2][2];
        } else {
            rcx = resliceOrigins[1][0]; rcy = resliceOrigins[1][1]; rcz = resliceOrigins[1][2];
        }

        // Skip if origin hasn't changed.
        if (std::abs(rcx - p.lastOrigin[0]) < 1e-6 &&
            std::abs(rcy - p.lastOrigin[1]) < 1e-6 &&
            std::abs(rcz - p.lastOrigin[2]) < 1e-6) {
            continue;
        }

        p.lastOrigin[0] = rcx;
        p.lastOrigin[1] = rcy;
        p.lastOrigin[2] = rcz;

        p.plane->SetOrigin(rcx, rcy, rcz);

        // Reuse cached transform: set rotation+scale, then apply new translation.
        p.cachedTransform->Identity();
        p.cachedTransform->SetMatrix(p.rotScaleMatrix);
        p.cachedTransform->Translate(-rcx, -rcy, -rcz);
        p.cachedTransform->Modified();

        changedViews.set(p.contourRendererIdx);
    }

    for (int view : {AXIAL, CORNAL, SAGITA}) {
        if (changedViews.test(view)) {
            updateContourClipping(view);
            requestRender({view});
        }
    }
}

void OmniNav::syncContourAppearance()
{
    // Sync contour properties with source mesh.
    for (auto& p : m_projectPipelines) {
        if (p.sourceMesh && p.sourceMesh->getActor()) {
            p.actor->SetVisibility(p.sourceMesh->getActor()->GetVisibility());
            const double* c = p.sourceMesh->getColor();
            p.actor->GetProperty()->SetColor(c[0], c[1], c[2]);
            p.actor->GetProperty()->SetOpacity(p.sourceMesh->getOpacity());
        }
    }

    for (int view : {AXIAL, CORNAL, SAGITA}) {
        updateContourClipping(view);
    }
}

void OmniNav::updateContourClipping(int view)
{
    // Expand the clipping range so the cut contour stays visible.
    if (view < m_renderers.size() && m_renderers[view]) {
        if (auto* camera = m_renderers[view]->GetActiveCamera()) {
            camera->SetClippingRange(0.01, 5000.0);
        }
    }
}

void OmniNav::onUpdateSlice(int view_num)
{
    auto dataManager = getModule<DataManager>();
    if (!dataManager)  return;
    const int index = dataManager->getCurrentVisualImageIndex();
    const auto& images = dataManager->getImages();
    if (index < 0 || index >= static_cast<int>(images.size())) return;
    Image* image = images[index];
    vtkImageData* vtk_img = image->getImageData();

    int extent[6];
    double spacing[3];
    double origin[3];

    vtk_img->GetExtent(extent);
    vtk_img->GetSpacing(spacing);
    vtk_img->GetOrigin(origin);

    double tmp_lineCenter[3] = {
        spacing[0] * (m_uiDisplays[3]->getUi().scrollbar->value() + extent[0]) + origin[0],
        spacing[1] * (m_uiDisplays[2]->getUi().scrollbar->value() + extent[2]) + origin[1],
        spacing[2] * (m_uiDisplays[0]->getUi().scrollbar->value() + extent[4]) + origin[2]
    };

    double diff[3] = {
        tmp_lineCenter[0] - m_lineCenter[0],
        tmp_lineCenter[1] - m_lineCenter[1],
        tmp_lineCenter[2] - m_lineCenter[2]
    };

    for (int i = 0; i < 3; i++)
    {
        m_lineActors[i]->AddPosition(diff[0], diff[1], diff[2]);
    }

    m_lineActors[3]->AddPosition(diff[0], 0, 0);
    m_lineActors[4]->AddPosition(0, -diff[1], 0);
    m_lineActors[5]->AddPosition(0, diff[2], 0);
    m_lineActors[6]->AddPosition(-diff[0], 0, 0);
    m_lineActors[7]->AddPosition(0, diff[2], 0);
    m_lineActors[8]->AddPosition(-diff[1], 0, 0);

    m_lineCenter[0] = tmp_lineCenter[0];
    m_lineCenter[1] = tmp_lineCenter[1];
    m_lineCenter[2] = tmp_lineCenter[2];

    double adjustPos[3] = { m_lineCenter[0], m_lineCenter[1], m_lineCenter[2] };
    const auto changedSlices = image->adjustActors(adjustPos);

    // Update 2D projection if active.
    if (m_projectActive) {
        updateProjectSlice();
    }

    // Sync threshold mask overlay with current slice position.
    if (m_thresholdOverlayActive) {
        dataManager->syncThresholdResliceAxes();
    }

    // Sync paint overlay with current slice position.
    if (dataManager->isPaintActive()) {
        dataManager->syncPaintResliceAxes();
    }

    // Update slice planes in 3D view.
    if (m_slicePlanesActive && changedSlices.any()) {
        updateSlicePlanes();
        requestRender({VIEW3D});
    }

    updateView(view_num);
    const int sliceViews[] = {AXIAL, CORNAL, SAGITA};
    for (size_t i = 0; i < changedSlices.size(); ++i) {
        if (changedSlices.test(i)) requestRender({sliceViews[i]});
    }
}


void OmniNav::onUpdate3DOpacity()
{
    applyVolumeOpacity();
    if (m_opacityVolume) requestRender({VIEW3D});
}

void OmniNav::updateSliceByLeftClicking0(vtkObject* caller, unsigned long eventId, void* callData)
{
    auto dataManager = getModule<DataManager>();
    if (!dataManager)  return;
    if (dataManager->getCurrentVisualImageIndex() == -1 || m_cross_line_sign == 0)
    {
        return;
    }

    int* click_pos = m_irens[0]->GetEventPosition();
    m_picker->Pick(click_pos[0], click_pos[1], 0, m_renderers[0]);

    double pos[3];
    m_picker->GetPickPosition(pos);

    vtkImageData* vtk_img = dataManager->getImages()[dataManager->getCurrentVisualImageIndex()]->getImageData();
    int extent[6];
    double spacing[3];
    double origin[3];
    vtk_img->GetExtent(extent);
    vtk_img->GetSpacing(spacing);
    vtk_img->GetOrigin(origin);

    // The picker returns world coordinates at the clicked point on the image actor.
    // The image actor is at the origin, and reslice output pixel (u,v) is at world (u,v,0).
    // For Axial reslice (direction=0): X axis = world X, Y axis = world -Y.
    // Reslice output (u, v) maps to volume: volX = u + center_x, volY = -v + center_y.
    // The picker returns (pos[0], pos[1], 0) = (u, v, 0).
    double center_x = origin[0] + 0.5 * (extent[0] + extent[1]) * spacing[0];
    double center_y = origin[1] + 0.5 * (extent[2] + extent[3]) * spacing[1];
    double volX = pos[0] + center_x;
    double volY = -pos[1] + center_y;

    int val3 = static_cast<int>((volX - origin[0]) / spacing[0]) - extent[0];
    int val2 = static_cast<int>((volY - origin[1]) / spacing[1]) - extent[2];

    m_uiDisplays[3]->getUi().scrollbar->setValue(val3);
    m_uiDisplays[2]->getUi().scrollbar->setValue(val2);
}

void OmniNav::updateSliceByLeftClicking1(vtkObject* caller, unsigned long eventId, void* callData)
{
    int* click_pos = m_irens[1]->GetEventPosition();
    m_picker->Pick(click_pos[0], click_pos[1], 0, m_renderers[1]);

    double pos[3];
    m_picker->GetPickPosition(pos);

    // Location mode: output picked world coordinates to info panel.
    if (m_locationActive) {
        auto dataManager = getModule<DataManager>();
        if (dataManager) {
            dataManager->printInfo(QString("3D Pick: (%1, %2, %3)")
                .arg(pos[0], 0, 'f', 2)
                .arg(pos[1], 0, 'f', 2)
                .arg(pos[2], 0, 'f', 2));
        }
        return;
    }

    auto dataManager = getModule<DataManager>();
    if (!dataManager) return;
    if (dataManager->getCurrentVisualImageIndex() == -1 || m_cross_line_sign != 2) return;

    vtkImageData* vtk_img = dataManager->getImages()[dataManager->getCurrentVisualImageIndex()]->getImageData();
    double spacing[3];
    vtk_img->GetSpacing(spacing);

    int val0 = m_uiDisplays[0]->getUi().scrollbar->value() + static_cast<int>((pos[2] - m_lineCenter[2]) / spacing[2]);
    int val2 = m_uiDisplays[2]->getUi().scrollbar->value() + static_cast<int>((pos[1] - m_lineCenter[1]) / spacing[1]);
    int val3 = m_uiDisplays[3]->getUi().scrollbar->value() + static_cast<int>((pos[0] - m_lineCenter[0]) / spacing[0]);

    m_uiDisplays[0]->getUi().scrollbar->setValue(val0);
    m_uiDisplays[2]->getUi().scrollbar->setValue(val2);
    m_uiDisplays[3]->getUi().scrollbar->setValue(val3);
}



void OmniNav::updateSliceByRightClicking1(vtkObject* caller, unsigned long eventId, void* callData)
{
    if (!m_measureActive) return;

    auto irens = getIrens();
    auto renderers = getRenderers();
    auto picker = getPicker();

    if (irens.size() < 2 || !irens[1] || renderers.size() < 2 || !renderers[1] || !picker) return;

    int* clickPos = irens[1]->GetEventPosition();
    if (!picker->Pick(clickPos[0], clickPos[1], 0, renderers[1]) || !picker->GetViewProp()) return;

    double pos[3];
    picker->GetPickPosition(pos);

    if (std::isfinite(pos[0]) && std::isfinite(pos[1]) && std::isfinite(pos[2]))
        updateMeasurePoint(pos[0], pos[1], pos[2]);
}


void OmniNav::updateSliceByLeftClicking2(vtkObject* caller, unsigned long eventId, void* callData)
{
    auto dataManager = getModule<DataManager>();
    if (!dataManager) return;
    if (dataManager->getCurrentVisualImageIndex() == -1 || m_cross_line_sign == 0) return;

    int* click_pos = m_irens[2]->GetEventPosition();
    m_picker->Pick(click_pos[0], click_pos[1], 0, m_renderers[2]);

    double pos[3];
    m_picker->GetPickPosition(pos);

    vtkImageData* vtk_img = dataManager->getImages()[dataManager->getCurrentVisualImageIndex()]->getImageData();
    int extent[6];
    double spacing[3];
    double origin[3];
    vtk_img->GetExtent(extent);
    vtk_img->GetSpacing(spacing);
    vtk_img->GetOrigin(origin);

    // Coronal reslice (direction=1): u=-volX+cx, v=volZ-cz. Picked (u,v) = (pos[0], pos[1]).
    // volX = -pos[0] + cx_reslice, volZ = pos[1] + cz_reslice.
    // But reslice origin X = center_x (constant), Z = center_z (constant).
    // So: volX = -pos[0] + center_x, volZ = pos[1] + center_z.
    double center_x = origin[0] + 0.5 * (extent[0] + extent[1]) * spacing[0];
    double center_z = origin[2] + 0.5 * (extent[4] + extent[5]) * spacing[2];
    double volX = -pos[0] + center_x;
    double volZ = pos[1] + center_z;

    int val3 = static_cast<int>((volX - origin[0]) / spacing[0]) - extent[0];
    int val0 = static_cast<int>((volZ - origin[2]) / spacing[2]) - extent[4];

    m_uiDisplays[3]->getUi().scrollbar->setValue(val3);
    m_uiDisplays[0]->getUi().scrollbar->setValue(val0);
}



void OmniNav::updateSliceByLeftClicking3(vtkObject* caller, unsigned long eventId, void* callData)
{
    auto dataManager = getModule<DataManager>();
    if (!dataManager) return;
    if (dataManager->getCurrentVisualImageIndex() == -1 || m_cross_line_sign == 0) return;

    int* click_pos = m_irens[3]->GetEventPosition();
    m_picker->Pick(click_pos[0], click_pos[1], 0, m_renderers[3]);

    double pos[3];
    m_picker->GetPickPosition(pos);

    vtkImageData* vtk_img = dataManager->getImages()[dataManager->getCurrentVisualImageIndex()]->getImageData();
    int extent[6];
    double spacing[3];
    double origin[3];
    vtk_img->GetExtent(extent);
    vtk_img->GetSpacing(spacing);
    vtk_img->GetOrigin(origin);

    // Sagittal reslice (direction=2): u=-volY+cy, v=volZ-cz. Picked (u,v) = (pos[0], pos[1]).
    // volY = -pos[0] + center_y, volZ = pos[1] + center_z.
    double center_y = origin[1] + 0.5 * (extent[2] + extent[3]) * spacing[1];
    double center_z = origin[2] + 0.5 * (extent[4] + extent[5]) * spacing[2];
    double volY = -pos[0] + center_y;
    double volZ = pos[1] + center_z;

    int val2 = static_cast<int>((volY - origin[1]) / spacing[1]) - extent[2];
    int val0 = static_cast<int>((volZ - origin[2]) / spacing[2]) - extent[4];

    m_uiDisplays[2]->getUi().scrollbar->setValue(val2);
    m_uiDisplays[0]->getUi().scrollbar->setValue(val0);
}

void OmniNav::onChangeVolumeVisualState(bool state)
{
    if (!m_renderers[1]) return;

    vtkVolumeCollection* volumes = m_renderers[1]->GetVolumes();
    volumes->InitTraversal();
    vtkVolume* volume = volumes->GetNextVolume();

    while (volume)
    {
        if (state)
            volume->VisibilityOn();
        else
            volume->VisibilityOff();

        volume = volumes->GetNextVolume();
    }

    requestRender({VIEW3D});
}


