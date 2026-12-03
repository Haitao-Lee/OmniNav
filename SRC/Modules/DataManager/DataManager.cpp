#include "UiTheme.h"
#include "DataManager.h"
#include "DataActionExports.h"
#include <QMessageBox>
#include <QCloseEvent>
#include <QJsonDocument>
#include <QJsonArray>
#include <QJsonObject>
#include <QDebug>
#include <QFile>
#include <QFileInfo>
#include <QDir>
#include <QDirIterator>
#include <QCoreApplication>
#include <QFileDialog>
#include <QStandardPaths>
#include <QColorDialog>
#include <QListView>
#include <QSignalBlocker>
#include <QSaveFile>
#include <QLineEdit>
#include <QStyledItemDelegate>
#include <algorithm>
#include <cmath>
#include <limits>
#include <vtkNIFTIImageWriter.h>
#include <vtkNew.h>
#include <vtkErrorCode.h>
#include <vtkFeatureEdges.h>
#include <vtkPolyDataConnectivityFilter.h>
#include <vtkPolyDataNormals.h>
#include <vtkTriangleFilter.h>
#include <vtkMetaImageWriter.h>
#include <vtkSphereSource.h>
#include <vtkLineSource.h>
#include <vtkPolyDataMapper.h>
#include <vtkProperty.h>
#include <vtkActor.h>
#include <vtkMassProperties.h>
#include <vtkAlgorithmOutput.h>
#include <vtkImageMapper3D.h>
#include <vtkImageStencil.h>
#include <vtkPlane.h>
#include <vtkPlaneCutter.h>
#include <vtkTransformPolyDataFilter.h>
#include <vtkCompositePolyDataMapper.h>
#include "GeometryUtils.h"
#include <vtksys/SystemTools.hxx>
#include <vtkSTLWriter.h>
#include <vtkOBJWriter.h>
#include <vtkPLYWriter.h>
#include <vtkPolyDataWriter.h>
#include <vtkTransform.h>
#include <vtkTransformPolyDataFilter.h>


namespace {
// Keep the compact table display, but never seed an editor from rounded presentation text.
class NumericDataEditor final : public QStyledItemDelegate {
public:
    NumericDataEditor(DataManager& manager, QTableWidget* table) : QStyledItemDelegate(table), manager_(manager) {}
    void setEditorData(QWidget* editor, const QModelIndex& index) const override {
        auto* line = qobject_cast<QLineEdit*>(editor);
        const int row = index.row();
        if (!line || row < 0) return QStyledItemDelegate::setEditorData(editor, index);
        auto number = [](double x) { return QString::number(x, 'g', std::numeric_limits<double>::max_digits10); };
        QStringList parts;
        if (index.model() == manager_.getUi().landmark_tw->model() && row < static_cast<int>(manager_.getLandmarks().size())) {
            const auto* xyz = manager_.getLandmarks()[row]->getCoordinates();
            for (int i = 0; i < 3; ++i) parts << number(xyz[i]);
            line->setText(parts.join(", "));
        } else if (index.model() == manager_.getUi().transform_tw->model() && row < static_cast<int>(manager_.getOmniTransforms().size())) {
            const auto& matrix = manager_.getOmniTransforms()[row]->getValueRef();
            for (int r = 0; r < 4; ++r) {
                QStringList columns;
                for (int c = 0; c < 4; ++c) columns << number(matrix(r, c));
                parts << columns.join(", ");
            }
            line->setText("[" + parts.join("; ") + "]");
        } else {
            return QStyledItemDelegate::setEditorData(editor, index);
        }
        line->selectAll();
    }
private:
    DataManager& manager_;
};
}

DataManager::DataManager(QWidget* parent)
    : BaseModule(parent)
{
    ui.setupUi(this);
    loadConfig();
    init();
    createActions();
}

DataManager::~DataManager()
{
    for (auto img : m_images) delete img;
    for (auto mesh : m_meshes) delete mesh;
    for (auto lm : m_landmarks) delete lm;
    for (auto tool : m_tools) delete tool;
    for (auto transform : m_transforms) delete transform;
}

void DataManager::init() {
    initButton();
    initSplitters();
    initDataWidget();
    initProperty();
}

void DataManager::initButton()
{
    UiTheme::controls(ui.centralwidget);
    for (auto* row : {ui.horizontalLayout_16, ui.horizontalLayout_17, ui.horizontalLayout_19,
                      ui.horizontalLayout_22, ui.horizontalLayout_20}) {
        for (int i = row->count() - 1; i >= 0; --i)
            if (row->itemAt(i)->spacerItem()) delete row->takeAt(i);
        row->setContentsMargins(5, 6, 5, 6);
        row->setSpacing(4);
        for (int i = 0; i < row->count(); ++i) row->setStretch(i, 1);
    }
    ui.gridLayout_5->setAlignment(Qt::AlignTop);
    ui.operation_box->setMaximumHeight(ui.operation_box->sizeHint().height());
}


void DataManager::initSplitters()
{
    m_vsplitter = new QSplitter(Qt::Vertical, this);

    m_vsplitter->addWidget(ui.operation_box);
    m_vsplitter->addWidget(ui.databox);
    m_vsplitter->addWidget(ui.tabWidget);

    m_vsplitter->setHandleWidth(0);
    m_vsplitter->setContentsMargins(0, 0, 0, 0);
    m_vsplitter->setChildrenCollapsible(true);

    m_vsplitter->setStretchFactor(0, 30);
    m_vsplitter->setStretchFactor(1, 70);
    m_vsplitter->setStretchFactor(2, 60);
    m_vsplitter->setSizes({400, 1400, 1200});

    if (ui.centralwidget->layout()) {
        ui.centralwidget->layout()->setContentsMargins(0, 0, 0, 0);
        ui.centralwidget->layout()->setSpacing(0);
        ui.centralwidget->layout()->replaceWidget(ui.module_widget, m_vsplitter);
    }

    ui.module_widget->hide();
    m_vsplitter->setMouseTracking(true);
}


void DataManager::initDataWidget()
{
    ui.image_tw->setEditTriggers(QAbstractItemView::NoEditTriggers);
    ui.mesh_tw->setEditTriggers(QAbstractItemView::NoEditTriggers);
    ui.landmark_tw->setEditTriggers(QAbstractItemView::DoubleClicked | QAbstractItemView::EditKeyPressed);
    // Rows are indexed by capture order and are also used for point pairing.
    ui.landmark_tw->setSortingEnabled(false);
    for (auto* table : {ui.landmark_tw, ui.transform_tw})
        table->setItemDelegateForColumn(1, new NumericDataEditor(*this, table));
    ui.tool_tw->setEditTriggers(QAbstractItemView::NoEditTriggers);
    ui.transform_tw->setEditTriggers(QAbstractItemView::NoEditTriggers);   
}


void DataManager::initProperty()
{    
    m_lut2d = vtkSmartPointer<vtkLookupTable>::New();
    m_lut2d->SetRange(m_lower2Dvalue, m_upper2Dvalue);
    m_lut2d->SetValueRange(0.0, 1.0);
    m_lut2d->SetSaturationRange(0.0, 0.0);
    m_lut2d->SetRampToLinear();
    m_lut2d->Build();

    m_ctf3d = vtkSmartPointer<vtkColorTransferFunction>::New();
    m_ctf3d->AddRGBPoint(m_lower3Dvalue, m_volColors[0][0], m_volColors[0][1], m_volColors[0][2]);
    m_ctf3d->AddRGBPoint((m_lower3Dvalue + static_cast<double>(m_upper3Dvalue)) / 2.0, m_volColors[1][0], m_volColors[1][1], m_volColors[1][2]);
    m_ctf3d->AddRGBPoint(m_upper3Dvalue, m_volColors[2][0], m_volColors[2][1], m_volColors[2][2]);

    m_pwf3d = vtkSmartPointer<vtkPiecewiseFunction>::New();
    m_pwf3d->AddPoint(m_lower3Dvalue, 1.0);
    m_pwf3d->AddPoint(m_lower3Dvalue + 1.0, 0.5 * m_volOpacity);
    m_pwf3d->AddPoint((m_lower3Dvalue + static_cast<double>(m_upper3Dvalue)) / 2.0, 0.7 * m_volOpacity);
    m_pwf3d->AddPoint(m_upper3Dvalue - 1.0, 0.8 * m_volOpacity);
    m_pwf3d->AddPoint(m_upper3Dvalue, m_volOpacity);
    m_pwf3d->ClampingOff();
    m_appliedVolumeRange = {m_lower3Dvalue, m_upper3Dvalue};

    // Threshold segmentation pipeline (initially inactive)
    m_thresholdLut = vtkSmartPointer<vtkLookupTable>::New();
    m_thresholdLut->SetNumberOfTableValues(2);
    m_thresholdLut->SetTableValue(0, 0.0, 0.0, 0.0, 0.0);  // transparent
    m_thresholdLut->SetTableValue(1, 0.0, 1.0, 0.0, 0.5);  // semi-transparent green
    m_thresholdLut->SetTableRange(0, 1);
    m_thresholdLut->Build();

    m_imageThreshold = vtkSmartPointer<vtkImageThreshold>::New();
    m_imageThreshold->ThresholdBetween(m_lower3Dvalue, m_upper3Dvalue);
    m_imageThreshold->SetInValue(1);
    m_imageThreshold->SetOutValue(0);
    m_imageThreshold->SetOutputScalarTypeToUnsignedChar();

    UiTheme::swatch(ui.color3D_btn_top, m_top3DColor.isValid() ? m_top3DColor : QColor("#4d4d73"));
    UiTheme::swatch(ui.color3D_btn_bot, m_bottom3DColor.isValid() ? m_bottom3DColor : QColor("#292936"));

    const int minRange = m_displayMinimum;
    const int maxRange = m_displayMaximum;

    ui.lower2Dbox->setRange(minRange, maxRange);
    ui.lower2Dbar->setRange(minRange, maxRange);
    ui.upper2Dbox->setRange(minRange, maxRange);
    ui.upper2Dbar->setRange(minRange, maxRange);

    ui.lower3Dbox->setRange(minRange, maxRange);
    ui.lower3Dbar->setRange(minRange, maxRange);
    ui.upper3Dbox->setRange(minRange, maxRange);
    ui.upper3Dbar->setRange(minRange, maxRange);

    ui.lower2Dbox->setValue(m_lower2Dvalue);
    ui.lower2Dbar->setValue(m_lower2Dvalue);
    
    ui.upper2Dbox->setValue(m_upper2Dvalue);
    ui.upper2Dbar->setValue(m_upper2Dvalue);

    ui.lower3Dbox->setValue(m_lower3Dvalue);
    ui.lower3Dbar->setValue(m_lower3Dvalue);

    ui.upper3Dbox->setValue(m_upper3Dvalue);
    ui.upper3Dbar->setValue(m_upper3Dvalue);

    if (ui.orientation_cbb) {
        UiTheme::field(ui.orientation_cbb);
        ui.orientation_cbb->setView(new QListView());
    }
}


void DataManager::loadConfig()
{
    QString path = QCoreApplication::applicationDirPath() + "/DataManager_config.json";
    QFile file(path);

    if (file.open(QIODevice::ReadOnly)) {
        QByteArray data = file.readAll();
        QJsonDocument doc = QJsonDocument::fromJson(data);
        
        if (doc.isObject()) {
            m_config = doc.object();
            QJsonObject dmConfig = m_config["DataManager"].toObject();
            QJsonObject thresholds = dmConfig["thresholds"].toObject();
            QJsonObject volProp = dmConfig["volume_property"].toObject();
            
            m_volOpacity = std::clamp(volProp["opacity"].toDouble(1.0), 0.0, 1.0);

            const auto range = dmConfig["range"].toObject();
            const int minValue = range["minimum"].toInt(m_displayMinimum);
            const int maxValue = range["maximum"].toInt(m_displayMaximum);
            if (minValue < maxValue &&
                static_cast<qint64>(maxValue) - minValue <= std::numeric_limits<int>::max()) {
                m_displayMinimum = minValue;
                m_displayMaximum = maxValue;
            }
            const auto threshold = [&](const char* name, int fallback) {
                return std::clamp(thresholds[name].toInt(fallback), m_displayMinimum, m_displayMaximum);
            };
            m_lower2Dvalue = threshold("lower_2d_value", m_lower2Dvalue);
            m_upper2Dvalue = threshold("upper_2d_value", m_upper2Dvalue);
            m_lower3Dvalue = threshold("lower_3d_value", m_lower3Dvalue);
            m_upper3Dvalue = threshold("upper_3d_value", m_upper3Dvalue);
            if (m_lower2Dvalue > m_upper2Dvalue) std::swap(m_lower2Dvalue, m_upper2Dvalue);
            if (m_lower3Dvalue > m_upper3Dvalue) std::swap(m_lower3Dvalue, m_upper3Dvalue);

            QJsonArray colorsArr = volProp["colors"].toArray();
            if (colorsArr.size() >= 3) {
                auto parseColor = [&](const QJsonArray& arr, int idx) {
                    if (arr.size() >= 3) {
                        for (int i = 0; i < 3; ++i) {
                            m_volColors[idx][i] = std::clamp(arr[i].toDouble(1.0), 0.0, 1.0);
                        }
                    }
                };
                parseColor(colorsArr[0].toArray(), 0);
                parseColor(colorsArr[1].toArray(), 1);
                parseColor(colorsArr[2].toArray(), 2);
            }
        } else {
            qWarning() << "Invalid Data Manager config; using defaults:" << path;
        }
        file.close();
    } else {
        qWarning() << "Failed to load config file:" << path;
    }
}


