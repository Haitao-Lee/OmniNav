#include "PurePerformanceAudit.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <vector>
#include <QApplication>
#include <QCryptographicHash>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMessageBox>
#include <QTemporaryDir>
#include <QTimer>
#include <vtkImageMapper3D.h>
#include <vtkImageFlip.h>
#include <vtkMarchingCubes.h>
#include <vtkNew.h>
#include <vtkPolyDataWriter.h>
#include <vtkRenderWindow.h>
#include <vtkSTLReader.h>
#include <vtkTransform.h>
#include <vtkTransformPolyDataFilter.h>
#include <vtkWeakPointer.h>
#include "DataManager.h"

namespace {
QByteArray hash(const char* data, int bytes) {
    return QCryptographicHash::hash(QByteArray::fromRawData(data, bytes),
                                    QCryptographicHash::Sha256).toHex();
}

QByteArray meshHash(vtkPolyData* data) {
    vtkNew<vtkPolyDataWriter> writer;
    writer->SetInputData(data);
    writer->SetFileTypeToBinary();
    writer->WriteToOutputStringOn();
    if (!writer->Write() || !writer->GetOutputStringLength()) return {};
    return hash(writer->GetOutputString(), static_cast<int>(writer->GetOutputStringLength()));
}

bool reconstruct(DataManager& manager, const char* method) {
    QTimer::singleShot(0, [] {
        if (auto* dialog = qobject_cast<QMessageBox*>(QApplication::activeModalWidget()))
            dialog->button(QMessageBox::Yes)->click();
    });
    return QMetaObject::invokeMethod(&manager, method, Q_ARG(bool, false));
}
}

