#include "DataActionsAudit.h"
#include "DataManager.h"

#include <QApplication>
#include <QEvent>
#include <QFile>
#include <QFileInfo>
#include <QFileDialog>
#include <QLineEdit>
#include <QMessageBox>
#include <QTemporaryDir>
#include <QTimer>
#include <cstring>
#include <cstdio>
#include <vtkImageMapper3D.h>
#include <vtkMatrix4x4.h>
#include <vtkNew.h>
#include <vtkNIFTIImageReader.h>
#include <vtkPointData.h>
#include <vtkPolyDataReader.h>
#include <vtkStringArray.h>

namespace {
bool fail(const char* what) {
    std::fprintf(stderr, "data_actions_failed=%s\n", what);
    return false;
}

class Dialogs final : public QObject {
public:
    Dialogs() { QApplication::setAttribute(Qt::AA_DontUseNativeDialogs); qApp->installEventFilter(this); }
    ~Dialogs() override {
        qApp->removeEventFilter(this);
        QApplication::setAttribute(Qt::AA_DontUseNativeDialogs, prior);
    }
    QString savePath;
    int saved = 0, success = 0, unexpected = 0;
private:
    const bool prior = QApplication::testAttribute(Qt::AA_DontUseNativeDialogs);
    bool eventFilter(QObject* object, QEvent* event) override {
        if (event->type() != QEvent::Show) return false;
        if (auto* file = qobject_cast<QFileDialog*>(object)) {
            QTimer::singleShot(0, file, [this, file] {
                const auto filters = file->nameFilters();
                const QString filter = filters.filter("*.vtk").value(0);
                if (savePath.isEmpty() || filter.isEmpty() || !filters.filter("*.stl").isEmpty()) {
                    ++unexpected; file->reject(); return;
                }
                file->selectNameFilter(filter);
                const QFileInfo target(savePath);
                file->setDirectory(target.absolutePath());
                auto* name = file->findChild<QLineEdit*>("fileNameEdit");
                if (!name) { ++unexpected; file->reject(); return; }
                name->setText(target.fileName());
                if (file->selectedFiles().size() != 1 || QFileInfo(file->selectedFiles().front()).absoluteFilePath() != target.absoluteFilePath()) {
                    ++unexpected; file->reject(); return;
                }
                ++saved;
                static_cast<QDialog*>(file)->accept();
                if (file->isVisible()) { ++unexpected; file->reject(); }
            });
        } else if (auto* box = qobject_cast<QMessageBox*>(object)) {
            if (box->windowTitle() == "Success") ++success; else ++unexpected;
            QTimer::singleShot(0, box, &QDialog::reject);
        }
        return false;
    }
};

bool palette(DataManager& data) {
    auto& ui = data.getUi();
    ui.threshold_btn->click();
    ui.paint_btn->click();
    if (ui.threshold_btn->isChecked() || ui.paint_btn->isChecked() || data.isPaintActive() ||
        !ui.info_te->toPlainText().contains("double-click an image")) return fail("no displayed image");
    ui.measure_btn->click();
    data.receiveMeasurePoint(100, 0, 0);
    ui.measure_btn->click();
    ui.info_te->clear();
    data.receiveMeasurePoint(200, 0, 0);
    if (!ui.info_te->toPlainText().isEmpty()) return fail("disabled measurement");
    ui.measure_btn->click();
    data.receiveMeasurePoint(1, 2, 3);
    if (ui.info_te->toPlainText().contains("Distance:")) return fail("stale first point");
    data.receiveMeasurePoint(1, 5, 7);
    const QString log = ui.info_te->toPlainText();
    ui.measure_btn->click();
    return (log.contains("Point A:") && log.contains("Point B:") && log.contains("Distance: 5.000 scene units")) ||
        fail("two-point distance");
}

bool landmarks(DataManager& data, Dialogs& dialogs, const QTemporaryDir& dir) {
    auto& ui = data.getUi();
    ui.add_landmark_btn->click();
    if (data.getLandmarks().size() != 1) return fail("add landmark button");
    double xyz[]{1.234567891, 2.345678912, 3.456789123};
    if (!data.addLandmark(xyz, "set two", "RAS")) return fail("add RAS landmark");
    QLineEdit editor;
    const auto idx = ui.landmark_tw->model()->index(1, 1);
    ui.landmark_tw->itemDelegateForColumn(1)->setEditorData(&editor, idx);
    if (editor.text().section(',', 0, 0).toDouble() != -xyz[0]) return fail("landmark editor rounded input");
    dialogs.savePath = dir.filePath("points.vtk");
    ui.export_landmark_btn->click();
    if (dialogs.saved != 1 || dialogs.success != 1) return fail("landmark export button");
    vtkNew<vtkPolyDataReader> reader;
    reader->SetFileName(dialogs.savePath.toLocal8Bit().constData());
    reader->ReadAllFieldsOn();
    reader->Update();
    auto* mesh = reader->GetOutput();
    if (mesh->GetNumberOfPoints() != 2 || mesh->GetNumberOfVerts() != 2 || mesh->GetNumberOfPolys() != 0)
        return fail("landmarks must be vertices, not a surface");
    auto* names = vtkStringArray::SafeDownCast(mesh->GetPointData()->GetAbstractArray("PointSet"));
    double p[3];
    mesh->GetPoint(1, p);
    return (names && names->GetNumberOfValues() == 2 && names->GetValue(0) == "Manually add" &&
        names->GetValue(1) == "set two" && p[0] == -xyz[0] && p[1] == -xyz[1] && p[2] == xyz[2]) ||
        fail("VTK group/order or scene coordinates");
}

bool transforms(DataManager& data, const QTemporaryDir& dir) {
    auto& ui = data.getUi();
    ui.add_transform_btn->click();
    Eigen::Matrix4d m = Eigen::Matrix4d::Identity();
    m(0,3) = 0.123456789123;
    if (!data.addOmniTransform("fine", m) || data.getOmniTransforms().size() != 2 ||
        data.getOmniTransforms()[1]->getValueRef()(0,3) != m(0,3)) return fail("transform insert precision");
    m(2,3) = -0.987654321987;
    if (!data.setOmniTransform("fine", m)) return fail("transform update");
    QLineEdit editor;
    auto idx = ui.transform_tw->model()->index(1, 1);
    ui.transform_tw->itemDelegateForColumn(1)->setEditorData(&editor, idx);
    editor.setText(editor.text().replace("[1,", "[2,"));
    ui.transform_tw->itemDelegateForColumn(1)->setModelData(&editor, ui.transform_tw->model(), idx);
    m(0,0) = 2;
    int renamed = 0;
    QObject lifetime;
    QObject::connect(&data, &DataManager::signalDataNamesChanged, &lifetime, [&] { ++renamed; });
    ui.transform_tw->item(1,0)->setText("Manually add");
    if (ui.transform_tw->item(1,0)->text() != "fine" || renamed) return fail("duplicate transform name");
    ui.transform_tw->item(1,0)->setText("updated");
    ui.transform_tw->item(1,1)->setText("[nan 0 0 0; 0 1 0 0; 0 0 1 0; 0 0 0 1]");
    const auto path = dir.filePath("frame.json").toStdString();
    DataManager imported;
    if (renamed != 1 || !data.exportOmniTransform(path) || !imported.loadOmniTransform(path)) return fail("transform round trip");
    bool deleteObserved = false;
    QObject::connect(&data, &DataManager::signalDeleteOmniTransform, &lifetime, [&](OmniTransform* removed) {
        deleteObserved = removed->getName() == "updated" && data.getOmniTransforms().size() == 1 &&
                         ui.transform_tw->rowCount() == 1;
    });
    if (!data.deleteOmniTransform(1) || !deleteObserved) return fail("delete notification preceded removal");
    for (auto* frame : imported.getOmniTransforms())
        if (frame->getName() == "updated" && (frame->getValueRef().array() == m.array()).all()) return true;
    return fail("transform lost untouched digits");
}

bool volume(DataManager& data, const QTemporaryDir& dir) {
    auto& ui = data.getUi();
    const QByteArray head("# vtk DataFile Version 3.0\nbox\nASCII\nDATASET POLYDATA\nPOINTS 8 double\n"
                          "0 0 0  2 0 0  2 3 0  0 3 0  0 0 4  2 0 4  2 3 4  0 3 4\n");
    const QByteArray faces("4 0 3 2 1\n4 0 1 5 4\n4 1 2 6 5\n4 2 3 7 6\n4 3 0 4 7\n");
    for (bool closed : {false, true}) {
        QFile file(dir.filePath(closed ? "closed.vtk" : "open.vtk"));
        const auto bytes = head + (closed ? "POLYGONS 6 30\n" : "POLYGONS 5 25\n") + faces +
                           (closed ? "4 4 5 6 7\n" : "");
        if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size()) return fail("mesh fixture");
        file.close();
        if (!data.add3Dmodel(file.fileName().toStdString(), "IJK")) return fail("load mesh fixture");
        ui.mesh_tw->setCurrentCell(ui.mesh_tw->rowCount()-1, 0);
        ui.info_te->clear();
        ui.volume_btn->click();
        if (!ui.info_te->toPlainText().contains(closed ? "24 model units cubed" : "No volume reported"))
            return fail("closed box/open surface volume");
        if (data.getMeshes().back()->getPolydata()->GetNumberOfPolys() != (closed ? 6 : 5))
            return fail("volume modified source polygons");
    }
    return true;
}