void DataManager::createActions()
{ 
    connect(ui.add_img_btn, &QPushButton::clicked, this, &DataManager::onAddImage);
    connect(ui.delete_img_btn, &QPushButton::clicked, this, &DataManager::onDeleteImage);
    connect(ui.export_img_btn, &QPushButton::clicked, this, &DataManager::onExportImage);

    connect(ui.add_model_btn, &QPushButton::clicked, this, &DataManager::onAdd3Dmodel);
    connect(ui.delete_model_btn, &QPushButton::clicked, this, &DataManager::onDelete3Dmodel);
    connect(ui.export_model_btn, &QPushButton::clicked, this, &DataManager::onExport3Dmodel);

    connect(ui.add_landmark_btn, &QPushButton::clicked, this, &DataManager::onAddLandmark);
    connect(ui.delete_landmark_btn, &QPushButton::clicked, this, &DataManager::onDeleteLandmark);
    connect(ui.export_landmark_btn, &QPushButton::clicked, this, &DataManager::onExportLandmark);

    connect(ui.add_tool_btn, &QPushButton::clicked, this, &DataManager::onAddTool);
    connect(ui.delete_tool_btn, &QPushButton::clicked, this, &DataManager::onDeleteTool);
    connect(ui.export_tool_btn, &QPushButton::clicked, this, &DataManager::onExportTool);

    connect(ui.add_transform_btn, &QPushButton::clicked, this, &DataManager::onAddOmniTransform);
    connect(ui.delete_transform_btn, &QPushButton::clicked, this, &DataManager::onDeleteOmniTransform);
    connect(ui.export_transform_btn, &QPushButton::clicked, this, &DataManager::onExportOmniTransform);
    
    connect(ui.landmark_tw, &QTableWidget::itemChanged, this, &DataManager::onEditLandmark);
    connect(ui.tool_tw, &QTableWidget::itemChanged, this, &DataManager::onEditTool);
    connect(ui.transform_tw, &QTableWidget::itemChanged, this, &DataManager::onEditOmniTransform);
    connect(ui.image_tw, &QTableWidget::itemChanged, this, &DataManager::onImageTableItemChanged);
    connect(ui.image_tw, &QTableWidget::itemSelectionChanged, this, &DataManager::onImageTableSelectionChanged);

    connect(ui.lower2Dbox, QOverload<int>::of(&QSpinBox::valueChanged), this, &DataManager::onLower2DChanged);
    connect(ui.lower2Dbar, &QSlider::valueChanged, this, &DataManager::onLower2DChanged);

    connect(ui.upper2Dbox, QOverload<int>::of(&QSpinBox::valueChanged), this, &DataManager::onUpper2DChanged);
    connect(ui.upper2Dbar, &QSlider::valueChanged, this, &DataManager::onUpper2DChanged);

    connect(ui.lower3Dbox, QOverload<int>::of(&QSpinBox::valueChanged), this, &DataManager::onLower3DChanged);
    connect(ui.lower3Dbar, &QSlider::valueChanged, this, &DataManager::onLower3DChanged);

    connect(ui.upper3Dbox, QOverload<int>::of(&QSpinBox::valueChanged), this, &DataManager::onUpper3DChanged);
    connect(ui.upper3Dbar, &QSlider::valueChanged, this, &DataManager::onUpper3DChanged);

    connect(ui.volume_cbox, &QCheckBox::toggled, this, &DataManager::onVolumeCboxChanged);

    connect(ui.color3D_btn_top, &QPushButton::clicked, this, &DataManager::onTop3DColorBtnClicked);
    connect(ui.color3D_btn_bot, &QPushButton::clicked, this, &DataManager::onBottom3DColorBtnClicked);

    connect(ui.measure_btn, &QPushButton::toggled, this, &DataManager::onMeasureToggled);
    connect(ui.volume_btn, &QPushButton::clicked, this, &DataManager::onVolumeCalculation);
    connect(ui.project_btn, &QPushButton::toggled, this, &DataManager::onProjectToggled);
    connect(ui.threshold_btn, &QPushButton::toggled, this, &DataManager::onThresholdToggled);
    connect(ui.location_btn, &QPushButton::toggled, this, [this](bool checked) {
        emit signalLocationToggled(checked);
    });
    connect(ui.sliceplanes_btn, &QPushButton::toggled, this, &DataManager::onSlicePlanesToggled);
    connect(ui.paint_btn, &QPushButton::toggled, this, &DataManager::onPaintToggled);
    connect(ui.reset_btn, &QPushButton::clicked, this, [this]() {
        emit signalResetCamera();
    });

    connect(ui.image_tw, &QTableWidget::itemDoubleClicked, this, &DataManager::onImageTableDoubleClicked);

    connect(this, &DataManager::signalAddTool, [=](Tool* newTool) {
        if (!newTool) return;
        QString newToolName = QString::fromStdString(newTool->getName());
        for (int row = 0; row < ui.mesh_tw->rowCount(); ++row) {
            QWidget* container = ui.mesh_tw->cellWidget(row, 4);
            if (!container) continue;
            QComboBox* cbb = container->findChild<QComboBox*>();
            if (cbb) {
                if (cbb->findText(newToolName) == -1) {
                    cbb->addItem(newToolName);
                }
            }
        }

        for (int row = 0; row < ui.landmark_tw->rowCount(); ++row) {
            QWidget* container = ui.landmark_tw->cellWidget(row, 6);
            if (!container) continue;
            QComboBox* cbb = container->findChild<QComboBox*>();
            if (cbb) {
                if (cbb->findText(newToolName) == -1) {
                    cbb->addItem(newToolName);
                }
            }
        }


    });

    connect(this, &DataManager::signalDeleteTool, [=](Tool* deletedTool) {
        if (!deletedTool) return;
        QString toolName = QString::fromStdString(deletedTool->getName());
        for (int row = 0; row < ui.mesh_tw->rowCount(); ++row) {
            QWidget* container = ui.mesh_tw->cellWidget(row, 4);
            if (!container) continue;
            QComboBox* cbb = container->findChild<QComboBox*>();
            if (cbb) {
                int index = cbb->findText(toolName);
                if (index != -1) {
                    if (cbb->currentIndex() == index) {
                        cbb->setCurrentIndex(0); 
                    }
                    cbb->removeItem(index);
                }
            }
        }

        for (int row = 0; row < ui.landmark_tw->rowCount(); ++row) {
            QWidget* container = ui.landmark_tw->cellWidget(row, 6);
            if (!container) continue;
            QComboBox* cbb = container->findChild<QComboBox*>();
            if (cbb) {
                int index = cbb->findText(toolName);
                if (index != -1) {
                    if (cbb->currentIndex() == index) {
                        cbb->setCurrentIndex(0); 
                    }
                    cbb->removeItem(index);
                }
            }
        }
    });




}


bool DataManager::addImage(std::string filePath)
{
    // Note: this uses the constructor with the orientation passed in your snippet.
    Image* newImage = new Image(filePath, ui.orientation_cbb->currentText().toStdString());
    
    if (!newImage->getImageData()) {
        QMessageBox::warning(this, "Image not loaded", QString::fromStdString(newImage->getLoadError()));
        delete newImage;
        return false;
    }

    return insertImageRow(newImage);
}

bool DataManager::addWorkspaceImage(vtkImageData* data, QString name, QString age, QString sourceLabel, QString orientation)
{
    if (!data || !data->GetScalarPointer() || data->GetNumberOfScalarComponents()!=1) return false;
    return insertImageRow(new Image(data,name.toStdString(),age.toStdString(),sourceLabel.toStdString(),orientation.toStdString()));
}

bool DataManager::insertImageRow(Image* newImage)
{
    newImage->createActors(m_lut2d, m_ctf3d, m_pwf3d);
    m_images.push_back(newImage);

    int row = ui.image_tw->rowCount();
    ui.image_tw->insertRow(row);

    // Column 0: Name
    QTableWidgetItem* nameItem = new QTableWidgetItem(QString::fromStdString(newImage->getName()));
    nameItem->setCheckState(Qt::Checked);
    nameItem->setTextAlignment(Qt::AlignCenter);
    nameItem->setFlags(Qt::ItemIsSelectable | Qt::ItemIsEnabled | Qt::ItemIsUserCheckable);
    ui.image_tw->setItem(row, 0, nameItem);

    // Column 1: Age
    QTableWidgetItem* ageItem = new QTableWidgetItem(QString::fromStdString(newImage->getAge()));
    ageItem->setTextAlignment(Qt::AlignCenter);
    ageItem->setFlags(Qt::ItemIsSelectable | Qt::ItemIsEnabled);
    ui.image_tw->setItem(row, 1, ageItem);

    // Column 2: Resolution
    const int* dim = newImage->getResolution();
    QString resStr = QString("%1, %2, %3").arg(dim[0]).arg(dim[1]).arg(dim[2]);
    QTableWidgetItem* resItem = new QTableWidgetItem(resStr);
    resItem->setTextAlignment(Qt::AlignCenter);
    resItem->setFlags(Qt::ItemIsSelectable | Qt::ItemIsEnabled);
    ui.image_tw->setItem(row, 2, resItem);

    // Column 3: Spacing
    const double* sp = newImage->getSpacing();
    QString spacingStr = QString("%1, %2, %3").arg(sp[0], 0, 'f', 2).arg(sp[1], 0, 'f', 2).arg(sp[2], 0, 'f', 2);
    QTableWidgetItem* spacingItem = new QTableWidgetItem(spacingStr);
    spacingItem->setTextAlignment(Qt::AlignCenter);
    spacingItem->setFlags(Qt::ItemIsSelectable | Qt::ItemIsEnabled);
    ui.image_tw->setItem(row, 3, spacingItem);

    // =========================================================
    // Column 4: Orientation (added column).
    // =========================================================
    QTableWidgetItem* orientItem = new QTableWidgetItem(QString::fromStdString(newImage->getOrientation()));
    orientItem->setTextAlignment(Qt::AlignCenter);
    orientItem->setFlags(Qt::ItemIsSelectable | Qt::ItemIsEnabled);
    ui.image_tw->setItem(row, 4, orientItem);

    // =========================================================
    // Column 5: Path (moved from Column 4).
    // =========================================================
    QTableWidgetItem* pathItem = new QTableWidgetItem(QString::fromStdString(newImage->getPath()));
    pathItem->setTextAlignment(Qt::AlignCenter);
    pathItem->setFlags(Qt::ItemIsSelectable | Qt::ItemIsEnabled);
    pathItem->setToolTip(QString::fromStdString(newImage->getPath()));
    ui.image_tw->setItem(row, 5, pathItem); // Note: this is now 5.

    ui.image_tw->selectRow(row);
    m_currentImageIndex = row;

    ui.image_tw->resizeColumnsToContents();

    return true;
}


bool DataManager::deleteImage(int index)
{
    if (index < 0 || index >= m_images.size()) return false;

    Image* img = m_images[index];

    // A hidden preview or the last reconstruction may still own this volume
    // after the user has switched to a different image.
    const auto referencesImage = [img](vtkAlgorithm* filter) {
        return filter && filter->GetNumberOfInputConnections(0) != 0 &&
               filter->GetInputDataObject(0, 0) == img->getImageData().GetPointer();
    };
    if (index != m_currentVisualImageIndex && referencesImage(m_imageThreshold)) {
        m_imageThreshold->SetInputData(nullptr);
        m_imageThreshold->GetOutput()->ReleaseData();
    }
    if (index != m_currentVisualImageIndex && !m_thresholdActive) {
        for (auto& slice : m_thresholdReslices)
            if (referencesImage(slice)) slice->SetInputData(nullptr);
    }

    if (m_currentVisualImageIndex == index) {
        ui.measure_btn->setChecked(false);
        m_currentVisualImageIndex = -1;
        clearImageOverlays();
        emit signalDeleteImage(img);
    } else if (m_currentVisualImageIndex > index) {
        --m_currentVisualImageIndex;
    }
    m_images.erase(m_images.begin() + index);
    delete img;

    if (m_currentImageIndex > index) --m_currentImageIndex;
    m_currentImageIndex = std::min(m_currentImageIndex, static_cast<int>(m_images.size()) - 1);
    const QSignalBlocker block(ui.image_tw);
    ui.image_tw->removeRow(index);
    if (m_currentImageIndex >= 0) ui.image_tw->selectRow(m_currentImageIndex);

    return true;
}

void DataManager::clearImageOverlays()
{
    m_thresholdActive = false;
    m_paintActive = false;
    m_slicePlanesActive = false;
    const QSignalBlocker blockThreshold(ui.threshold_btn);
    const QSignalBlocker blockPaint(ui.paint_btn);
    const QSignalBlocker blockPlanes(ui.sliceplanes_btn);
    ui.threshold_btn->setChecked(false);
    ui.paint_btn->setChecked(false);
    ui.sliceplanes_btn->setChecked(false);
    // Detach actors before dropping the pipeline references.
    emit signalThresholdToggled(false);
    emit signalPaintToggled(false);
    emit signalSlicePlanesToggled(false);
    m_paintLabelmap = nullptr;
    m_imageThreshold->SetInputData(nullptr);
    m_imageThreshold->GetOutput()->ReleaseData();
    for (int i = 0; i < 3; ++i) {
        m_thresholdOverlayActors[i] = nullptr;
        m_thresholdSliceMasks[i] = nullptr;
        m_thresholdReslices[i] = nullptr;
        m_paintOverlayActors[i] = nullptr;
        m_paintColorMap[i] = nullptr;
    }
}

bool DataManager::exportImage(int index, std::string savePath)
{
    if (index < 0 || index >= m_images.size()) return false;

    vtkSmartPointer<vtkImageData> imageData = m_images[index]->getImageData();
    if (!imageData) return false;

    if (m_images[index]->getOrientation() == "RAS")
    {
        int dims[3];
        double spacing[3];
        double origin[3];
        imageData->GetDimensions(dims);
        imageData->GetSpacing(spacing);
        imageData->GetOrigin(origin);

        vtkSmartPointer<vtkImageFlip> flipX = vtkSmartPointer<vtkImageFlip>::New();
        flipX->SetInputData(imageData);
        flipX->SetFilteredAxis(0);
        flipX->Update();
        
        vtkSmartPointer<vtkImageFlip> flipY = vtkSmartPointer<vtkImageFlip>::New();
        flipY->SetInputData(flipX->GetOutput());
        flipY->SetFilteredAxis(1);
        flipY->Update();

        vtkSmartPointer<vtkImageData> finalImage = flipY->GetOutput();

        double maxBounds[3];
        maxBounds[0] = origin[0] + (dims[0] - 1) * spacing[0];
        maxBounds[1] = origin[1] + (dims[1] - 1) * spacing[1];
        maxBounds[2] = origin[2];

        double newOrigin[3];
        newOrigin[0] = -maxBounds[0];
        newOrigin[1] = -maxBounds[1];
        newOrigin[2] = origin[2];

        finalImage->SetOrigin(newOrigin);
        imageData = finalImage;
    }

    std::string ext = vtksys::SystemTools::GetFilenameLastExtension(savePath);
    std::transform(ext.begin(), ext.end(), ext.begin(), ::tolower);

    if (ext == ".nii" || QString::fromStdString(savePath).endsWith(".nii.gz", Qt::CaseInsensitive)) {
        vtkSmartPointer<vtkNIFTIImageWriter> writer = vtkSmartPointer<vtkNIFTIImageWriter>::New();
        writer->SetFileName(savePath.c_str());
        writer->SetInputData(imageData);
        writer->SetQFac(m_images[index]->getSpacing()[2] < 0 ? -1 : 1);
        writer->Write();
        return writer->GetErrorCode() == vtkErrorCode::NoError;
    }
    else if (ext == ".mhd" || ext == ".mha") {
        vtkSmartPointer<vtkMetaImageWriter> writer = vtkSmartPointer<vtkMetaImageWriter>::New();
        writer->SetFileName(savePath.c_str());
        writer->SetInputData(imageData);
        writer->Write();
        return true;
    }

    return false;
}


void DataManager::onAddImage()
{
    QString path = QFileDialog::getExistingDirectory(
        this, 
        tr("Open DICOM Directory"), 
        QStandardPaths::writableLocation(QStandardPaths::DesktopLocation),
        QFileDialog::ShowDirsOnly | QFileDialog::DontResolveSymlinks
    );

    if (path.isEmpty()) {
        path = QFileDialog::getOpenFileName(
            this,
            tr("Open Image File"),
            QStandardPaths::writableLocation(QStandardPaths::DesktopLocation),
            tr("Medical Images (*.dcm *.nii *.nii.gz *.nrrd *.mhd *.mha)")
        );
    }

    if (!path.isEmpty()) {
        if (addImage(path.toStdString()))
            printInfo("Open \"" + path + "\"");
        else
            printInfo("\"" + path + "\" is invalid!");
    }
    else {
        printInfo("Open canceled (No file selected)!");
    }
}

void DataManager::onDeleteImage()
{
    int currentRow = ui.image_tw->currentRow();
    if (currentRow >= 0) {
        const QString prompt = m_paintActive && currentRow == m_currentVisualImageIndex
            ? "Delete this image and discard its unfinished paint mask?"
            : "Are you sure you want to delete this image?";
        QMessageBox::StandardButton reply;
        reply = QMessageBox::question(this, "Delete Image", prompt,
                                      QMessageBox::Yes|QMessageBox::No);
        if (reply == QMessageBox::Yes) {
            deleteImage(currentRow);
        }
    } else {
        QMessageBox::information(this, "Info", "Please select an image to delete.");
    }
}

void DataManager::onExportImage()
{
    int currentRow = ui.image_tw->currentRow();
    if (currentRow < 0) {
        QMessageBox::information(this, "Info", "Please select an image to export.");
        return;
    }

    QString savePath = DataActionExports::choosePath(
        this,
        tr("Save Image"),
        QString::fromStdString(m_images[currentRow]->getName()),
        {{tr("Compressed NIfTI (*.nii.gz)"), "nii.gz"}, {tr("NIfTI (*.nii)"), "nii"}}
    );

    if (!savePath.isEmpty()) {
        if (exportImage(currentRow, savePath.toStdString())) {
            QMessageBox::information(this, "Success",
                "Image voxels exported. This is not a round-trip copy of source metadata or spatial transforms.");
        } else {
            QMessageBox::critical(this, "Error", "Failed to export image.");
        }
    }
}

void DataManager::onImageTableItemChanged(QTableWidgetItem* item)
{
    if (item->column() == 0) {
        int row = item->row();
        if (row >= 0 && row < m_images.size()) {
            bool visible = (item->checkState() == Qt::Checked);
            auto actors = m_images[row]->getActors();
            for (auto actor : actors) {
                actor->SetVisibility(visible);
            }
        }
    }
    emit signalUpdateViews();
}

void DataManager::onImageTableSelectionChanged()
{
    int currentRow = ui.image_tw->currentRow();
    if (currentRow >= 0) {
        m_currentImageIndex = currentRow;
    }
}


bool DataManager::add3Dmodel(std::string filePath, std::string orientation_sign)
{
    // 1. Create the model object.
    if (orientation_sign.empty()) {
        orientation_sign = ui.orientation_cbb->currentText().toStdString();
    }

    Model3D* newMesh = new Model3D(filePath, orientation_sign);
    if (!newMesh->getPolydata()) {
        delete newMesh;
        return false;
    }

    QFileInfo fileInfo(QString::fromStdString(filePath));
    newMesh->setFilePath(filePath);
    newMesh->setName(fileInfo.fileName().toStdString());

    // 2. Read config (opacity, visibility, color cycling).
    QJsonObject dmConfig = m_config["DataManager"].toObject();
    QJsonObject meshConfig = dmConfig["meshes"].toObject();

    newMesh->setOpacity(meshConfig["opacity"].toDouble());
    
    int visibleVal = meshConfig["visible"].toInt();
    newMesh->setVisible(visibleVal != 0);

    QJsonArray colorList = meshConfig["colors"].toArray();
    double r, g, b;
    if (!colorList.isEmpty()) {
        int index = m_meshes.size() % colorList.size();
        QJsonArray rgb = colorList[index].toArray();
        r = rgb[0].toDouble();
        g = rgb[1].toDouble();
        b = rgb[2].toDouble();
        double c[3] = { r, g, b };
        newMesh->setColor(c);
    } else {
        r = 1.0; g = 1.0; b = 1.0;
        double c[3] = { r, g, b };
        newMesh->setColor(c);
    }

    return insertMeshRow(newMesh);
}

