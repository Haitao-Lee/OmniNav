#include "DataActionExports.h"
#include "Landmark.h"
#include <QFileDialog>
#include <QHash>
#include <QSaveFile>
#include <vtkCellArray.h>
#include <vtkNew.h>
#include <vtkPointData.h>
#include <vtkPoints.h>
#include <vtkPolyDataWriter.h>
#include <vtkStringArray.h>

QString DataActionExports::choosePath(QWidget* parent, const QString& title, const QString& suggestion,
                                      std::initializer_list<QPair<QString, QString>> formats)
{
    QFileDialog dialog(parent, title);
    QStringList filters;
    QHash<QString, QString> suffix;
    for (const auto& format : formats) {
        filters << format.first;
        suffix.insert(format.first, format.second);
    }
    dialog.setAcceptMode(QFileDialog::AcceptSave);
    dialog.setFileMode(QFileDialog::AnyFile);
    dialog.setNameFilters(filters);
    dialog.setDefaultSuffix(suffix.value(filters.value(0)));
    dialog.selectFile(suggestion);
    QObject::connect(&dialog, &QFileDialog::filterSelected, &dialog, [&dialog, suffix](const QString& selected) {
        dialog.setDefaultSuffix(suffix.value(selected));
    });
    return dialog.exec() == QDialog::Accepted ? dialog.selectedFiles().value(0) : QString();
}

bool DataActionExports::writeLandmarkVertices(const QString& path, const std::vector<Landmark*>& landmarks)
{
    if (landmarks.empty()) return false;
    vtkNew<vtkPoints> points;
    points->SetDataTypeToDouble();
    vtkNew<vtkCellArray> vertices;
    vtkNew<vtkStringArray> names;
    names->SetName("PointSet");
    for (const Landmark* landmark : landmarks) {
        const auto id = points->InsertNextPoint(landmark->getCoordinates());
        vertices->InsertNextCell(1, &id);
        names->InsertNextValue(landmark->getPointset());
    }
    vtkNew<vtkPolyData> data;
    data->SetPoints(points);
    data->SetVerts(vertices);
    data->GetPointData()->AddArray(names);
    vtkNew<vtkPolyDataWriter> writer;
    writer->SetInputData(data);
    writer->SetFileTypeToBinary();
    writer->WriteToOutputStringOn();
    if (!writer->Write() || !writer->GetOutputString() || writer->GetOutputStringLength() <= 0) return false;
    QSaveFile out(path);
    const auto bytes = writer->GetOutputStringLength();
    return out.open(QIODevice::WriteOnly) && out.write(writer->GetOutputString(), bytes) == bytes && out.commit();
}