bool verifyPurePerformance(DataManager& manager, const QTemporaryDir& fixtures,
                           vtkRenderWindow& volumeView) {
    QTemporaryDir scan;
    QDir d(scan.path());
    if (!scan.isValid() || !d.mkdir("nested.dcm")) return false;
    const QStringList patterns{"*.dcm", "*.DCM", "*.ima", "*.IMA"};
    for (const char* name : {"noise.txt", "a.DCM", "b.ima", "c.DcM", "d.imA"}) {
        QFile f(d.filePath(QString::fromLatin1(name)));
        if (!f.open(QIODevice::WriteOnly)) return false;
        f.close();
        if (manager.isDicomDirectory(d) != !d.entryInfoList(patterns, QDir::Files).isEmpty())
            return false;
        if (!f.remove()) return false;
        d.refresh();
    }
    Eigen::Matrix4d matrix;
    QJsonArray rows;
    for (int y = 0; y < 4; ++y) {
        QJsonArray row;
        for (int x = 0; x < 4; ++x) row.append(matrix(y,x) = 10.25*y - 2*x);
        rows.append(row);
    }
    const auto path = d.filePath("frame.json");
    QFile json(path);
    if (!manager.addOmniTransform("Fixture", matrix) || !manager.exportOmniTransform(path.toStdString()) ||
        !json.open(QIODevice::ReadOnly) || json.readAll() != QJsonDocument(QJsonObject{
            {"Transform", QJsonObject{{"Fixture", rows}}}}).toJson(QJsonDocument::Indented)) return false;
    QCryptographicHash icons(QCryptographicHash::Sha256);
    for (const char* name : {":/Manubar/cross_line.png", ":/Manubar/text.png",
            ":/Manubar/folder.png", ":/Manubar/save.png", ":/Manubar/setting.png",
            ":/Display/reset.png", ":/Display/90.png", ":/Display/zoom_in.png",
            ":/Display/full_screen.png"}) {
        QFile file(QString::fromLatin1(name));
        if (!file.open(QIODevice::ReadOnly) || !file.size() || !icons.addData(&file)) return false;
    }
    std::printf("icon_bytes_sha256=%s\n", icons.result().toHex().constData());
    const auto meshPath = fixtures.filePath("synthetic.stl").toStdString();
    if (!manager.add3Dmodel(meshPath, "RAS")) return false;
    const auto rasMeshHash = meshHash(manager.getMeshes().back()->getPolydata());
    {
        vtkNew<vtkSTLReader> input;
        input->SetFileName(meshPath.c_str());
        vtkNew<vtkTransform> rotation;
        rotation->RotateZ(180.0);
        vtkNew<vtkTransformPolyDataFilter> transform;
        transform->SetTransform(rotation);
        transform->SetInputConnection(input->GetOutputPort());
        transform->Update();
        vtkNew<vtkPolyData> snapshot;
        snapshot->DeepCopy(transform->GetOutput());
        if (rasMeshHash.isEmpty() || rasMeshHash != meshHash(snapshot)) return false;
    }
    std::printf("ras_mesh_sha256=%s\n", rasMeshHash.constData());
    {
        const auto path = fixtures.filePath("synthetic.mha").toStdString();
        Image raw(path, "IJK"), ras(path, "RAS");
        if (!raw.getImageData() || !ras.getImageData()) return false;
        vtkNew<vtkImageFlip> x, y;
        x->SetInputData(raw.getImageData());
        x->SetFilteredAxis(0);
        x->Update();
        y->SetInputData(x->GetOutput());
        y->SetFilteredAxis(1);
        y->Update();
        auto* ref = y->GetOutput();
        auto actual = ras.getImageData();
        auto* source = raw.getImageData().GetPointer();
        for (int d = 0; d < 3; ++d) {
            double origin = source->GetOrigin()[d];
            if (d != 2) origin = -(origin + (source->GetDimensions()[d]-1) * source->GetSpacing()[d]);
            if (actual->GetOrigin()[d] != origin) return false;
        }
        if (!std::equal(ref->GetExtent(), ref->GetExtent()+6, actual->GetExtent()) ||
            !std::equal(ref->GetSpacing(), ref->GetSpacing()+3, actual->GetSpacing()) ||
            ref->GetScalarType() != actual->GetScalarType() ||
            std::memcmp(ref->GetScalarPointer(), actual->GetScalarPointer(),
                        ref->GetNumberOfPoints() * ref->GetScalarSize()) != 0) return false;
        std::puts("ras_volume_geometry_and_voxels_exact=1");
    }
    if (!QMetaObject::invokeMethod(&manager, "onPaintToggled", Q_ARG(bool, true))) return false;
    auto* overlay = manager.getPaintOverlayActor(0);
    if (!overlay) return false;
    auto* reslice = overlay->GetMapper()->GetInputAlgorithm()->GetInputAlgorithm();
    auto* mask = vtkImageData::SafeDownCast(reslice->GetInputDataObject(0, 0));
    if (!mask) return false;
    vtkWeakPointer<vtkImageData> weakMask = mask;
    const int* dims = mask->GetDimensions();
    const int count = static_cast<int>(mask->GetNumberOfPoints());
    std::vector<char> reference(count, 0);
    std::vector<std::array<double, 3>> positions;
    const double* origin = mask->GetOrigin();
    const double* spacing = mask->GetSpacing();
    for (int i = 0; i < 1024; ++i) {
        std::array<double, 3> point;
        int center[3];
        for (int d = 0; d < 3; ++d) {
            const int index = (i * (d * 16 + 17)) % (dims[d] + 20) - 10;
            point[d] = origin[d] + (index + 0.25) * spacing[d];
            center[d] = static_cast<int>((point[d] - origin[d]) / spacing[d] + 0.5);
        }
        positions.push_back(point);
        // Independent voxel-by-voxel oracle, including clipped and out-of-volume strokes.
        for (int z = -5; z <= 5; ++z) for (int y = -5; y <= 5; ++y)
            for (int x = -5; x <= 5; ++x) {
                if (x*x + y*y + z*z > 25) continue;
                const int a = x + center[0], b = y + center[1], c = z + center[2];
                if (a >= 0 && a < dims[0] && b >= 0 && b < dims[1] && c >= 0 && c < dims[2])
                    reference[(c * dims[1] + b) * dims[0] + a] = 1;
            }
    }
    int notifications = 0;
    const auto connection = QObject::connect(&manager, &DataManager::signalUpdateSliceAppearance,
        &manager, [&](bool) { ++notifications; });
    QElapsedTimer clock;
    clock.start();
    for (auto& point : positions) manager.paintAtPosition(0, point.data());
    const auto first = clock.nsecsElapsed();
    const int initialSignals = notifications;
    std::array<qint64, 7> timings{};
    for (auto& ns : timings) {
        clock.start();
        for (auto& point : positions) manager.paintAtPosition(0, point.data());
        ns = clock.nsecsElapsed();
    }
    QObject::disconnect(connection);
    std::sort(timings.begin(), timings.end());
    auto* painted = static_cast<const char*>(mask->GetScalarPointer());
    if (!initialSignals || initialSignals != notifications ||
        std::memcmp(painted, reference.data(), reference.size()) != 0) return false;
    std::printf("brush_strokes=1024 first_ms=%.3f repeat_median_ms=%.3f signals=%d "
                "full_mask_bytes=%d full_mask_sha256=%s\n", first / 1e6, timings[3] / 1e6,
                notifications, count, hash(painted, count).constData());

    const auto expectedMesh = [](vtkImageData* input) {
        vtkNew<vtkMarchingCubes> mc;
        mc->SetInputData(input);
        mc->SetValue(0, 0.5);
        mc->ComputeNormalsOn();
        mc->Update();
        return meshHash(mc->GetOutput());
    };
    const auto paint = expectedMesh(mask);
    if (!reconstruct(manager, "onPaintToggled") || manager.getMeshes().size() != 2 ||
        paint.isEmpty() || paint != meshHash(manager.getMeshes().back()->getPolydata())) return false;
    std::printf("paint_mesh_sha256=%s paint_mask_released=%d\n", paint.constData(), !weakMask.GetPointer());
    if (weakMask.GetPointer()) return false;
    vtkNew<vtkImageThreshold> threshold;
    threshold->SetInputData(manager.getImages().front()->getImageData());
    threshold->ThresholdBetween(manager.getLower3DValue(), manager.getUpper3DValue());
    threshold->SetInValue(1);
    threshold->SetOutValue(0);
    threshold->SetOutputScalarTypeToUnsignedChar();
    threshold->Update();
    const auto expected = expectedMesh(threshold->GetOutput());
    if (!QMetaObject::invokeMethod(&manager, "onThresholdToggled", Q_ARG(bool, true)) ||
        !reconstruct(manager, "onThresholdToggled") || manager.getMeshes().size() != 3 ||
        expected.isEmpty() || expected != meshHash(manager.getMeshes().back()->getPolydata())) return false;
    std::printf("threshold_mesh_sha256=%s\n", expected.constData());
    threshold->SetInputData(nullptr);
    // The first render adds VTK array metadata. Compare like-for-like, keeping
    // the complete serialized data (including metadata) in both comparisons.
    volumeView.Render();
    const auto rendered = meshHash(manager.getMeshes().back()->getPolydata());
    vtkWeakPointer<vtkImageData> oldVolume = manager.getImages().front()->getImageData().GetPointer();
    manager.signalSlicePlanesToggled(true);
    manager.signalSlicePlanesToggled(false);
    if (!manager.addImage(fixtures.filePath("synthetic.mha").toStdString()) ||
        !manager.activateWorkspaceImage(1) || !manager.deleteImage(0)) return false;
    QApplication::processEvents();
    std::printf("deleted_volume_released=%d\n", !oldVolume.GetPointer());
    volumeView.Render();
    if (oldVolume.GetPointer() || rendered.isEmpty() ||
        meshHash(manager.getMeshes().back()->getPolydata()) != rendered) return false;
    // Recreate both pipelines for the remaining image after releasing the old one.
    manager.signalSlicePlanesToggled(true);
    manager.signalSlicePlanesToggled(false);
    if (!QMetaObject::invokeMethod(&manager, "onThresholdToggled", Q_ARG(bool, true)) ||
        !reconstruct(manager, "onThresholdToggled") || manager.getMeshes().size() != 4) return false;
    const auto rebuilt = meshHash(manager.getMeshes().back()->getPolydata());
    std::printf("rebuilt=%s\n", rebuilt.constData());
    return rebuilt == expected;
}