bool DataManager::addWorkspaceMesh(vtkPolyData* data, QString name, QString sourceLabel, QString orientation,
                                   double color[3], double opacity, bool visible)
{
    if (!data || !data->GetNumberOfPoints()) return false;
    auto* mesh = new Model3D(data,name.toStdString(),sourceLabel.toStdString(),orientation.toStdString());
    mesh->setColor(color); mesh->setOpacity(opacity); mesh->setVisible(visible);
    return insertMeshRow(mesh);
}

bool DataManager::insertMeshRow(Model3D* newMesh)
{
    const auto filePath=newMesh->getPath();
    const auto* rgb=newMesh->getColor();
    const double r=rgb[0], g=rgb[1], b=rgb[2];
    newMesh->createActor();
    m_meshes.push_back(newMesh);

    // 3. Insert a new row in the table.
    int row = ui.mesh_tw->rowCount();
    ui.mesh_tw->insertRow(row);

    // ---------------------------------------------------------
    // Column 0: Name
    // ---------------------------------------------------------
    QTableWidgetItem* nameItem = new QTableWidgetItem(QString::fromStdString(newMesh->getName()));
    nameItem->setTextAlignment(Qt::AlignCenter);
    nameItem->setFlags(Qt::ItemIsSelectable | Qt::ItemIsEnabled);
    ui.mesh_tw->setItem(row, 0, nameItem);

    // ---------------------------------------------------------
    // Column 1: Visible (Button)
    // ---------------------------------------------------------
    QWidget* visContainer = new QWidget();
    visContainer->setStyleSheet("background-color: transparent;");
    QHBoxLayout* visLayout = new QHBoxLayout(visContainer);
    visLayout->setContentsMargins(0, 0, 0, 0);
    visLayout->setAlignment(Qt::AlignCenter);
    
    QPushButton* visBtn = new QPushButton();
    visBtn->setFlat(true);
    visBtn->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    bool isVis = newMesh->getVisible();
    

    UiTheme::visibility(visBtn, isVis);

    connect(visBtn, &QPushButton::clicked, [=]() {
        bool currentState = newMesh->getVisible();
        bool newState = !currentState;
        newMesh->setVisible(newState);
        
        UiTheme::visibility(visBtn, newState);
        
        emit signalUpdateViews();
    });

    visLayout->addWidget(visBtn);
    ui.mesh_tw->setCellWidget(row, 1, visContainer);

    // ---------------------------------------------------------
    // Column 2: Opacity (Slider)
    // ---------------------------------------------------------
    QWidget* opContainer = new QWidget();
    opContainer->setStyleSheet("background-color: transparent;");
    QHBoxLayout* opLayout = new QHBoxLayout(opContainer);
    opLayout->setContentsMargins(4, 0, 4, 0);
    opLayout->setAlignment(Qt::AlignCenter);
    
    QSlider* slider = new QSlider(Qt::Horizontal);
    slider->setStyleSheet(UiTheme::rails());
    slider->setRange(0, 100);
    slider->setValue(static_cast<int>(newMesh->getOpacity() * 100));
    slider->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    
    connect(slider, &QSlider::valueChanged, [=](int value) {
        double opacity = value / 100.0;
        newMesh->setOpacity(opacity);
        emit signalUpdateViews();
    });

    opLayout->addWidget(slider);
    ui.mesh_tw->setCellWidget(row, 2, opContainer);

    // ---------------------------------------------------------
    // Column 3: Color (Button)
    // ---------------------------------------------------------
    QWidget* colorContainer = new QWidget();
    QHBoxLayout* colorLayout = new QHBoxLayout(colorContainer);
    colorContainer->setStyleSheet("background-color: transparent;");
    colorLayout->setContentsMargins(2, 2, 2, 2);
    colorLayout->setAlignment(Qt::AlignCenter);

    QPushButton* colorBtn = new QPushButton();
    colorBtn->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    UiTheme::swatch(colorBtn, QColor::fromRgbF(r, g, b));

    connect(colorBtn, &QPushButton::clicked, [=]() {
        const double* init_c = newMesh->getColor();
        QColor initColor = QColor::fromRgbF(init_c[0], init_c[1], init_c[2]);

        QColor newColor = QColorDialog::getColor(initColor, this, "Select Model Color");

        if (newColor.isValid()) {
            double rgb[3] = { newColor.redF(), newColor.greenF(), newColor.blueF() };
            newMesh->setColor(rgb);
            UiTheme::swatch(colorBtn, newColor);
        }
        emit signalUpdateViews();
        });

    colorLayout->addWidget(colorBtn);
    ui.mesh_tw->setCellWidget(row, 3, colorContainer);


    // ---------------------------------------------------------
    // Column 4: Tool (ComboBox) [new feature].
    // ---------------------------------------------------------
    QWidget* toolContainer = new QWidget();
    toolContainer->setStyleSheet("background-color: transparent;");
    QHBoxLayout* toolLayout = new QHBoxLayout(toolContainer);
    toolLayout->setContentsMargins(2, 0, 2, 0); 
    toolLayout->setAlignment(Qt::AlignCenter);

    QComboBox* toolCbb = new QComboBox();
    UiTheme::field(toolCbb, UiTheme::Family::Cell);
    toolCbb->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    
    // 1. Add the default option None (index 0).
    toolCbb->addItem("None"); 

    // 2. Iterate m_tools to add options.
    // Assume m_tools stores Tool* pointers.
    for (const auto& tool : m_tools) {
        if (tool) {
            toolCbb->addItem(QString::fromStdString(tool->getName())); 
        }
    }

    toolLayout->addWidget(toolCbb);
    ui.mesh_tw->setCellWidget(row, 4, toolContainer); // Set in column 4.

    // ---------------------------------------------------------
    // Column 5: Orientation (Text)
    // ---------------------------------------------------------
    QTableWidgetItem* orientItem = new QTableWidgetItem(QString::fromStdString(newMesh->getOrientation()));
    orientItem->setTextAlignment(Qt::AlignCenter);
    orientItem->setFlags(Qt::ItemIsSelectable | Qt::ItemIsEnabled);
    ui.mesh_tw->setItem(row, 5, orientItem);

    // ---------------------------------------------------------
    // Column 6: Path (Text) [formerly Column 4].
    // ---------------------------------------------------------
    QTableWidgetItem* pathItem = new QTableWidgetItem(QString::fromStdString(filePath));
    pathItem->setTextAlignment(Qt::AlignCenter);
    pathItem->setFlags(Qt::ItemIsSelectable | Qt::ItemIsEnabled);
    pathItem->setToolTip(QString::fromStdString(filePath));
    ui.mesh_tw->setItem(row, 6, pathItem); // Move to column 6.

    ui.mesh_tw->resizeColumnsToContents();

    emit signalAddMesh(newMesh);

    return true;
}


bool DataManager::delete3Dmodel(int index)
{
    if (index < 0 || index >= m_meshes.size()) return false;

    Model3D* model = m_meshes[index];

    emit signalDeleteMesh(model);

    ui.mesh_tw->removeRow(index);

    delete model;
    m_meshes.erase(m_meshes.begin() + index);

    return true;
}

bool DataManager::export3Dmodel(int index, std::string savePath)
{
    if (index < 0 || index >= m_meshes.size()) return false;

    vtkSmartPointer<vtkPolyData> polyData = m_meshes[index]->getPolydata();
    if (!polyData) return false;

    if (m_meshes[index]->getOrientation() == "RAS")
    {
        vtkSmartPointer<vtkTransform> transform = vtkSmartPointer<vtkTransform>::New();
        transform->RotateZ(180.0);

        vtkSmartPointer<vtkTransformPolyDataFilter> filter = vtkSmartPointer<vtkTransformPolyDataFilter>::New();
        filter->SetInputData(polyData);
        filter->SetTransform(transform);
        filter->Update();

        polyData = filter->GetOutput();
    }

    std::string ext = vtksys::SystemTools::GetFilenameLastExtension(savePath);
    std::transform(ext.begin(), ext.end(), ext.begin(), ::tolower);

    if (ext == ".stl") {
        vtkSmartPointer<vtkSTLWriter> writer = vtkSmartPointer<vtkSTLWriter>::New();
        writer->SetFileName(savePath.c_str());
        writer->SetInputData(polyData);
        return writer->Write() != 0;
    }
    else if (ext == ".obj") {
        vtkSmartPointer<vtkOBJWriter> writer = vtkSmartPointer<vtkOBJWriter>::New();
        writer->SetFileName(savePath.c_str());
        writer->SetInputData(polyData);
        return writer->Write() != 0;
    }
    else if (ext == ".ply") {
        vtkSmartPointer<vtkPLYWriter> writer = vtkSmartPointer<vtkPLYWriter>::New();
        writer->SetFileName(savePath.c_str());
        writer->SetInputData(polyData);
        return writer->Write() != 0;
    }
    else if (ext == ".vtk") {
        vtkSmartPointer<vtkPolyDataWriter> writer = vtkSmartPointer<vtkPolyDataWriter>::New();
        writer->SetFileName(savePath.c_str());
        writer->SetInputData(polyData);
        return writer->Write() != 0;
    }

    return false;
}

void DataManager::onAdd3Dmodel()
{
    QString path = QFileDialog::getOpenFileName(
        this,
        tr("Open 3D Model File"),
        QStandardPaths::writableLocation(QStandardPaths::DesktopLocation),
        tr("3D Models (*.stl *.obj *.ply *.vtk *.vtp *.g)")
    );

    if (!path.isEmpty()) {
        if (add3Dmodel(path.toStdString()))
            printInfo("Open \"" + path + "\"");
        else
            printInfo("\"" + path + "\" is invalid!");
    }
    else {
        printInfo("Open canceled (No file selected)!");
    }
}

void DataManager::onDelete3Dmodel()
{
    int currentRow = ui.mesh_tw->currentRow();
    if (currentRow >= 0) {
        QMessageBox::StandardButton reply;
        reply = QMessageBox::question(this, "Delete Model", "Are you sure you want to delete this 3D model?",
                                      QMessageBox::Yes|QMessageBox::No);
        if (reply == QMessageBox::Yes) {
            delete3Dmodel(currentRow);
        }
    } else {
        QMessageBox::information(this, "Info", "Please select a model to delete.");
    }
}

void DataManager::onExport3Dmodel()
{
    int currentRow = ui.mesh_tw->currentRow();
    if (currentRow < 0) {
        QMessageBox::information(this, "Info", "Please select a model to export.");
        return;
    }

    QString savePath = DataActionExports::choosePath(
        this,
        tr("Save 3D Model"),
        QFileInfo(QString::fromStdString(m_meshes[currentRow]->getName())).completeBaseName(),
        {{tr("STL Files (*.stl)"), "stl"}, {tr("OBJ Files (*.obj)"), "obj"},
         {tr("PLY Files (*.ply)"), "ply"}, {tr("VTK Files (*.vtk)"), "vtk"}}
    );

    if (!savePath.isEmpty()) {
        if (export3Dmodel(currentRow, savePath.toStdString())) {
            QMessageBox::information(this, "Success", "Model exported successfully.");
        } else {
            QMessageBox::critical(this, "Error", "Failed to export model.");
        }
    }
}


bool DataManager::addLandmark(double* coordinates, std::string name, std::string orientation_sign)
{
    double defaultCoords[3] = {0.0, 0.0, 0.0};
    if (coordinates == nullptr) {
        coordinates = defaultCoords;
    }
    if (!std::all_of(coordinates, coordinates + 3, [](double v) { return std::isfinite(v); })) return false;

    if (name.empty()) {
        name = "Manually add";
    }

    if (orientation_sign.empty()) {
        orientation_sign = ui.orientation_cbb->currentText().toStdString();
    }

    Landmark* newLandmark = new Landmark(coordinates, name, orientation_sign);
    
    if (!newLandmark->getActor()) {
        delete newLandmark;
        return false;
    }

    QJsonObject dmConfig = m_config["DataManager"].toObject();
    QJsonObject lmConfig = dmConfig["landmarks"].toObject();

    double initRadius = lmConfig["radius"].toDouble(2.0);
    newLandmark->setRadius(initRadius);
    newLandmark->setOpacity(lmConfig["opacity"].toDouble(1.0));
    newLandmark->setVisible(lmConfig["visible"].toInt(1) != 0);

    QJsonArray colorList = lmConfig["colors"].toArray();
    double r, g, b;
    if (!colorList.isEmpty()) {
        int index = m_landmarks.size() % colorList.size();
        QJsonArray rgb = colorList[index].toArray();
        r = rgb[0].toDouble();
        g = rgb[1].toDouble();
        b = rgb[2].toDouble();
    } else {
        r = 1.0; g = 0.0; b = 0.0;
    }
    double c[3] = { r, g, b };
    newLandmark->setColor(c);

    return insertLandmarkRow(newLandmark);
}

bool DataManager::addWorkspaceLandmark(const double world[3], QString group, QString orientation,
                                       double color[3], double opacity, bool visible, double radius)
{
    auto* lm=new Landmark(nullptr,group.toStdString(),orientation.toStdString());
    lm->setCoordinates(world); lm->setColor(color); lm->setRadius(radius);
    lm->setOpacity(opacity); lm->setVisible(visible);
    // Do not parse the table's rounded coordinate label back into geometry.
    const QSignalBlocker block(ui.landmark_tw);
    return insertLandmarkRow(lm);
}