bool nifti(DataManager& data, const QTemporaryDir& dir) {
    constexpr int dim = 25;
    QByteArray pixels(dim * dim * dim, '\0');
    for (int i = 0; i < pixels.size(); ++i) pixels[i] = char(i % 127);
    QFile input(dir.filePath("source.mha"));
    const QByteArray head("ObjectType = Image\nNDims = 3\nBinaryData = True\nElementSpacing = 1.25 2.5 3.5\n"
                          "Offset = 40 -90 160\nDimSize = 25 25 25\nElementType = MET_UCHAR\nElementDataFile = LOCAL\n");
    if (!input.open(QIODevice::WriteOnly) || input.write(head) != head.size() || input.write(pixels) != pixels.size())
        return fail("synthetic image fixture");
    input.close();
    data.getUi().orientation_cbb->setCurrentText("IJK");
    if (!data.addImage(input.fileName().toStdString())) return fail("load synthetic volume");
    for (const QString& name : {QString("image.nii"), QString("image.v2.nii.gz")}) {
        const QString path = dir.filePath(name);
        if (!data.exportImage(0, path.toStdString())) return fail("NIfTI export");
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly)) return fail("missing NIfTI file");
        if (name.endsWith(".gz") && file.read(2).toHex() != "1f8b") return fail("expected gzip bytes");
        file.close();
        vtkNew<vtkNIFTIImageReader> reader;
        reader->SetFileName(path.toLocal8Bit().constData());
        reader->Update();
        auto* image = reader->GetOutput();
        auto* frame = reader->GetQFormMatrix();
        if (!frame || frame->GetElement(0,3) != 40 || frame->GetElement(1,3) != -90 ||
            frame->GetElement(2,3) != 160) return fail("axis-aligned NIfTI fixture offset");
        if (image->GetNumberOfPoints() != pixels.size() || !image->GetScalarPointer() ||
            image->GetScalarType() != VTK_UNSIGNED_CHAR || image->GetSpacing()[0] != 1.25 ||
            image->GetSpacing()[1] != 2.5 || image->GetSpacing()[2] != 3.5 ||
            std::memcmp(image->GetScalarPointer(), pixels.constData(), pixels.size()) != 0) return fail("NIfTI readback");
    }
    return (!data.exportImage(0, dir.filePath("unrelated.gz").toStdString()) &&
            !data.exportImage(0, dir.filePath("missing/failed.nii.gz").toStdString())) || fail("invalid destination");
}

