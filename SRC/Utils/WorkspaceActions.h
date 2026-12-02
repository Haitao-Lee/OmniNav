#pragma once

#include <QJsonObject>
#include <QString>
#include <vector>
#include <vtkImageData.h>
#include <vtkPolyData.h>
#include <vtkSmartPointer.h>

namespace WorkspaceActions {
// Geometry is in the application's already-normalized coordinate system.
// Source labels are provenance, never paths to open during restoration.
struct Scene {
    QJsonObject manifest;
    std::vector<vtkSmartPointer<vtkImageData>> images;
    std::vector<vtkSmartPointer<vtkPolyData>> meshes;
};

bool save(const QString& path, const Scene& scene, QString& error);
bool read(const QString& path, Scene& result, QString& error);
}