bool DataManager::insertLandmarkRow(Landmark* newLandmark)
{
    const auto* rgb=newLandmark->getColor();
    const double r=rgb[0], g=rgb[1], b=rgb[2], initRadius=newLandmark->getRadius();
    m_landmarks.push_back(newLandmark);

    int row = ui.landmark_tw->rowCount();
    ui.landmark_tw->insertRow(row);

    // Column 0: Point set (Name)
    QTableWidgetItem* nameItem = new QTableWidgetItem(QString::fromStdString(newLandmark->getPointset()));
    nameItem->setTextAlignment(Qt::AlignCenter);
    nameItem->setFlags(Qt::ItemIsSelectable | Qt::ItemIsEnabled | Qt::ItemIsEditable);
    ui.landmark_tw->setItem(row, 0, nameItem);

    // Column 1: Scalar (Coordinates)
    QString coordStr = QString("%1, %2, %3")
        .arg(newLandmark->getCoordinates()[0], 0, 'f', 2)
        .arg(newLandmark->getCoordinates()[1], 0, 'f', 2)
        .arg(newLandmark->getCoordinates()[2], 0, 'f', 2);
    QTableWidgetItem* scalarItem = new QTableWidgetItem(coordStr);
    scalarItem->setTextAlignment(Qt::AlignCenter);
    scalarItem->setFlags(Qt::ItemIsSelectable | Qt::ItemIsEnabled | Qt::ItemIsEditable);
    {
        // Installing the rounded display text is not a coordinate edit.
        const QSignalBlocker block(ui.landmark_tw);
        ui.landmark_tw->setItem(row, 1, scalarItem);
    }

    // Column 2: Color (Widget)
    QWidget* colorContainer = new QWidget();
    QHBoxLayout* colorLayout = new QHBoxLayout(colorContainer);
    colorContainer->setStyleSheet("background-color: transparent;");
    colorLayout->setContentsMargins(4, 4, 4, 4);
    colorLayout->setAlignment(Qt::AlignCenter);

    QPushButton* colorBtn = new QPushButton();
    colorBtn->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    UiTheme::swatch(colorBtn, QColor::fromRgbF(r, g, b));

    connect(colorBtn, &QPushButton::clicked, [=]() {
        const double* init_c = newLandmark->getColor();
        QColor initColor = QColor::fromRgbF(init_c[0], init_c[1], init_c[2]);
        QColor newColor = QColorDialog::getColor(initColor, this, "Select Landmark Color");

        if (newColor.isValid()) {
            double rgb[3] = { newColor.redF(), newColor.greenF(), newColor.blueF() };
            newLandmark->setColor(rgb);
            UiTheme::swatch(colorBtn, newColor);
            emit signalUpdateViews();
        }
    });
    colorLayout->addWidget(colorBtn);
    ui.landmark_tw->setCellWidget(row, 2, colorContainer);

    // Column 3: Visible (Widget)
    QWidget* visContainer = new QWidget();
    visContainer->setStyleSheet("background-color: transparent;");
    QHBoxLayout* visLayout = new QHBoxLayout(visContainer);
    visLayout->setContentsMargins(0, 0, 0, 0);
    visLayout->setAlignment(Qt::AlignCenter);
    
    QPushButton* visBtn = new QPushButton();
    visBtn->setFlat(true);
    bool isVis = newLandmark->getVisible();
    UiTheme::visibility(visBtn, isVis);

    connect(visBtn, &QPushButton::clicked, [=]() {
        bool currentState = newLandmark->getVisible();
        newLandmark->setVisible(!currentState);
        UiTheme::visibility(visBtn, !currentState);
        emit signalUpdateViews();
    });
    visLayout->addWidget(visBtn);
    ui.landmark_tw->setCellWidget(row, 3, visContainer);

    // Column 4: Opacity (Widget)
    QWidget* opContainer = new QWidget();
    opContainer->setStyleSheet("background-color: transparent;");
    QHBoxLayout* opLayout = new QHBoxLayout(opContainer);
    opLayout->setContentsMargins(4, 0, 4, 0);
    opLayout->setAlignment(Qt::AlignCenter);
    
    QSlider* slider = new QSlider(Qt::Horizontal);
    slider->setStyleSheet(UiTheme::rails());
    slider->setRange(0, 100);
    slider->setValue(static_cast<int>(newLandmark->getOpacity() * 100));
    slider->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    
    connect(slider, &QSlider::valueChanged, [=](int value) {
        newLandmark->setOpacity(value / 100.0);
        emit signalUpdateViews();
    });
    opLayout->addWidget(slider);
    ui.landmark_tw->setCellWidget(row, 4, opContainer);

    // Column 5: Radius (Widget)
    QWidget* radContainer = new QWidget();
    radContainer->setStyleSheet("background-color: transparent;");
    QHBoxLayout* radLayout = new QHBoxLayout(radContainer);
    radLayout->setContentsMargins(2, 0, 2, 0);
    radLayout->setAlignment(Qt::AlignCenter);

    QDoubleSpinBox* radSpinBox = new QDoubleSpinBox();
    UiTheme::field(radSpinBox, UiTheme::Family::Cell);
    radSpinBox->setRange(0.1, 100.0);
    radSpinBox->setSingleStep(0.5);
    radSpinBox->setValue(initRadius);
    radSpinBox->setDecimals(1);
    radSpinBox->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    connect(radSpinBox, QOverload<double>::of(&QDoubleSpinBox::valueChanged), [=](double value){
        newLandmark->setRadius(value);
        emit signalUpdateViews();
    });

    radLayout->addWidget(radSpinBox);
    ui.landmark_tw->setCellWidget(row, 5, radContainer);

    // =========================================================
    // Column 6: Tool (ComboBox) - [Group Synchronization Added]
    // =========================================================
    QWidget* toolContainer = new QWidget();
    toolContainer->setStyleSheet("background-color: transparent;");
    QHBoxLayout* toolLayout = new QHBoxLayout(toolContainer);
    toolLayout->setContentsMargins(2, 0, 2, 0); 
    toolLayout->setAlignment(Qt::AlignCenter);

    QComboBox* toolCbb = new QComboBox();
    UiTheme::field(toolCbb, UiTheme::Family::Cell);
    toolCbb->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    
    toolCbb->addItem("None"); 

    for (const auto& tool : m_tools) {
        if (tool) {
            toolCbb->addItem(QString::fromStdString(tool->getName())); 
        }
    }

    connect(toolCbb, QOverload<int>::of(&QComboBox::currentIndexChanged), [=](int index) {
        // 1. Find the row that triggered the signal and its point set name.
        int currentRow = -1;
        QString currentPointSet;

        for(int i = 0; i < ui.landmark_tw->rowCount(); ++i) {
            QWidget* widget = ui.landmark_tw->cellWidget(i, 6);
            if(widget) {
                QComboBox* cb = widget->findChild<QComboBox*>();
                if(cb == toolCbb) {
                    currentRow = i;
                    if(ui.landmark_tw->item(i, 0)) {
                        currentPointSet = ui.landmark_tw->item(i, 0)->text();
                    }
                    break;
                }
            }
        }

        if(currentRow == -1 || currentPointSet.isEmpty()) return;

        // 2. Traverse the table and sync all combo boxes with the same point set.
        for(int i = 0; i < ui.landmark_tw->rowCount(); ++i) {
            if(i == currentRow) continue; 

            if(ui.landmark_tw->item(i, 0) && ui.landmark_tw->item(i, 0)->text() == currentPointSet) {
                QWidget* widget = ui.landmark_tw->cellWidget(i, 6);
                if(widget) {
                    QComboBox* otherCb = widget->findChild<QComboBox*>();
                    if(otherCb) {
                        otherCb->blockSignals(true); 
                        otherCb->setCurrentIndex(index);
                        otherCb->blockSignals(false);
                    }
                }
            }
        }
    });

    toolLayout->addWidget(toolCbb);
    ui.landmark_tw->setCellWidget(row, 6, toolContainer);

    // Column 7: Orientation
    QTableWidgetItem* orientItem = new QTableWidgetItem(QString::fromStdString(newLandmark->getOrientation()));
    orientItem->setTextAlignment(Qt::AlignCenter);
    orientItem->setFlags(Qt::ItemIsSelectable | Qt::ItemIsEnabled);
    ui.landmark_tw->setItem(row, 7, orientItem);

    ui.landmark_tw->resizeColumnsToContents();

    emit signalAddLandmark(newLandmark);
    return true;
}

void DataManager::onAddLandmark()
{
    double defaultCoords[3] = { 0.0, 0.0, 0.0 };
    addLandmark(defaultCoords);
}

bool DataManager::deleteLandmark(int index)
{
    if (index < 0 || index >= m_landmarks.size()) return false;

    Landmark* lm = m_landmarks[index];
    m_landmarks.erase(m_landmarks.begin() + index);
    ui.landmark_tw->removeRow(index);
    emit signalDeleteLandmark(lm);
    delete lm;

    emit signalUpdateViews();
    return true;
}

void DataManager::onDeleteLandmark()
{
    int currentRow = ui.landmark_tw->currentRow();
    if (currentRow >= 0) {
        QMessageBox::StandardButton reply;
        reply = QMessageBox::question(this, "Delete Landmark", 
            "Are you sure you want to delete this landmark?",
            QMessageBox::Yes | QMessageBox::No);
            
        if (reply == QMessageBox::Yes) {
            deleteLandmark(currentRow);
        }
    } else {
        QMessageBox::information(this, "Info", "Please select a landmark to delete.");
    }
}

bool DataManager::exportLandmark(std::string savePath)
{
    if (m_landmarks.empty()) return false;

    std::string ext = vtksys::SystemTools::GetFilenameLastExtension(savePath);
    std::transform(ext.begin(), ext.end(), ext.begin(), ::tolower);

    if (ext == ".vtk")
        return DataActionExports::writeLandmarkVertices(QString::fromStdString(savePath), m_landmarks);
    if (ext == ".json") {
        QSaveFile file(QString::fromStdString(savePath));
        if (file.open(QIODevice::WriteOnly)) {
            
            QMap<QString, QJsonArray> groupedPoints;

            for (auto* lm : m_landmarks) {
                QString groupName = QString::fromStdString(lm->getPointset());
                
                const double* rawCoords = lm->getCoordinates();
                QJsonArray pointCoord;

                if (lm->getOrientation() == "RAS") {
                    pointCoord.append(-rawCoords[0]); 
                    pointCoord.append(-rawCoords[1]); 
                    pointCoord.append(rawCoords[2]);
                } else {
                    pointCoord.append(rawCoords[0]); 
                    pointCoord.append(rawCoords[1]); 
                    pointCoord.append(rawCoords[2]);
                }

                groupedPoints[groupName].append(pointCoord);
            }

            QJsonObject landmarkData;
            for (auto it = groupedPoints.begin(); it != groupedPoints.end(); ++it) {
                landmarkData.insert(it.key(), it.value());
            }

            QJsonObject rootObj;
            rootObj.insert("Landmark", landmarkData);

            QJsonDocument doc(rootObj);
            const auto bytes = doc.toJson(QJsonDocument::Indented);
            return file.write(bytes) == bytes.size() && file.commit();
        }
    }
    
    return false;
}


void DataManager::onExportLandmark()
{
    if (m_landmarks.empty()) {
        QMessageBox::warning(this, "Export Warning", "No landmarks to export.");
        return;
    }

    QString defaultName = "All_Landmarks";

    QString filePath = DataActionExports::choosePath(
        this,
        "Export All Landmarks",
        defaultName,
        {{"Landmark groups (*.json)", "json"}, {"VTK points in scene coordinates (*.vtk)", "vtk"}}
    );

    if (filePath.isEmpty()) {
        return;
    }

    bool success = exportLandmark(filePath.toStdString());

    if (success) {
        QMessageBox::information(this, "Success", "All landmarks exported successfully!");
    } else {
        QMessageBox::critical(this, "Export Failed", "Failed to save the file. Please check permissions or path.");
    }
}

void DataManager::onEditLandmark(QTableWidgetItem* item)
{
    if (!item) return;

    int row = item->row();
    int col = item->column();

    if (row < 0 || row >= m_landmarks.size()) return;

    Landmark* lm = m_landmarks[row];

    if (col == 0) {
        const auto name = item->text().toStdString();
        if (lm->getPointset() != name) {
            lm->setPointset(name);
            emit signalDataNamesChanged();
        }
    }
    else if (col == 1) {
        QString text = item->text();
        text = text.replace("，", ",");
        QStringList parts = text.split(",");

        if (parts.size() == 3) {
            bool ok1, ok2, ok3;
            double x = parts[0].toDouble(&ok1);
            double y = parts[1].toDouble(&ok2);
            double z = parts[2].toDouble(&ok3);

            if (ok1 && ok2 && ok3 && std::isfinite(x) && std::isfinite(y) && std::isfinite(z)) {
                double coords[3] = {x, y, z};
                lm->setCoordinates(coords);
                emit signalUpdateViews();
            }
        }

        const double* coords = lm->getCoordinates();
        const QSignalBlocker block(ui.landmark_tw);
        item->setText(QString("%1, %2, %3").arg(coords[0], 0, 'f', 2)
                      .arg(coords[1], 0, 'f', 2).arg(coords[2], 0, 'f', 2));
    }
}

bool DataManager::loadLandmark(std::string filePath)
{
    QFile file(QString::fromStdString(filePath));
    if (!file.open(QIODevice::ReadOnly)) {
        return false;
    }

    QByteArray data = file.readAll();
    file.close();

    QJsonDocument doc = QJsonDocument::fromJson(data);
    if (doc.isNull() || !doc.isObject()) return false;

    QJsonObject rootObj = doc.object();

    // Key: proceed only when the "Landmark" keyword is found.
    if (!rootObj["Landmark"].isObject()) {
        return false;
    }

    QJsonObject lmData = rootObj["Landmark"].toObject();
    std::vector<std::pair<std::string, std::array<double, 3>>> pending;

    // Iterate over group names.
    for (auto it = lmData.begin(); it != lmData.end(); ++it) {
        if (!it.value().isArray()) return false;
        std::string groupName = it.key().toStdString();
        QJsonArray pointsArr = it.value().toArray();

        // Iterate all points under this group.
        for (const QJsonValue& pv : pointsArr) {
            QJsonArray cArr = pv.toArray();
            if (cArr.size() < 3) return false;
            std::array<double, 3> coords{};
            for (int i = 0; i < 3; ++i) {
                if (!cArr[i].isDouble() || !std::isfinite(cArr[i].toDouble())) return false;
                coords[i] = cArr[i].toDouble();
            }
            pending.emplace_back(groupName, coords);
        }
    }

    for (auto& [group, coords] : pending) addLandmark(coords.data(), group);
    ui.landmark_tw->resizeColumnsToContents();
    
    emit signalUpdateViews(); 
    return true;
}