bool paint(DataManager& data) {
    auto& ui = data.getUi();
    if (!QMetaObject::invokeMethod(ui.image_tw, "itemDoubleClicked",
        Qt::DirectConnection, Q_ARG(QTableWidgetItem*, ui.image_tw->item(0,0)))) return fail("display fixture");
    auto* image = data.getImages().front();
    double sliceCenter[]{40 + 3*1.25, -90 + 6*2.5, 160 + 18*3.5};
    image->adjustActors(sliceCenter);
    ui.paint_btn->click();
    auto* overlay = data.getPaintOverlayActor(0);
    if (!overlay) return fail("paint overlay not created");
    auto* reslice = overlay->GetMapper()->GetInputAlgorithm()->GetInputAlgorithm();
    auto* mask = vtkImageData::SafeDownCast(reslice->GetInputDataObject(0,0));
    if (!mask || mask->GetNumberOfPoints() != 25*25*25) return fail("paint mask");
    auto actors = image->getActors();
    struct Hit { int view; double uv[3]; int voxel[3]; };
    const Hit hits[]{{0, {4*1.25,2*2.5,0}, {16,10,18}},
                     {2, {7*1.25,-6*3.5,0}, {5,6,6}},
                     {3, {-6*2.5,3.5,0}, {3,18,13}}};
    const double outside[]{10000, 10000, 0};
    if (data.paintSliceHit(0, nullptr, hits[0].uv) || data.paintSliceHit(0, actors[2], hits[0].uv) ||
        data.paintSliceHit(1, actors[1], hits[0].uv) || data.paintSliceHit(0, actors[0], outside))
        return fail("accepted non-image or out-of-bounds hit");
    QByteArray expected(25*25*25, '\0');
    for (const auto& hit : hits) {
        if (!data.paintSliceHit(hit.view, actors[hit.view], hit.uv)) return fail("rejected slice hit");
        for (int z=0; z<25; ++z) for (int y=0; y<25; ++y) for (int x=0; x<25; ++x) {
            const int dx=x-hit.voxel[0], dy=y-hit.voxel[1], dz=z-hit.voxel[2];
            if (dx*dx + dy*dy + dz*dz <= 25) expected[(z*25+y)*25+x] = 1;
        }
        if (std::memcmp(mask->GetScalarPointer(), expected.constData(), expected.size()) != 0)
            return fail("brush missed displayed slice or changed unrelated voxels");
    }
    ui.measure_btn->click();
    return (data.deleteImage(0) && !data.isPaintActive() && !ui.measure_btn->isChecked() &&
            !ui.paint_btn->isChecked()) || fail("displayed image removal left tools armed");
}
}

bool verifyDataActions() {
    QTemporaryDir dir;
    Dialogs dialogs;
    DataManager data;
    return dir.isValid() && palette(data) && landmarks(data, dialogs, dir) && transforms(data, dir) && volume(data, dir) &&
           nifti(data, dir) && paint(data) && (dialogs.unexpected == 0 || fail("unexpected modal dialog"));
}