bool DataManager::addTool(QString path)
{
    if (path.isEmpty()) return false;

    Tool* newTool = new Tool(path.toStdString());
    
    if (!newTool->getActor()) {
        delete newTool;
        return false;
    }

    double initRadius = newTool->getRadius();
    double initLength = newTool->getLength();

    m_tools.push_back(newTool);

    int row = ui.tool_tw->rowCount();
    ui.tool_tw->insertRow(row);

    // ---------------------------------------------------------
    // Column 0: Name
    // ---------------------------------------------------------
    ui.tool_tw->setEditTriggers(QAbstractItemView::DoubleClicked | QAbstractItemView::EditKeyPressed);
    QTableWidgetItem* nameItem = new QTableWidgetItem(QString::fromStdString(newTool->getName()));
    nameItem->setTextAlignment(Qt::AlignCenter);
    nameItem->setFlags(Qt::ItemIsSelectable | Qt::ItemIsEnabled | Qt::ItemIsEditable);
    ui.tool_tw->setItem(row, 0, nameItem);

    // ---------------------------------------------------------
    // Column 1: Visible (Button)
    // ---------------------------------------------------------
    QWidget* visContainer = new QWidget();
    visContainer->setStyleSheet("background-color: transparent;");
    QHBoxLayout* visLayout = new QHBoxLayout(visContainer);
    visLayout->setContentsMargins(0, 0, 0, 0);
    visLayout->setAlignment(Qt::AlignCenter);
    
    QPushButton* visBtn = new QPushButton();
    visBtn->setFlat(true);
    
    UiTheme::visibility(visBtn, newTool->getVisible());

    connect(visBtn, &QPushButton::clicked, [=]() {
        newTool->changeVisible();
        bool currentState = newTool->getVisible();
        UiTheme::visibility(visBtn, currentState);
        emit signalUpdateViews();
    });
    visLayout->addWidget(visBtn);
    ui.tool_tw->setCellWidget(row, 1, visContainer);

    // ---------------------------------------------------------
    // Column 2: Opacity (Slider)
    // ---------------------------------------------------------
    QWidget* opContainer = new QWidget();
    opContainer->setStyleSheet("background-color: transparent;");
    QHBoxLayout* opLayout = new QHBoxLayout(opContainer);
    opLayout->setContentsMargins(4, 0, 4, 0);
    opLayout->setAlignment(Qt::AlignCenter);
    
    QSlider* slider = new QSlider(Qt::Horizontal);
    slider->setStyleSheet(UiTheme::rails());
    slider->setRange(0, 100);
    slider->setValue(static_cast<int>(newTool->getOpacity() * 100));
    slider->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    
    connect(slider, &QSlider::valueChanged, [=](int value) {
        newTool->setOpacity(value / 100.0);
        emit signalUpdateViews();
    });
    opLayout->addWidget(slider);
    ui.tool_tw->setCellWidget(row, 2, opContainer);

    // ---------------------------------------------------------
    // Column 3: Color (Button) [added column].
    // ---------------------------------------------------------
    QWidget* colorContainer = new QWidget();
    colorContainer->setStyleSheet("background-color: transparent;");
    QHBoxLayout* colorLayout = new QHBoxLayout(colorContainer);
    colorLayout->setContentsMargins(4, 4, 4, 4);
    colorLayout->setAlignment(Qt::AlignCenter);

    QPushButton* colorBtn = new QPushButton();
    colorBtn->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    
    double c[3];
    newTool->getColor(c);
    UiTheme::swatch(colorBtn, QColor::fromRgbF(c[0], c[1], c[2]));

    connect(colorBtn, &QPushButton::clicked, [=]() {
        double currentC[3];
        newTool->getColor(currentC);
        QColor initColor = QColor::fromRgbF(currentC[0], currentC[1], currentC[2]);
        QColor newColor = QColorDialog::getColor(initColor, this, "Select Tool Color");

        if (newColor.isValid()) {
            double rgb[3] = { newColor.redF(), newColor.greenF(), newColor.blueF() };
            newTool->setColor(rgb);
            UiTheme::swatch(colorBtn, newColor);
            emit signalUpdateViews();
        }
    });
    colorLayout->addWidget(colorBtn);
    ui.tool_tw->setCellWidget(row, 3, colorContainer);

    // ---------------------------------------------------------
    // Column 4: Radius (SpinBox)
    // ---------------------------------------------------------
    QWidget* radContainer = new QWidget();
    radContainer->setStyleSheet("background-color: transparent;");
    QHBoxLayout* radLayout = new QHBoxLayout(radContainer);
    radLayout->setContentsMargins(2, 0, 2, 0);
    radLayout->setAlignment(Qt::AlignCenter);

    QDoubleSpinBox* radSpinBox = new QDoubleSpinBox();
    UiTheme::field(radSpinBox, UiTheme::Family::Cell);
    radSpinBox->setRange(0.1, 100.0);
    radSpinBox->setSingleStep(0.1);
    radSpinBox->setValue(initRadius);
    radSpinBox->setDecimals(1);
    radSpinBox->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);

    // Fix: add QObject::connect to resolve overload ambiguity.
    QObject::connect(radSpinBox, QOverload<double>::of(&QDoubleSpinBox::valueChanged), [=](double value){
        newTool->setRadius(value);
        emit signalUpdateViews();
    });
    radLayout->addWidget(radSpinBox);
    ui.tool_tw->setCellWidget(row, 4, radContainer);

    // ---------------------------------------------------------
    // Column 5: Length (SpinBox)
    // ---------------------------------------------------------
    QWidget* lenContainer = new QWidget();
    lenContainer->setStyleSheet("background-color: transparent;");
    QHBoxLayout* lenLayout = new QHBoxLayout(lenContainer);
    lenLayout->setContentsMargins(2, 0, 2, 0);
    lenLayout->setAlignment(Qt::AlignCenter);

    QDoubleSpinBox* lenSpinBox = new QDoubleSpinBox();
    UiTheme::field(lenSpinBox, UiTheme::Family::Cell);
    lenSpinBox->setRange(1.0, 500.0);
    lenSpinBox->setSingleStep(1.0);
    lenSpinBox->setValue(initLength);
    lenSpinBox->setDecimals(1);
    lenSpinBox->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);

    QObject::connect(lenSpinBox, QOverload<double>::of(&QDoubleSpinBox::valueChanged), [=](double value){
        newTool->setLength(value);
        emit signalUpdateViews();
    });
    lenLayout->addWidget(lenSpinBox);
    ui.tool_tw->setCellWidget(row, 5, lenContainer);

    // ---------------------------------------------------------
    // Column 6: Direction (ComboBox) [modified column].
    // ---------------------------------------------------------
    QWidget* dirContainer = new QWidget();
    dirContainer->setStyleSheet("background-color: transparent;");
    QHBoxLayout* dirLayout = new QHBoxLayout(dirContainer);
    dirLayout->setContentsMargins(4, 4, 4, 4);
    dirLayout->setAlignment(Qt::AlignCenter);

    QComboBox* dirCombo = new QComboBox();
    UiTheme::field(dirCombo, UiTheme::Family::Cell);
    dirCombo->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed); // ComboBox usually has a fixed height vertically.
    
    QStringList directions;
    directions << "Z-" << "Z+" << "Y-" << "Y+" << "X-" << "X+";
    dirCombo->addItems(directions);

    QString currentDir = QString::fromStdString(newTool->getDirection());
    int idx = dirCombo->findText(currentDir);
    if (idx != -1) {
        dirCombo->setCurrentIndex(idx);
    } else {
        dirCombo->setCurrentIndex(0); 
    }

    connect(dirCombo, QOverload<const QString &>::of(&QComboBox::currentTextChanged), 
        [=](const QString &text){
            newTool->setDirection(text.toStdString()); 
            emit signalUpdateViews(); 
        });

    dirLayout->addWidget(dirCombo);
    ui.tool_tw->setCellWidget(row, 6, dirContainer);

    // ---------------------------------------------------------
    // Column 7: Transform (Text + Tooltip)
    // ---------------------------------------------------------
    vtkSmartPointer<vtkMatrix4x4> mat = newTool->getFinalMatrix();
    QString transStr = QString("%1, %2, %3")
        .arg(mat->GetElement(0, 3), 0, 'f', 2)
        .arg(mat->GetElement(1, 3), 0, 'f', 2)
        .arg(mat->GetElement(2, 3), 0, 'f', 2);

    QTableWidgetItem* transItem = new QTableWidgetItem(transStr);
    transItem->setTextAlignment(Qt::AlignCenter);

    QString fullMatStr;
    for(int i=0; i<4; i++) {
        fullMatStr += QString("%1  %2  %3  %4\n")
            .arg(mat->GetElement(i,0), 6, 'f', 2)
            .arg(mat->GetElement(i,1), 6, 'f', 2)
            .arg(mat->GetElement(i,2), 6, 'f', 2)
            .arg(mat->GetElement(i,3), 6, 'f', 2);
    }
    transItem->setToolTip(fullMatStr);
    transItem->setFlags(Qt::ItemIsSelectable | Qt::ItemIsEnabled);
    ui.tool_tw->setItem(row, 7, transItem);

    // ---------------------------------------------------------
    // Column 8: Handle (Text)
    // ---------------------------------------------------------
    QString handleStr = (newTool->getHandle() == -1) ? "N/A" : QString::number(newTool->getHandle());
    QTableWidgetItem* handleItem = new QTableWidgetItem(handleStr);
    handleItem->setTextAlignment(Qt::AlignCenter);
    handleItem->setFlags(Qt::ItemIsSelectable | Qt::ItemIsEnabled);
    ui.tool_tw->setItem(row, 8, handleItem);

    // ---------------------------------------------------------
    // Column 9: RMSE (Text)
    // ---------------------------------------------------------
    QString rmseStr = QString::number(newTool->getRMSE(), 'f', 4);
    QTableWidgetItem* rmseItem = new QTableWidgetItem(rmseStr);
    rmseItem->setTextAlignment(Qt::AlignCenter);
    rmseItem->setFlags(Qt::ItemIsSelectable | Qt::ItemIsEnabled);
    ui.tool_tw->setItem(row, 9, rmseItem);

    // ---------------------------------------------------------
    // Column 10: Path (Text)
    // ---------------------------------------------------------
    QTableWidgetItem* pathItem = new QTableWidgetItem(QString::fromStdString(newTool->getPath()));
    pathItem->setToolTip(QString::fromStdString(newTool->getPath())); 
    pathItem->setFlags(Qt::ItemIsSelectable | Qt::ItemIsEnabled); 
    ui.tool_tw->setItem(row, 10, pathItem);

    ui.tool_tw->resizeColumnsToContents();

    buildCache();
    
    emit signalAddTool(newTool);
    return true;
}

void DataManager::onAddTool()
{
    QString filePath = QFileDialog::getOpenFileName(
        this,
        "Load Tool File",
        "",
        "Tool Files (*.rom)"
    );

    if (filePath.isEmpty()) {
        return;
    }

    if (addTool(filePath)) {
        std::string msg = "Tool added: " + vtksys::SystemTools::GetFilenameName(filePath.toStdString());
        printInfo(QString::fromStdString(msg));
        emit signalUpdateViews();
    } else {
        QMessageBox::warning(this, "Error", "Failed to load tool.");
    }
}

bool DataManager::deleteTool(int index)
{
    if (index < 0 || index >= m_tools.size()) return false;

    Tool* tool = m_tools[index];
    m_tools.erase(m_tools.begin() + index);
    ui.tool_tw->removeRow(index);
    // Rebuild caches after erasing the owner list so cached pointers cannot reference deleted tools.
    buildCache();
    emit signalDeleteTool(tool);
    delete tool;

    emit signalUpdateViews();
    return true;
}

void DataManager::onDeleteTool()
{
    int currentRow = ui.tool_tw->currentRow();
    if (currentRow >= 0) {
        QMessageBox::StandardButton reply;
        reply = QMessageBox::question(this, "Delete Tool", 
            "Are you sure you want to delete this tool?",
            QMessageBox::Yes | QMessageBox::No);
            
        if (reply == QMessageBox::Yes) {
            deleteTool(currentRow);
        }
    } else {
        QMessageBox::information(this, "Info", "Please select a tool to delete.");
    }
}

void DataManager::onEditTool(QTableWidgetItem* item)
{
    if (!item) return;

    int row = item->row();
    int col = item->column();

    if (row < 0 || row >= m_tools.size()) return;

    Tool* tool = m_tools[row];

    if (col == 0) {
        std::string newName = item->text().toStdString();
        if (tool->getName() != newName) {
            tool->setName(newName);
            // Tool caches are keyed by name, so user edits must immediately refresh dependent lookups.
            buildCache();
        }
    }
}


bool DataManager::exportTool(std::string savePath)
{
    if (m_tools.empty()) return false;

    std::string ext = vtksys::SystemTools::GetFilenameLastExtension(savePath);
    std::transform(ext.begin(), ext.end(), ext.begin(), ::tolower);

    if (ext == ".json") {
        QSaveFile file(QString::fromStdString(savePath));
        if (file.open(QIODevice::WriteOnly)) {
            QJsonObject rootObj;
            QJsonArray toolsArray;

            for (auto* tool : m_tools) {
                QJsonObject toolObj;
                toolObj["name"] = QString::fromStdString(tool->getName());
                toolObj["path"] = QString::fromStdString(tool->getPath());
                toolObj["radius"] = tool->getRadius();
                toolObj["length"] = tool->getLength();
                toolObj["visible"] = tool->getVisible();
                toolObj["opacity"] = tool->getOpacity();

                QJsonArray matArray;
                vtkSmartPointer<vtkMatrix4x4> mat = tool->getFinalMatrix();
                if (mat) {
                    for (int i = 0; i < 4; ++i) {
                        for (int j = 0; j < 4; ++j) {
                            matArray.append(mat->GetElement(i, j));
                        }
                    }
                }
                toolObj["matrix"] = matArray;
                
                double color[3];
                tool->getColor(color);
                QJsonArray colorArray;
                colorArray.append(color[0]);
                colorArray.append(color[1]);
                colorArray.append(color[2]);
                toolObj["color"] = colorArray;

                toolsArray.append(toolObj);
            }

            rootObj["tools"] = toolsArray;

            QJsonDocument doc(rootObj);
            const auto bytes = doc.toJson(QJsonDocument::Indented);
            return file.write(bytes) == bytes.size() && file.commit();
        }
    }
    return false;
}

void DataManager::onExportTool()
{
    if (m_tools.empty()) {
        QMessageBox::warning(this, "Export Warning", "No tools to export.");
        return;
    }

    QString defaultName = "Tools_Config";
    QString filePath = DataActionExports::choosePath(
        this,
        "Export Tools",
        defaultName,
        {{"JSON Files (*.json)", "json"}}
    );

    if (filePath.isEmpty()) {
        return;
    }

    bool success = exportTool(filePath.toStdString());

    if (success) {
        QMessageBox::information(this, "Success", "Tools exported successfully!");
    } else {
        QMessageBox::critical(this, "Export Failed", "Failed to save the file.");
    }
}


bool DataManager::setOmniTransform(QString name, Eigen::Matrix4d value)
{
    if (!value.allFinite()) return false;
    for (int i = 0; i < m_transforms.size(); ++i) {
        if (m_transforms[i]->getName() == name) {
            m_transforms[i]->setValue(value);

            QStringList parts;
            for (int r = 0; r < 4; ++r) {
                QStringList rowParts;
                for (int c = 0; c < 4; ++c) {
                    rowParts << QString::number(value(r, c), 'f', 2);
                }
                parts << rowParts.join(", ");
            }
            QString matStr = "[" + parts.join("; ") + "]";

            QTableWidgetItem* item = ui.transform_tw->item(i, 1);
            if (item) {
                const QSignalBlocker block(ui.transform_tw);
                item->setText(matStr);
                item->setToolTip(matStr.replace("; ", "\n"));
            }

            return true;
        }
    }

    return addOmniTransform(name, value);
}


bool DataManager::addOmniTransform(QString name, Eigen::Matrix4d value)
{
    if (!value.allFinite()) return false;
    if (name.isEmpty()) {
        name = QString("Transform-%1").arg(m_transforms.size() + 1);
    }

    QString baseName = name;
    int suffixIndex = 1;
    while (true) {
        bool exists = false;
        for (const auto& transform : m_transforms) {
            if (transform->getName() == name) {
                exists = true;
                break;
            }
        }
        
        if (!exists) break;

        name = QString("%1_%2").arg(baseName).arg(suffixIndex++);
    }

    OmniTransform* newOmniTransform = new OmniTransform(name, value);
    m_transforms.push_back(newOmniTransform);

    int row = ui.transform_tw->rowCount();
    ui.transform_tw->insertRow(row);
    ui.transform_tw->setEditTriggers(QAbstractItemView::DoubleClicked | QAbstractItemView::EditKeyPressed);

    QTableWidgetItem* nameItem = new QTableWidgetItem(newOmniTransform->getName());
    nameItem->setTextAlignment(Qt::AlignCenter);
    nameItem->setFlags(Qt::ItemIsSelectable | Qt::ItemIsEnabled | Qt::ItemIsEditable);
    ui.transform_tw->setItem(row, 0, nameItem);

    QStringList parts;
    for (int i = 0; i < 4; ++i) {
        QStringList rowParts;
        for (int j = 0; j < 4; ++j) {
            rowParts << QString::number(value(i, j), 'f', 2);
        }
        parts << rowParts.join(", ");
    }
    QString matStr = "[" + parts.join("; ") + "]";

    QTableWidgetItem* valueItem = new QTableWidgetItem(matStr);
    valueItem->setTextAlignment(Qt::AlignCenter);
    valueItem->setFlags(Qt::ItemIsSelectable | Qt::ItemIsEnabled | Qt::ItemIsEditable);
    valueItem->setToolTip(matStr.replace("; ", "\n"));
    {
        const QSignalBlocker block(ui.transform_tw);
        ui.transform_tw->setItem(row, 1, valueItem);
    }

    ui.transform_tw->resizeColumnsToContents();

    emit signalAddOmniTransform(newOmniTransform);

    return true;
}


void DataManager::onAddOmniTransform()
{
    if (addOmniTransform("Manually add", Eigen::Matrix4d::Identity())) {
        // Log info if needed
    }
}

bool DataManager::deleteOmniTransform(int index)
{
    if (index < 0 || index >= m_transforms.size()) return false;

    OmniTransform* t = m_transforms[index];
    m_transforms.erase(m_transforms.begin() + index);
    ui.transform_tw->removeRow(index);
    emit signalDeleteOmniTransform(t);
    delete t;

    emit signalUpdateViews();
    return true;
}

void DataManager::onDeleteOmniTransform()
{
    int currentRow = ui.transform_tw->currentRow();
    if (currentRow >= 0) {
        QMessageBox::StandardButton reply;
        reply = QMessageBox::question(this, "Delete OmniTransform",
            "Are you sure you want to delete this transform?",
            QMessageBox::Yes | QMessageBox::No);

        if (reply == QMessageBox::Yes) {
            deleteOmniTransform(currentRow);
        }
    } else {
        QMessageBox::information(this, "Info", "Please select a transform to delete.");
    }
}

bool DataManager::exportOmniTransform(std::string savePath)
{
    if (m_transforms.empty()) return false;

    QSaveFile file(QString::fromStdString(savePath));
    if (!file.open(QIODevice::WriteOnly)) return false;

    QJsonObject transformData;

    for (const auto* t : m_transforms) {
        QJsonArray matrixRows;
        const auto& mat = t->getValueRef();

        for (int i = 0; i < 4; ++i) {
            QJsonArray rowArr;
            for (int j = 0; j < 4; ++j) {
                rowArr.append(mat(i, j));
            }
            matrixRows.append(rowArr);
        }
        transformData.insert(t->getName(), matrixRows);
    }

    QJsonObject rootObj;
    rootObj.insert("Transform", transformData);

    QJsonDocument doc(rootObj);
    const auto bytes = doc.toJson(QJsonDocument::Indented);
    return file.write(bytes) == bytes.size() && file.commit();
}

void DataManager::onExportOmniTransform()
{
    if (m_transforms.empty()) {
        QMessageBox::warning(this, "Export Warning", "No transforms to export.");
        return;
    }

    QString defaultName = "All_Transforms";
    QString filePath = DataActionExports::choosePath(
        this,
        "Export All Transforms",
        defaultName,
        {{"JSON Files (*.json)", "json"}}
    );

    if (filePath.isEmpty()) return;

    if (exportOmniTransform(filePath.toStdString())) {
        QMessageBox::information(this, "Success", "All transforms exported successfully!");
    } else {
        QMessageBox::critical(this, "Export Failed", "Failed to save file.");
    }
}

void DataManager::onEditOmniTransform(QTableWidgetItem* item)
{
    if (!item) return;

    int row = item->row();
    int col = item->column();

    if (row < 0 || row >= m_transforms.size()) return;

    OmniTransform* t = m_transforms[row];

    if (col == 0) {
        const QString name = item->text();
        if (t->getName() == name) return;
        if (name.trimmed().isEmpty() || std::any_of(m_transforms.begin(), m_transforms.end(),
                [&](const OmniTransform* other) { return other != t && other->getName() == name; })) {
            const QSignalBlocker block(ui.transform_tw);
            item->setText(t->getName());
            printInfo("Transform names must be non-empty and unique.");
            return;
        }
        t->setName(name);
        emit signalDataNamesChanged();
    }
    else if (col == 1) {
        QString text = item->text();
        QString cleanText = text;
        cleanText.remove('[').remove(']').replace(';', ' ').replace(',', ' ');
        QStringList parts = cleanText.split(QRegExp("\\s+"), QString::SkipEmptyParts);

        bool isValid = false;
        if (parts.size() == 16) {
            Eigen::Matrix4d mat;
            bool ok = true;
            for (int i = 0; i < 16; ++i) {
                double val = parts[i].toDouble(&ok);
                if (!ok || !std::isfinite(val)) { ok = false; break; }
                mat(i / 4, i % 4) = val;
            }

            if (ok) {
                t->setValue(mat);
                isValid = true;
                emit signalUpdateViews();
            }
        }

        if (isValid) {
            Eigen::Matrix4d val = t->getValue();
            QStringList matParts;
            for (int i = 0; i < 4; ++i) {
                QStringList rowParts;
                for (int j = 0; j < 4; ++j) {
                    rowParts << QString::number(val(i, j), 'f', 2);
                }
                matParts << rowParts.join(", ");
            }
            QString matStr = "[" + matParts.join("; ") + "]";
            
            ui.transform_tw->blockSignals(true);
            item->setText(matStr);
            item->setToolTip(matStr.replace("; ", "\n"));
            ui.transform_tw->blockSignals(false);
        } else {
            Eigen::Matrix4d oldMat = t->getValue();
            QStringList oldParts;
            for (int i = 0; i < 4; ++i) {
                QStringList rowParts;
                for (int j = 0; j < 4; ++j) {
                    rowParts << QString::number(oldMat(i, j), 'f', 2);
                }
                oldParts << rowParts.join(", ");
            }
            QString oldStr = "[" + oldParts.join("; ") + "]";

            ui.transform_tw->blockSignals(true);
            item->setText(oldStr);
            ui.transform_tw->blockSignals(false);
        }
    }
}


bool DataManager::loadOmniTransform(std::string filePath)
{
    QFile file(QString::fromStdString(filePath));
    if (!file.open(QIODevice::ReadOnly)) return false;

    QByteArray data = file.readAll();
    file.close();

    QJsonDocument doc = QJsonDocument::fromJson(data);
    if (doc.isNull() || !doc.isObject()) return false;

    QJsonObject rootObj = doc.object();

    // Key: proceed only when the "Transform" keyword is found.
    if (!rootObj["Transform"].isObject()) {
        return false;
    }

    QJsonObject transformData = rootObj["Transform"].toObject();
    std::vector<std::pair<QString, Eigen::Matrix4d>> pending;

    // Iterate OmniTransform (key: name, value: 4x4 array).
    for (auto it = transformData.begin(); it != transformData.end(); ++it) {
        QString name = it.key();
        QJsonArray matrixRows = it.value().toArray();

        if (matrixRows.size() != 4) return false;
        Eigen::Matrix4d mat;
        for (int i = 0; i < 4; ++i) {
            QJsonArray rowArr = matrixRows[i].toArray();
            if (rowArr.size() != 4) return false;
            for (int j = 0; j < 4; ++j) {
                if (!rowArr[j].isDouble()) return false;
                mat(i, j) = rowArr[j].toDouble();
            }
        }
        if (!mat.allFinite()) return false;
        pending.emplace_back(name, mat);
    }
    for (const auto& [name, mat] : pending) addOmniTransform(name, mat);

    return true;
}

void DataManager::buildCache() {
    m_toolCache.clear();
    m_tableToolRowCache.clear();

    // Cache Tool pointers.
    for (Tool* tool : m_tools) {
        if (tool) m_toolCache.insert(QString::fromStdString(tool->getName()), tool);
    }
    
    // Cache tool UI row indices.
    for (int i = 0; i < ui.tool_tw->rowCount(); ++i) {
        if (auto item = ui.tool_tw->item(i, 0)) {
            m_tableToolRowCache.insert(item->text(), i);
        }
    }
}

void DataManager::onLower2DChanged(int value)
{
    m_lower2Dvalue = value;
    if (ui.lower2Dbox->value() != value) ui.lower2Dbox->setValue(value);
    if (ui.lower2Dbar->value() != value) ui.lower2Dbar->setValue(value);

    if (m_lower2Dvalue > m_upper2Dvalue) {
        ui.upper2Dbox->setValue(m_lower2Dvalue);
    }
    updateProperty();
}

void DataManager::onUpper2DChanged(int value)
{
    m_upper2Dvalue = value;
    if (ui.upper2Dbox->value() != value) ui.upper2Dbox->setValue(value);
    if (ui.upper2Dbar->value() != value) ui.upper2Dbar->setValue(value);

    if (m_upper2Dvalue < m_lower2Dvalue) {
        ui.lower2Dbox->setValue(m_upper2Dvalue);
    }
    updateProperty();
}

void DataManager::onLower3DChanged(int value)
{
    m_lower3Dvalue = value;
    if (ui.lower3Dbox->value() != value) ui.lower3Dbox->setValue(value);
    if (ui.lower3Dbar->value() != value) ui.lower3Dbar->setValue(value);

    if (m_lower3Dvalue > m_upper3Dvalue) {
        ui.upper3Dbox->setValue(m_lower3Dvalue);
    }
    if (m_thresholdActive) {
        updateThresholdMask();
    } else {
        updateProperty();
    }
}

void DataManager::onUpper3DChanged(int value)
{
    m_upper3Dvalue = value;
    if (ui.upper3Dbox->value() != value) ui.upper3Dbox->setValue(value);
    if (ui.upper3Dbar->value() != value) ui.upper3Dbar->setValue(value);

    if (m_upper3Dvalue < m_lower3Dvalue) {
        ui.lower3Dbox->setValue(m_upper3Dvalue);
    }
    if (m_thresholdActive) {
        updateThresholdMask();
    } else {
        updateProperty();
    }
}

void DataManager::onTop3DColorBtnClicked()
{
    QColor color = QColorDialog::getColor(m_top3DColor, this);
    if (color.isValid()) {
        m_top3DColor = color;

        UiTheme::swatch(ui.color3D_btn_top, color);

        emit color3DChanged(m_top3DColor, m_bottom3DColor);
    }
}

void DataManager::onBottom3DColorBtnClicked()
{
    QColor color = QColorDialog::getColor(m_bottom3DColor, this);
    if (color.isValid()) {
        m_bottom3DColor = color;

        UiTheme::swatch(ui.color3D_btn_bot, color);

        emit color3DChanged(m_top3DColor, m_bottom3DColor);
    }
}


void DataManager::updateProperty()
{
    m_lower2Dvalue = ui.lower2Dbox->value();
    m_upper2Dvalue = ui.upper2Dbox->value();
    m_lower3Dvalue = ui.lower3Dbox->value();
    m_upper3Dvalue = ui.upper3Dbox->value();

    if (m_lut2d) {
        const auto before = m_lut2d->GetMTime();
        m_lut2d->SetRange(m_lower2Dvalue, m_upper2Dvalue);
        if (before != m_lut2d->GetMTime()) emit signalUpdateSliceAppearance(true);
    }

    const std::array<int, 2> volumeRange = {m_lower3Dvalue, m_upper3Dvalue};
    if (m_appliedVolumeRange == volumeRange) return;
    m_appliedVolumeRange = volumeRange;

    if (m_ctf3d) {
        m_ctf3d->RemoveAllPoints();
        m_ctf3d->AddRGBPoint(m_lower3Dvalue, m_volColors[0][0], m_volColors[0][1], m_volColors[0][2]);
        m_ctf3d->AddRGBPoint((m_lower3Dvalue + static_cast<double>(m_upper3Dvalue)) / 2.0, m_volColors[1][0], m_volColors[1][1], m_volColors[1][2]);
        m_ctf3d->AddRGBPoint(m_upper3Dvalue, m_volColors[2][0], m_volColors[2][1], m_volColors[2][2]);
    }

    if (m_pwf3d) {
        m_pwf3d->RemoveAllPoints();
        m_pwf3d->AddPoint(m_lower3Dvalue, 1.0);
        m_pwf3d->AddPoint(m_lower3Dvalue + 1.0, 0.5 * m_volOpacity);
        m_pwf3d->AddPoint((m_lower3Dvalue + static_cast<double>(m_upper3Dvalue)) / 2.0, 0.7 * m_volOpacity);
        m_pwf3d->AddPoint(m_upper3Dvalue - 1.0, 0.8 * m_volOpacity);
        m_pwf3d->AddPoint(m_upper3Dvalue, m_volOpacity);
        m_pwf3d->ClampingOff();
    }

    emit signalUpdateVolumeAppearance();
}


QJsonArray DataManager::workspaceVolumeProfile() const
{
    QJsonArray a{m_volOpacity};
    for (const auto& rgb : m_volColors) for (double value : rgb) a.append(value);
    return a;
}

void DataManager::restoreWorkspaceVolumeProfile(const QJsonArray& profile)
{
    if (profile.size()!=10 || profile==workspaceVolumeProfile()) return;
    for (const auto& v : profile) if (!v.isDouble() || !(v.toDouble()>=0 && v.toDouble()<=1)) return;
    m_volOpacity=profile[0].toDouble();
    int i=1; for (auto& rgb : m_volColors) for (double& value : rgb) value=profile[i++].toDouble();
    m_appliedVolumeRange={1,0}; // An inverted range cannot be a valid applied window.
    updateProperty();
}

bool DataManager::activateWorkspaceImage(int row)
{
    if (row < 0 || row >= static_cast<int>(m_images.size()) || !ui.image_tw->item(row,0)) return false;
    onImageTableDoubleClicked(ui.image_tw->item(row,0));
    return m_currentVisualImageIndex == row;
}

void DataManager::onImageTableDoubleClicked(QTableWidgetItem* item)
{
    if (!item) return;
    int row = item->row();
    if (m_paintActive && row != m_currentVisualImageIndex) {
        printInfo("Finish or cancel painting before switching images.");
        return;
    }
    m_currentImageIndex = row;

    if (m_currentVisualImageIndex != -1 && m_currentVisualImageIndex == row) {
        return;
    }

    if (row >= 0 && row < m_images.size()) {
        const int previous = m_currentVisualImageIndex;
        if (previous >= 0) ui.measure_btn->setChecked(false);
        m_currentVisualImageIndex = row;
        emit signalAddImage(m_images[row], row, previous);
        if (m_thresholdActive) updateThresholdMask();
    }
}


void DataManager::onVolumeCboxChanged(bool state)
{
    emit signalChangeVolumeVisualState(state);
}

// ============================================================
// Measure: 3D distance measurement (toggle on/off)
// ============================================================
void DataManager::onMeasureToggled(bool checked)
{
    m_measureStart.reset();
    emit signalMeasureToggled(checked);
}

void DataManager::receiveMeasurePoint(double x, double y, double z)
{
    if (!ui.measure_btn->isChecked() || !std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z)) return;
    printInfo(QString("Point %1: [%2, %3, %4]")
              .arg(m_measureStart ? "B" : "A")
              .arg(x, 0, 'f', 2)
              .arg(y, 0, 'f', 2)
              .arg(z, 0, 'f', 2));

    if (!m_measureStart) {
        m_measureStart = std::array<double, 3>{x, y, z};
        return;
    }
    const auto start = *m_measureStart;
    m_measureStart.reset();
    printInfo(QString("Distance: %1 scene units").arg(std::hypot(x-start[0], y-start[1], z-start[2]), 0, 'f', 3));
}

// ============================================================
// Volume: calculate volume of the selected mesh
// ============================================================
void DataManager::onVolumeCalculation()
{
    int currentRow = ui.mesh_tw->currentRow();
    if (currentRow < 0 || currentRow >= (int)m_meshes.size()) {
        printInfo("Volume: Please select a mesh first.");
        return;
    }

    Model3D* mesh = m_meshes[currentRow];
    if (!mesh || !mesh->getPolydata()) {
        printInfo("Volume: Selected mesh has no data.");
        return;
    }

    auto surface = mesh->getPolydata();
    if (surface->GetNumberOfVerts() || surface->GetNumberOfLines() ||
        !(surface->GetNumberOfPolys() || surface->GetNumberOfStrips())) {
        printInfo("Volume: select a polygon surface, not points or lines.");
        return;
    }
    for (vtkIdType i = 0; i < surface->GetNumberOfPoints(); ++i) {
        double p[3];
        surface->GetPoint(i, p);
        if (!std::isfinite(p[0]) || !std::isfinite(p[1]) || !std::isfinite(p[2])) {
            printInfo("Volume: the surface contains non-finite coordinates. No volume reported.");
            return;
        }
    }
    vtkNew<vtkTriangleFilter> triangles;
    triangles->SetInputData(surface);
    vtkNew<vtkFeatureEdges> edges;
    edges->SetInputConnection(triangles->GetOutputPort());
    edges->BoundaryEdgesOn();
    edges->NonManifoldEdgesOn();
    edges->FeatureEdgesOff();
    edges->ManifoldEdgesOff();
    edges->Update();
    if (edges->GetOutput()->GetNumberOfCells() || !triangles->GetOutput()->GetNumberOfPolys()) {
        printInfo("Volume: the selected mesh is empty, open, or has non-manifold edges. No volume reported.");
        return;
    }
    vtkNew<vtkPolyDataConnectivityFilter> regions;
    regions->SetInputConnection(triangles->GetOutputPort());
    regions->SetExtractionModeToAllRegions();
    regions->Update();
    if (regions->GetNumberOfExtractedRegions() != 1) {
        printInfo("Volume: multiple shells; cavity or overlap semantics are unknown. No volume reported.");
        return;
    }
    vtkNew<vtkPolyDataNormals> oriented;
    oriented->SetInputConnection(triangles->GetOutputPort());
    oriented->ConsistencyOn();
    oriented->SplittingOff();
    oriented->ComputeCellNormalsOn();
    oriented->ComputePointNormalsOff();
    oriented->Update();
    const double volume = GeometryUtils::volumeOfMesh(oriented->GetOutput());
    if (!std::isfinite(volume) || volume <= 0) {
        printInfo("Volume: could not estimate a positive finite volume.");
        return;
    }
    printInfo(QString("Mesh volume estimate for \"%1\": %2 model units cubed (assumes no self-intersections).")
              .arg(QString::fromStdString(mesh->getName()))
              .arg(volume, 0, 'g', 9));
}

// ============================================================
// Project: toggle 2D projection of 3D meshes onto slice views
// ============================================================
void DataManager::onProjectToggled(bool checked)
{
    emit signalProjectToggled(checked);
}

void DataManager::importFiles(const QString& specificType)
{
    QString filter = "All Supported Files (*.stl *.obj *.ply *.vtk *.vtp *.g *.json *.nii *.nii.gz *.nrrd *.mhd *.mha *.dcm *.rom *.txt);;All Files (*)";
    if (!specificType.isEmpty()) {
        filter = QString("%1 (*.%2);;All Files (*)").arg(specificType.toUpper(), specificType.toLower());
    }

    QString fileName = QFileDialog::getOpenFileName(
        this,
        specificType.isEmpty() ? "Select a file" : "Select a " + specificType + " file",
        QStandardPaths::writableLocation(QStandardPaths::DesktopLocation),
        filter
    );

    if (fileName.isEmpty()) {
        printInfo("No document was selected!");
        return;
    }

    importSelectedFile(fileName);
}

void DataManager::importSelectedFile(const QString& fileName)
{
    QFileInfo fileInfo(fileName);
    QString extension = fileInfo.suffix().toLower();
    std::string stdPath = fileName.toStdString();
    bool success = false;

    if (extension == "stl" || extension == "obj" || extension == "ply" || extension == "vtk" || extension == "vtp" || extension == "g") {
        success = add3Dmodel(stdPath);
    }
    else if (extension == "json") {
        success = loadLandmark(stdPath) || loadOmniTransform(stdPath);
    }
    else if (extension == "nii" || extension == "gz" || extension == "nrrd" || extension == "mhd" || extension == "mha" || extension == "dcm") {
        success = addImage(stdPath);
    }
    else if (extension == "rom") {
        success = addTool(fileName);
    }
    else if (extension == "txt") {
        QFile file(fileName);
        if (file.open(QIODevice::ReadOnly | QIODevice::Text)) {
            QTextStream in(&file);
            QString content = "\n*******************************************************************************\n";
            content += in.readAll();
            content += "\n*******************************************************************************";
            
            printInfo(content); 
            success = true;
        }
    }
    else {
        QMessageBox::warning(this, "Warning", "The file is not appropriate!", QMessageBox::Ok);
        return;
    }

    if (success) {
        printInfo("Import file: " + QString::fromStdString(stdPath));
    } else {
        printInfo("Failed to import file: " + QString::fromStdString(stdPath));
    }
}

// ============================================================
// importFolder: recursively scan a directory and auto-import
// ============================================================

bool DataManager::isDicomDirectory(const QDir& dir)
{
    static const QStringList filters{"*.dcm", "*.DCM", "*.ima", "*.IMA"};
    return QDirIterator(dir.path(), filters, QDir::Files).hasNext();
}

void DataManager::scanDirectory(const QDir& dir, QStringList& images, QStringList& models,
                                 QStringList& landmarks, QStringList& transforms, QStringList& tools)
{
    // Step 1: Check if this directory itself is a DICOM directory.
    // If so, treat the whole directory as one image and do NOT recurse into it.
    // This prevents loading individual .dcm slices separately.
    if (isDicomDirectory(dir)) {
        images.append(dir.absolutePath());
        return;
    }

    // Step 2: Check if this directory contains DICOM sub-directories (multi-series case).
    // Example: PatientData/ has sub-folders Series001/, Series002/, each with .dcm files.
    bool hasDicomSubDirs = false;
    QDirIterator subDirIt(dir.path(), QDir::Dirs | QDir::NoDotAndDotDot);
    while (subDirIt.hasNext()) {
        QDir subDir(subDirIt.next());
        if (isDicomDirectory(subDir)) {
            hasDicomSubDirs = true;
            images.append(subDir.absolutePath());
        }
    }

    // If we found DICOM sub-directories, still recurse into non-DICOM sub-directories
    // but skip the DICOM ones (they're already added as images).

    // Step 3: Collect files in current directory by extension.
    QFileInfoList fileInfoList = dir.entryInfoList(QDir::Files | QDir::NoDotAndDotDot);
    for (const QFileInfo& fileInfo : fileInfoList) {
        QString ext = fileInfo.suffix().toLower();
        QString absolutePath = fileInfo.absoluteFilePath();

        if (ext == "stl" || ext == "obj" || ext == "ply" ||
            ext == "vtk" || ext == "vtp" || ext == "g") {
            models.append(absolutePath);
        }
        else if (ext == "json") {
            // Distinguish Landmark vs Transform by reading the JSON root key.
            QFile file(absolutePath);
            if (file.open(QIODevice::ReadOnly)) {
                QJsonDocument doc = QJsonDocument::fromJson(file.readAll());
                file.close();
                if (doc.isObject()) {
                    QJsonObject root = doc.object();
                    if (root.contains("Landmark")) {
                        landmarks.append(absolutePath);
                    }
                    if (root.contains("Transform")) {
                        transforms.append(absolutePath);
                    }
                }
            }
        }
        else if (ext == "nii" || ext == "gz" || ext == "nrrd" ||
                 ext == "mhd" || ext == "mha") {
            images.append(absolutePath);
        }
        else if (ext == "rom") {
            tools.append(absolutePath);
        }
        // .dcm / .ima files at this level are handled by isDicomDirectory() above.
        // .txt and other types are silently skipped.
    }

    // Step 4: Recurse into sub-directories (skip DICOM sub-dirs already handled).
    QDirIterator dirIt(dir.path(), QDir::Dirs | QDir::NoDotAndDotDot);
    while (dirIt.hasNext()) {
        QDir subDir(dirIt.next());
        // Skip if this sub-dir was already added as a DICOM image.
        if (hasDicomSubDirs && isDicomDirectory(subDir)) {
            continue;
        }
        scanDirectory(subDir, images, models, landmarks, transforms, tools);
    }
}

void DataManager::importFolder()
{
    QString dirPath = QFileDialog::getExistingDirectory(
        this,
        "Select Folder to Import",
        QStandardPaths::writableLocation(QStandardPaths::DesktopLocation),
        QFileDialog::ShowDirsOnly | QFileDialog::DontResolveSymlinks
    );

    if (dirPath.isEmpty()) {
        printInfo("Folder import canceled.");
        return;
    }

    printInfo("Scanning folder: " + dirPath + " ...");
    QCoreApplication::processEvents();

    // Collect all files by category.
    QStringList imagePaths, modelPaths, landmarkPaths, transformPaths, toolPaths;
    QDir rootDir(dirPath);
    scanDirectory(rootDir, imagePaths, modelPaths, landmarkPaths, transformPaths, toolPaths);

    int totalCount = imagePaths.size() + modelPaths.size() + landmarkPaths.size()
                   + transformPaths.size() + toolPaths.size();

    if (totalCount == 0) {
        printInfo("No supported files found in: " + dirPath);
        return;
    }

    printInfo(QString("Found %1 file(s). Importing...").arg(totalCount));
    QCoreApplication::processEvents();

    int successCount = 0;
    int failCount = 0;

    // Import in order: Images first (establish coordinate system), then models,
    // landmarks, transforms, and finally tools.

    // --- Images ---
    for (const QString& path : imagePaths) {
        QFileInfo fi(path);
        QString displayName = fi.isDir() ? fi.fileName() : fi.fileName();
        if (addImage(path.toStdString())) {
            successCount++;
            printInfo("[Image] Loaded: " + displayName);
        } else {
            failCount++;
            printInfo("[Image] FAILED: " + displayName);
        }
        QCoreApplication::processEvents();
    }

    // --- 3D Models ---
    for (const QString& path : modelPaths) {
        QFileInfo fi(path);
        if (add3Dmodel(path.toStdString())) {
            successCount++;
            printInfo("[Model] Loaded: " + fi.fileName());
        } else {
            failCount++;
            printInfo("[Model] FAILED: " + fi.fileName());
        }
        QCoreApplication::processEvents();
    }

    // --- Landmarks ---
    for (const QString& path : landmarkPaths) {
        QFileInfo fi(path);
        if (loadLandmark(path.toStdString())) {
            successCount++;
            printInfo("[Landmark] Loaded: " + fi.fileName());
        } else {
            failCount++;
            printInfo("[Landmark] FAILED: " + fi.fileName());
        }
        QCoreApplication::processEvents();
    }

    // --- Transforms ---
    for (const QString& path : transformPaths) {
        QFileInfo fi(path);
        if (loadOmniTransform(path.toStdString())) {
            successCount++;
            printInfo("[Transform] Loaded: " + fi.fileName());
        } else {
            failCount++;
            printInfo("[Transform] FAILED: " + fi.fileName());
        }
        QCoreApplication::processEvents();
    }

    // --- Tools ---
    for (const QString& path : toolPaths) {
        QFileInfo fi(path);
        if (addTool(path)) {
            successCount++;
            printInfo("[Tool] Loaded: " + fi.fileName());
        } else {
            failCount++;
            printInfo("[Tool] FAILED: " + fi.fileName());
        }
        QCoreApplication::processEvents();
    }

    // --- Summary ---
    printInfo("-------------------------------------------------------");
    QString summary = QString("Folder import complete: %1 succeeded, %2 failed\n"
                              "  Images: %3  Models: %4  Landmarks: %5  Transforms: %6  Tools: %7")
                      .arg(successCount).arg(failCount)
                      .arg(imagePaths.size()).arg(modelPaths.size())
                      .arg(landmarkPaths.size()).arg(transformPaths.size())
                      .arg(toolPaths.size());
    printInfo(summary);
}

void DataManager::onThresholdToggled(bool checked)
{
    if (checked && (m_currentVisualImageIndex < 0 || m_currentVisualImageIndex >= static_cast<int>(m_images.size())
                    || !m_images[m_currentVisualImageIndex]->getImageData())) {
        const QSignalBlocker block(ui.threshold_btn);
        ui.threshold_btn->setChecked(false);
        printInfo("Threshold: double-click an image row to display it first.");
        return;
    }
    m_thresholdActive = checked;

    if (checked) {
        // Enter threshold mode: show mask overlay immediately
        updateThresholdMask();
    } else {
        // Exit threshold mode: ask user whether to reconstruct
        QMessageBox::StandardButton reply = QMessageBox::question(
            this, "Threshold Segmentation",
            QString("Reconstruct 3D mesh?\n\nImage intensity range: [%1, %2]")
                .arg(m_lower3Dvalue).arg(m_upper3Dvalue),
            QMessageBox::Yes | QMessageBox::No);

        emit signalThresholdToggled(false);
        updateProperty();

        if (reply != QMessageBox::Yes) {
            printInfo("Threshold segmentation cancelled.");
            return;
        }

        if (m_currentVisualImageIndex < 0 || m_currentVisualImageIndex >= (int)m_images.size()) {
            printInfo("No image loaded for threshold segmentation.");
            return;
        }

        Image* img = m_images[m_currentVisualImageIndex];
        vtkImageData* imageData = img->getImageData();
        if (!imageData) {
            printInfo("Image data is empty.");
            return;
        }

        m_imageThreshold->SetInputData(imageData);
        m_imageThreshold->ThresholdBetween(m_lower3Dvalue, m_upper3Dvalue);
        m_imageThreshold->Update();

        vtkSmartPointer<vtkMarchingCubes> marchingCubes = vtkSmartPointer<vtkMarchingCubes>::New();
        marchingCubes->SetInputConnection(m_imageThreshold->GetOutputPort());
        marchingCubes->SetValue(0, 0.5);
        marchingCubes->ComputeNormalsOn();
        marchingCubes->Update();

        vtkPolyData* output = marchingCubes->GetOutput();
        if (!output || output->GetNumberOfPoints() == 0) {
            printInfo("Threshold segmentation produced empty mesh (image intensity range: " +
                      QString::number(m_lower3Dvalue) + " ~ " + QString::number(m_upper3Dvalue) + ").");
            return;
        }

        Model3D* newMesh = new Model3D();
        newMesh->setPolydata(output);
        newMesh->setName("Threshold_" + std::to_string(m_lower3Dvalue) + "_" + std::to_string(m_upper3Dvalue));

        // Set color from config
        QJsonObject dmConfig = m_config["DataManager"].toObject();
        QJsonObject meshConfig = dmConfig["meshes"].toObject();
        QJsonArray colorList = meshConfig["colors"].toArray();
        double r = 1.0, g = 1.0, b = 1.0;
        if (!colorList.isEmpty()) {
            int index = m_meshes.size() % colorList.size();
            QJsonArray rgb = colorList[index].toArray();
            r = rgb[0].toDouble();
            g = rgb[1].toDouble();
            b = rgb[2].toDouble();
        }
        double c[3] = { r, g, b };
        newMesh->setColor(c);
        newMesh->setOpacity(meshConfig["opacity"].toDouble(1.0));
        newMesh->setVisible(meshConfig["visible"].toInt(1));
        newMesh->createActor();

        m_meshes.push_back(newMesh);

        // Add table row (same pattern as add3Dmodel)
        int row = ui.mesh_tw->rowCount();
        ui.mesh_tw->insertRow(row);

        QTableWidgetItem* nameItem = new QTableWidgetItem(QString::fromStdString(newMesh->getName()));
        nameItem->setTextAlignment(Qt::AlignCenter);
        nameItem->setFlags(Qt::ItemIsSelectable | Qt::ItemIsEnabled);
        ui.mesh_tw->setItem(row, 0, nameItem);

        // Visible button
        QWidget* visContainer = new QWidget();
        visContainer->setStyleSheet("background-color: transparent;");
        QHBoxLayout* visLayout = new QHBoxLayout(visContainer);
        visLayout->setContentsMargins(0, 0, 0, 0);
        visLayout->setAlignment(Qt::AlignCenter);
        QPushButton* visBtn = new QPushButton();
        visBtn->setFlat(true);
        visBtn->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
        UiTheme::visibility(visBtn, newMesh->getVisible());
        connect(visBtn, &QPushButton::clicked, [=]() {
            newMesh->setVisible(!newMesh->getVisible());
            UiTheme::visibility(visBtn, newMesh->getVisible());
            emit signalUpdateViews();
        });
        visLayout->addWidget(visBtn);
        ui.mesh_tw->setCellWidget(row, 1, visContainer);

        // Opacity slider
        QWidget* opContainer = new QWidget();
        opContainer->setStyleSheet("background-color: transparent;");
        QHBoxLayout* opLayout = new QHBoxLayout(opContainer);
        opLayout->setContentsMargins(4, 0, 4, 0);
        opLayout->setAlignment(Qt::AlignCenter);
        QSlider* slider = new QSlider(Qt::Horizontal);
        slider->setStyleSheet(UiTheme::rails());
        slider->setRange(0, 100);
        slider->setValue(static_cast<int>(newMesh->getOpacity() * 100));
        slider->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
        connect(slider, &QSlider::valueChanged, [=](int value) {
            newMesh->setOpacity(value / 100.0);
            emit signalUpdateViews();
        });
        opLayout->addWidget(slider);
        ui.mesh_tw->setCellWidget(row, 2, opContainer);

        // Color button
        QWidget* colorContainer = new QWidget();
        QHBoxLayout* colorLayout = new QHBoxLayout(colorContainer);
        colorContainer->setStyleSheet("background-color: transparent;");
        colorLayout->setContentsMargins(2, 2, 2, 2);
        colorLayout->setAlignment(Qt::AlignCenter);
        QPushButton* colorBtn = new QPushButton();
        colorBtn->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
        UiTheme::swatch(colorBtn, QColor::fromRgbF(r, g, b));
        connect(colorBtn, &QPushButton::clicked, [=]() {
            const double* init_c = newMesh->getColor();
            QColor initColor = QColor::fromRgbF(init_c[0], init_c[1], init_c[2]);
            QColor newColor = QColorDialog::getColor(initColor, this, "Select Model Color");
            if (newColor.isValid()) {
                double rgb[3] = { newColor.redF(), newColor.greenF(), newColor.blueF() };
                newMesh->setColor(rgb);
                UiTheme::swatch(colorBtn, newColor);
            }
            emit signalUpdateViews();
        });
        colorLayout->addWidget(colorBtn);
        ui.mesh_tw->setCellWidget(row, 3, colorContainer);

        // Tool combo box
        QWidget* toolContainer = new QWidget();
        toolContainer->setStyleSheet("background-color: transparent;");
        QHBoxLayout* toolLayout = new QHBoxLayout(toolContainer);
        toolLayout->setContentsMargins(2, 0, 2, 0);
        toolLayout->setAlignment(Qt::AlignCenter);
        QComboBox* toolCbb = new QComboBox();
        UiTheme::field(toolCbb, UiTheme::Family::Cell);
        toolCbb->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
        toolCbb->addItem("None");
        for (const auto& tool : m_tools) {
            if (tool) toolCbb->addItem(QString::fromStdString(tool->getName()));
        }
        toolLayout->addWidget(toolCbb);
        ui.mesh_tw->setCellWidget(row, 4, toolContainer);

        // Orientation text
        QTableWidgetItem* orientItem = new QTableWidgetItem(QString::fromStdString(newMesh->getOrientation()));
        orientItem->setTextAlignment(Qt::AlignCenter);
        orientItem->setFlags(Qt::ItemIsSelectable | Qt::ItemIsEnabled);
        ui.mesh_tw->setItem(row, 5, orientItem);

        emit signalAddMesh(newMesh);
        printInfo("Threshold mesh created: image intensity [" +
                  QString::number(m_lower3Dvalue) + ", " +
                  QString::number(m_upper3Dvalue) + "] " +
                  QString::number(output->GetNumberOfPoints()) + " points");
    }
}

void DataManager::updateThresholdMask()
{
    if (!m_thresholdActive) return;
    if (m_currentVisualImageIndex < 0 || m_currentVisualImageIndex >= (int)m_images.size()) return;

    Image* img = m_images[m_currentVisualImageIndex];
    vtkImageData* imageData = img->getImageData();
    if (!imageData) return;

    const auto& reslices = img->getReslices();
    if (reslices.size() < 3) return;

    // Nearest-neighbor sampling selects one source voxel, so threshold only
    // that slice. The stencil keeps out-of-volume pixels off even if 0 passes.
    for (int i = 0; i < 3; ++i) {
        if (!m_thresholdOverlayActors[i]) {
            auto& slice = m_thresholdReslices[i];
            slice = vtkSmartPointer<vtkImageReslice>::New();
            slice->SetOutputDimensionality(2);
            slice->SetInterpolationModeToNearestNeighbor();
            slice->GenerateStencilOutputOn();

            auto& mask = m_thresholdSliceMasks[i];
            mask = vtkSmartPointer<vtkImageThreshold>::New();
            mask->SetInputConnection(slice->GetOutputPort());
            mask->SetInValue(1);
            mask->SetOutValue(0);
            mask->SetOutputScalarTypeToUnsignedChar();
            mask->SetEnableSMP(false);
            mask->SetNumberOfThreads(1);

            auto clippedMask = vtkSmartPointer<vtkImageStencil>::New();
            clippedMask->SetInputConnection(mask->GetOutputPort());
            clippedMask->SetStencilConnection(slice->GetStencilOutputPort());
            clippedMask->SetBackgroundValue(0);
            clippedMask->SetEnableSMP(false);
            clippedMask->SetNumberOfThreads(1);

            auto colors = vtkSmartPointer<vtkImageMapToColors>::New();
            colors->SetLookupTable(m_thresholdLut);
            colors->SetInputConnection(clippedMask->GetOutputPort());
            colors->PassAlphaToOutputOn();

            m_thresholdOverlayActors[i] = vtkSmartPointer<vtkImageActor>::New();
            m_thresholdOverlayActors[i]->GetMapper()->SetInputConnection(
                colors->GetOutputPort());
            m_thresholdOverlayActors[i]->SetOpacity(0.5);
        }
        m_thresholdSliceMasks[i]->ThresholdBetween(m_lower3Dvalue, m_upper3Dvalue);
    }

    syncThresholdResliceAxes();
    emit signalThresholdToggled(true);
}

void DataManager::syncThresholdResliceAxes()
{
    if (!m_thresholdActive || m_currentVisualImageIndex < 0 ||
        m_currentVisualImageIndex >= static_cast<int>(m_images.size())) return;
    Image* img = m_images[m_currentVisualImageIndex];
    const auto& reslices = img->getReslices();

    for (int i = 0; i < 3; ++i) {
        if (m_thresholdReslices[i] && i < static_cast<int>(reslices.size()) && reslices[i]) {
            m_thresholdReslices[i]->SetInputData(img->getImageData());
            m_thresholdReslices[i]->SetResliceAxes(reslices[i]->GetResliceAxes());
        }
    }
}

// ============================================================
// Slice Planes: toggle slice plane visibility in 3D view
// ============================================================
void DataManager::onSlicePlanesToggled(bool checked)
{
    m_slicePlanesActive = checked;
    emit signalSlicePlanesToggled(checked);
}

// ============================================================
// Paint Tool: draw on 2D slices, reconstruct on toggle off
// ============================================================
void DataManager::onPaintToggled(bool checked)
{
    m_paintActive = checked;

    if (checked) {
        // Initialize labelmap with same dimensions as current image
        if (m_currentVisualImageIndex < 0 || m_currentVisualImageIndex >= (int)m_images.size()) {
            printInfo("Paint: double-click an image row to display it first.");
            const QSignalBlocker block(ui.paint_btn);
            ui.paint_btn->setChecked(false);
            m_paintActive = false;
            return;
        }

        Image* img = m_images[m_currentVisualImageIndex];
        vtkImageData* imageData = img->getImageData();
        if (!imageData) {
            printInfo("Image data is empty.");
            const QSignalBlocker block(ui.paint_btn);
            ui.paint_btn->setChecked(false);
            m_paintActive = false;
            return;
        }

        int extent[6];
        imageData->GetExtent(extent);
        double origin[3], spacing[3];
        imageData->GetOrigin(origin);
        imageData->GetSpacing(spacing);

        // Create labelmap (unsigned char, 0=background, 1=painted)
        m_paintLabelmap = vtkSmartPointer<vtkImageData>::New();
        m_paintLabelmap->SetExtent(extent);
        m_paintLabelmap->SetOrigin(origin);
        m_paintLabelmap->SetSpacing(spacing);
        m_paintLabelmap->AllocateScalars(VTK_UNSIGNED_CHAR, 1);
        memset(m_paintLabelmap->GetScalarPointer(), 0,
               static_cast<size_t>(m_paintLabelmap->GetNumberOfPoints()));

        // Create LUT for paint overlay (semi-transparent red)
        m_paintLut = vtkSmartPointer<vtkLookupTable>::New();
        m_paintLut->SetNumberOfTableValues(2);
        m_paintLut->SetTableValue(0, 0.0, 0.0, 0.0, 0.0);      // transparent
        m_paintLut->SetTableValue(1, 1.0, 0.0, 0.0, 0.5);      // semi-transparent red
        m_paintLut->SetTableRange(0, 1);
        m_paintLut->Build();

        // Create overlay pipeline for each 2D view
        const auto& reslices = img->getReslices();
        for (int i = 0; i < 3 && i < (int)reslices.size(); ++i) {
            vtkSmartPointer<vtkImageReslice> paintReslice = vtkSmartPointer<vtkImageReslice>::New();
            paintReslice->SetInputData(m_paintLabelmap);
            paintReslice->SetOutputDimensionality(2);
            paintReslice->SetInterpolationModeToNearestNeighbor();
            paintReslice->SetResliceAxes(reslices[i]->GetResliceAxes());

            m_paintColorMap[i] = vtkSmartPointer<vtkImageMapToColors>::New();
            m_paintColorMap[i]->SetLookupTable(m_paintLut);
            m_paintColorMap[i]->SetInputConnection(paintReslice->GetOutputPort());
            m_paintColorMap[i]->PassAlphaToOutputOn();

            m_paintOverlayActors[i] = vtkSmartPointer<vtkImageActor>::New();
            m_paintOverlayActors[i]->GetMapper()->SetInputConnection(
                m_paintColorMap[i]->GetOutputPort());
            m_paintOverlayActors[i]->SetOpacity(0.5);
        }

        emit signalPaintToggled(true);
        printInfo("Paint mode ON. Drag on 2D slices to paint. Brush radius: " + QString::number(kBrushRadius));
    } else {
        // Toggle off: ask to reconstruct
        QMessageBox::StandardButton reply = QMessageBox::question(
            this, "Paint Tool",
            "Reconstruct 3D mesh from painted region?",
            QMessageBox::Yes | QMessageBox::No);

        emit signalPaintToggled(false);

        // The renderer has removed these actors. Their reslicers still own the mask.
        for (auto& actor : m_paintOverlayActors) actor = nullptr;
        for (auto& colors : m_paintColorMap) colors = nullptr;
        m_paintLut = nullptr;

        if (reply != QMessageBox::Yes) {
            printInfo("Paint discarded.");
            m_paintLabelmap = nullptr;
            return;
        }

        // Marching cubes on labelmap
        if (!m_paintLabelmap) {
            printInfo("No painted region.");
            return;
        }

        vtkSmartPointer<vtkMarchingCubes> mc = vtkSmartPointer<vtkMarchingCubes>::New();
        mc->SetInputData(m_paintLabelmap);
        mc->SetValue(0, 0.5);
        mc->ComputeNormalsOn();
        mc->Update();

        vtkPolyData* output = mc->GetOutput();
        if (!output || output->GetNumberOfPoints() == 0) {
            printInfo("Paint region is empty, no mesh created.");
            m_paintLabelmap = nullptr;
            return;
        }

        Model3D* newMesh = new Model3D();
        newMesh->setPolydata(output);
        newMesh->setName("Paint_Mesh");

        QJsonObject dmConfig = m_config["DataManager"].toObject();
        QJsonObject meshConfig = dmConfig["meshes"].toObject();
        QJsonArray colorList = meshConfig["colors"].toArray();
        double r = 1.0, g = 0.0, b = 0.0;
        if (!colorList.isEmpty()) {
            int index = m_meshes.size() % colorList.size();
            QJsonArray rgb = colorList[index].toArray();
            r = rgb[0].toDouble();
            g = rgb[1].toDouble();
            b = rgb[2].toDouble();
        }
        double c[3] = { r, g, b };
        newMesh->setColor(c);
        newMesh->setOpacity(meshConfig["opacity"].toDouble(1.0));
        newMesh->setVisible(meshConfig["visible"].toInt(1));
        newMesh->createActor();

        m_meshes.push_back(newMesh);

        // Add table row
        int row = ui.mesh_tw->rowCount();
        ui.mesh_tw->insertRow(row);

        QTableWidgetItem* nameItem = new QTableWidgetItem(QString::fromStdString(newMesh->getName()));
        nameItem->setTextAlignment(Qt::AlignCenter);
        nameItem->setFlags(Qt::ItemIsSelectable | Qt::ItemIsEnabled);
        ui.mesh_tw->setItem(row, 0, nameItem);

        QWidget* visContainer = new QWidget();
        visContainer->setStyleSheet("background-color: transparent;");
        QHBoxLayout* visLayout = new QHBoxLayout(visContainer);
        visLayout->setContentsMargins(0, 0, 0, 0);
        visLayout->setAlignment(Qt::AlignCenter);
        QPushButton* visBtn = new QPushButton();
        visBtn->setFlat(true);
        visBtn->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
        UiTheme::visibility(visBtn, newMesh->getVisible());
        connect(visBtn, &QPushButton::clicked, [=]() {
            newMesh->setVisible(!newMesh->getVisible());
            UiTheme::visibility(visBtn, newMesh->getVisible());
            emit signalUpdateViews();
        });
        visLayout->addWidget(visBtn);
        ui.mesh_tw->setCellWidget(row, 1, visContainer);

        QWidget* opContainer = new QWidget();
        opContainer->setStyleSheet("background-color: transparent;");
        QHBoxLayout* opLayout = new QHBoxLayout(opContainer);
        opLayout->setContentsMargins(4, 0, 4, 0);
        opLayout->setAlignment(Qt::AlignCenter);
        QSlider* slider = new QSlider(Qt::Horizontal);
        slider->setStyleSheet(UiTheme::rails());
        slider->setRange(0, 100);
        slider->setValue(static_cast<int>(newMesh->getOpacity() * 100));
        slider->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
        connect(slider, &QSlider::valueChanged, [=](int value) {
            newMesh->setOpacity(value / 100.0);
            emit signalUpdateViews();
        });
        opLayout->addWidget(slider);
        ui.mesh_tw->setCellWidget(row, 2, opContainer);

        QWidget* colorContainer = new QWidget();
        QHBoxLayout* colorLayout = new QHBoxLayout(colorContainer);
        colorContainer->setStyleSheet("background-color: transparent;");
        colorLayout->setContentsMargins(2, 2, 2, 2);
        colorLayout->setAlignment(Qt::AlignCenter);
        QPushButton* colorBtn = new QPushButton();
        colorBtn->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
        UiTheme::swatch(colorBtn, QColor::fromRgbF(r, g, b));
        connect(colorBtn, &QPushButton::clicked, [=]() {
            const double* init_c = newMesh->getColor();
            QColor initColor = QColor::fromRgbF(init_c[0], init_c[1], init_c[2]);
            QColor newColor = QColorDialog::getColor(initColor, this, "Select Model Color");
            if (newColor.isValid()) {
                double rgb[3] = { newColor.redF(), newColor.greenF(), newColor.blueF() };
                newMesh->setColor(rgb);
                UiTheme::swatch(colorBtn, newColor);
            }
            emit signalUpdateViews();
        });
        colorLayout->addWidget(colorBtn);
        ui.mesh_tw->setCellWidget(row, 3, colorContainer);

        QWidget* toolContainer = new QWidget();
        toolContainer->setStyleSheet("background-color: transparent;");
        QHBoxLayout* toolLayout = new QHBoxLayout(toolContainer);
        toolLayout->setContentsMargins(2, 0, 2, 0);
        toolLayout->setAlignment(Qt::AlignCenter);
        QComboBox* toolCbb = new QComboBox();
        UiTheme::field(toolCbb, UiTheme::Family::Cell);
        toolCbb->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
        toolCbb->addItem("None");
        for (const auto& tool : m_tools) {
            if (tool) toolCbb->addItem(QString::fromStdString(tool->getName()));
        }
        toolLayout->addWidget(toolCbb);
        ui.mesh_tw->setCellWidget(row, 4, toolContainer);

        QTableWidgetItem* orientItem = new QTableWidgetItem(QString::fromStdString(newMesh->getOrientation()));
        orientItem->setTextAlignment(Qt::AlignCenter);
        orientItem->setFlags(Qt::ItemIsSelectable | Qt::ItemIsEnabled);
        ui.mesh_tw->setItem(row, 5, orientItem);

        emit signalAddMesh(newMesh);
        printInfo("Paint mesh created: " + QString::number(output->GetNumberOfPoints()) + " points");

        m_paintLabelmap = nullptr;
    }
}

bool DataManager::paintSliceHit(int viewerIndex, const vtkProp* pickedProp, const double mapperPosition[3])
{
    if (!m_paintActive || !m_paintLabelmap || !pickedProp || !mapperPosition ||
        m_currentVisualImageIndex < 0 || m_currentVisualImageIndex >= static_cast<int>(m_images.size())) return false;
    const int slice = viewerIndex == 0 ? 0 : viewerIndex == 2 ? 1 : viewerIndex == 3 ? 2 : -1;
    if (slice < 0) return false;
    const auto* image = m_images[m_currentVisualImageIndex];
    const auto& reslices = image->getReslices();
    if (!image->hasActor(viewerIndex, pickedProp) ||
        slice >= static_cast<int>(reslices.size()) || !reslices[slice] || !reslices[slice]->GetResliceAxes()) return false;

    // The mapper reports physical coordinates in the displayed 2D slice, not the input volume.
    const double uv[4]{mapperPosition[0], mapperPosition[1], 0, 1};
    double world[4];
    reslices[slice]->GetResliceAxes()->MultiplyPoint(uv, world);
    const auto* extent = m_paintLabelmap->GetExtent();
    const auto* origin = m_paintLabelmap->GetOrigin();
    const auto* spacing = m_paintLabelmap->GetSpacing();
    for (int d = 0; d < 3; ++d) {
        const double voxel = (world[d] - origin[d]) / spacing[d];
        if (!std::isfinite(voxel) || voxel < extent[2*d] - 0.5 || voxel >= extent[2*d+1] + 0.5) return false;
    }
    paintAtPosition(viewerIndex, world);
    return true;
}

void DataManager::paintAtPosition(int, double worldPos[3])
{
    if (!m_paintActive || !m_paintLabelmap) return;
    if (m_currentVisualImageIndex < 0 || m_currentVisualImageIndex >= (int)m_images.size()) return;

    Image* img = m_images[m_currentVisualImageIndex];
    vtkImageData* imageData = img->getImageData();
    if (!imageData) return;

    double origin[3], spacing[3];
    imageData->GetOrigin(origin);
    imageData->GetSpacing(spacing);
    int extent[6];
    imageData->GetExtent(extent);

    // Convert world position to voxel index
    int voxelIdx[3];
    for (int d = 0; d < 3; ++d) {
        voxelIdx[d] = static_cast<int>((worldPos[d] - origin[d]) / spacing[d] + 0.5);
    }

    // Each Y/Z row crosses the same integer sphere in one contiguous X span.
    constexpr int r = kBrushRadius;
    // Exact integer half-width for each possible remaining squared radius.
    static constexpr auto widths = [] {
        std::array<int, kBrushRadius*kBrushRadius + 1> result{};
        int half = 0;
        for (int n = 0; n <= kBrushRadius*kBrushRadius; ++n) {
            if ((half+1)*(half+1) <= n) ++half;
            result[n] = half;
        }
        return result;
    }();
    const int* maskExtent = m_paintLabelmap->GetExtent();
    for (int d = 0; d < 3; ++d) {
        extent[2*d] = std::max(extent[2*d], maskExtent[2*d]);
        extent[2*d+1] = std::min(extent[2*d+1], maskExtent[2*d+1]);
    }
    auto* base = static_cast<unsigned char*>(m_paintLabelmap->GetScalarPointer());
    if (!base) return;
    vtkIdType stride[3];
    m_paintLabelmap->GetIncrements(stride);
    bool changed = false;
    for (int dz = -r; dz <= r; ++dz) {
        const vtkIdType z = static_cast<vtkIdType>(voxelIdx[2]) + dz;
        if (z < extent[4] || z > extent[5]) continue;
        for (int dy = -r; dy <= r; ++dy) {
            const vtkIdType y = static_cast<vtkIdType>(voxelIdx[1]) + dy;
            const int remaining = r*r - dz*dz - dy*dy;
            if (remaining < 0 || y < extent[2] || y > extent[3]) continue;
            const int half = widths[remaining];
            const vtkIdType cx = voxelIdx[0];
            const auto left = std::max<vtkIdType>(extent[0], cx - half);
            const auto right = std::min<vtkIdType>(extent[1], cx + half);
            if (left > right) continue;
            auto* first = base + ((z - maskExtent[4]) * stride[2] +
                (y - maskExtent[2]) * stride[1] + (left - maskExtent[0]));
            auto* end = first + (right - left + 1);
            auto* unpainted = std::find_if(first, end, [](unsigned char v) { return v != 1; });
            if (unpainted != end) {
                std::fill(unpainted, end, static_cast<unsigned char>(1));
                changed = true;
            }
        }
    }

    if (changed) {
        m_paintLabelmap->Modified();
        emit signalUpdateSliceAppearance(false);
    }
}

void DataManager::syncPaintResliceAxes()
{
    if (!m_paintActive || m_currentVisualImageIndex < 0 ||
        m_currentVisualImageIndex >= static_cast<int>(m_images.size())) return;
    Image* img = m_images[m_currentVisualImageIndex];
    const auto& reslices = img->getReslices();

    for (int i = 0; i < 3; ++i) {
        if (m_paintColorMap[i] && i < (int)reslices.size()) {
            vtkImageReslice* paintReslice = vtkImageReslice::SafeDownCast(
                m_paintColorMap[i]->GetInputConnection(0, 0)->GetProducer());
            if (paintReslice && reslices[i]) {
                paintReslice->SetResliceAxes(reslices[i]->GetResliceAxes());
            }
        }
    }
}
