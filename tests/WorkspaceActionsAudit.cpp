#include "WorkspaceActionsAudit.h"
#include "WorkspaceActions.h"
#include "OmniNav.h"
#include <QApplication>
#include <QCryptographicHash>
#include <QElapsedTimer>
#include <QDialog>
#include <QFile>
#include <QFileDialog>
#include <QJsonDocument>
#include <QJsonArray>
#include <QScrollBar>
#include <QSpinBox>
#include <QTemporaryDir>
#include <QTimer>
#include <QtEndian>
#include <vtkCellArray.h>
#include <vtkPointData.h>
#include <vtkFloatArray.h>
#include <vtkNew.h>
#include <vtkIdList.h>
#include <vtkPoints.h>
#include <vtkSphereSource.h>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace {
bool issue(const char* reason, const QString& error={}) {
    std::fprintf(stderr,"workspace audit: %s: %s\n",reason,qPrintable(error)); return false;
}
QByteArray contents(const QString& path) {
    QFile f(path); if(!f.open(QIODevice::ReadOnly)) return {}; return f.readAll();
}
bool writeBytes(const QString& path,const QByteArray& bytes) {
    QFile f(path); return f.open(QIODevice::WriteOnly) && f.write(bytes)==bytes.size() && f.flush();
}
QScrollBar* opacity(OmniNav& w) { return w.getUi().view_box1->findChild<QScrollBar*>("scrollbar"); }
vtkPiecewiseFunction* curve(DataManager& d, int row) {
    auto actors=d.getImages()[row]->getActors();
    return vtkVolume::SafeDownCast(actors[1])->GetProperty()->GetScalarOpacity();
}
bool settings(OmniNav& w, int expect, int value, bool accept) {
    bool seen=false;
    QTimer::singleShot(0,&w,[&] {
        auto* dialog=qobject_cast<QDialog*>(QApplication::activeModalWidget());
        if(!dialog) return;
        auto* spin=dialog->findChild<QSpinBox*>("workspaceOpacity");
        seen=dialog->objectName()=="workspaceDisplaySettings" && spin && spin->value()==expect;
        if(spin) spin->setValue(value);
        if(accept) dialog->accept(); else dialog->reject();
    });
    w.getUi().setting_btn->click();
    return seen && opacity(w)->value()==(accept ? value : expect);
}
}

bool verifyWorkspaceActions(OmniNav& source,const QTemporaryDir& scratch)
{
    // This function constructs additional windows; do not trust the caller's config alone.
    const auto config=contents(QCoreApplication::applicationDirPath()+"/OmniNav_config.json");
    if(QJsonDocument::fromJson(config).object()["modules"].toArray()!=QJsonArray{"DataManager"} || !scratch.isValid())
        return issue("requires isolated DataManager-only configuration");
    auto dm=source.getModule<DataManager>(); auto* rail=opacity(source);
    if(!dm || !dm->getImages().empty() || !rail || rail->isEnabled()) return issue("expected fresh empty scene");
    bool sawSave=false;
    QTimer::singleShot(0,&source,[&] {
        auto* dlg=qobject_cast<QFileDialog*>(QApplication::activeModalWidget());
        if(!dlg) return; sawSave=dlg->defaultSuffix()=="omnw"; dlg->reject();
    });
    source.getUi().save_btn->click();
    if(!sawSave) return issue("toolbar Save does not open the workspace chooser");

    // Exercise both the small manifest and the large-block digest path.
    vtkNew<vtkImageData> image; image->SetExtent(2,65,-1,62,4,19);
    image->SetSpacing(.625,1.375,2.25); image->SetOrigin(-51.125,7.25,33.875);
    image->AllocateScalars(VTK_SHORT,1);
    auto* vox=static_cast<short*>(image->GetScalarPointer());
    for(vtkIdType i=0;i<image->GetNumberOfPoints();++i) vox[i]=short((i*23)%4096-719);
    if(!dm->addWorkspaceImage(image,"Synthetic A","032Y","missing-DICOM-folder","RAS") ||
       !dm->addWorkspaceImage(image,"Synthetic B","unknown","missing-image.mha","IJK") ||
       !dm->activateWorkspaceImage(0) || !rail->isEnabled()) return issue("embedded image registration");

    auto* base=curve(*dm,0); const double x=dm->getUpper3DValue(); const double y=base->GetValue(x);
    rail->setValue(0); if(curve(*dm,0)->GetValue(x)!=0 || base->GetValue(x)!=y) return issue("zero opacity mutated baseline");
    rail->setValue(75);
    if(!settings(source,75,29,false) || !settings(source,75,37,true) ||
        std::abs(curve(*dm,0)->GetValue(x)-.37*y)>1e-12) return issue("settings/rail synchronization");
    if(!dm->activateWorkspaceImage(1) || curve(*dm,0)!=base || !dm->activateWorkspaceImage(0)) return issue("image switch left a stale opacity curve");
    auto& panel=dm->getUi();
    panel.upper3Dbox->setValue(panel.upper3Dbox->value()-1);
    const double x2=dm->getUpper3DValue();
    if(std::abs(curve(*dm,0)->GetValue(x2)-.37*base->GetValue(x2))>1e-12) return issue("opacity drift on window change");

    vtkNew<vtkPolyData> mesh; vtkNew<vtkPoints> vertices; vertices->SetDataTypeToDouble();
    vertices->InsertNextPoint(1.234567890123,-2.,3.); vertices->InsertNextPoint(0.,5.,7.); vertices->InsertNextPoint(1.,2.,8.);
    vtkNew<vtkCellArray> triangles; vtkIdType tri[]={0,2,1}; triangles->InsertNextCell(3,tri);
    mesh->SetPoints(vertices); mesh->SetPolys(triangles);
    vtkNew<vtkFloatArray> values; values->SetName("synthetic"); values->InsertNextValue(.125f);
    values->InsertNextValue(.375f); values->InsertNextValue(.75f); mesh->GetPointData()->SetScalars(values);
    double color[]={.125,.5,.75}, world[]={-0.1234567890123,27.987654321,8.12345678};
    if(!dm->addWorkspaceMesh(mesh,"Reconstruction","","RAS",color,.42,false) ||
       !dm->addWorkspaceLandmark(world,"Group","RAS",color,.63,false,3.5)) return issue("in-memory fixture registration");
    vtkNew<vtkMatrix4x4> placement; placement->SetElement(0,3,9.875);
    dm->getMeshes()[0]->getActor()->SetUserMatrix(placement);
    source.getUi().layout_cbb->setCurrentIndex(1);
    source.getUi().cross_line_btn->click();
    panel.image_tw->selectRow(1);
    panel.image_tw->item(1,0)->setCheckState(Qt::Unchecked);
    panel.volume_cbox->setChecked(false);
    source.getUi().view_box0->findChild<QScrollBar*>("scrollbar")->setValue(2);
    auto* camera=source.getRenderers()[1]->GetActiveCamera();
    camera->SetPosition(10.25,24.5,-301.2); camera->SetFocalPoint(1.5,2.75,4.); camera->SetViewUp(0.,1.,0.);
    QString error; const auto file=scratch.filePath("roundtrip.omnw");
    if(!source.saveWorkspace(file,error)) return issue("save",error);
    const auto good=contents(file); if(good.size()<100) return issue("empty output");
    const int manifest = good.indexOf('\n') + 1;
    if (!manifest || manifest > good.size()-40) return issue("missing manifest header");
    const auto length = qFromLittleEndian<quint64>(good.constData()+manifest);
    if (length > static_cast<quint64>(good.size()-manifest-80)) return issue("bad manifest length");
    const int volume = manifest + 40 + static_cast<int>(length);
    const int payload = volume + 40;
    const int size = static_cast<int>(image->GetNumberOfPoints()*sizeof(short));
    if (good.size()-payload < size ||
        good.mid(volume+8,32) != QCryptographicHash::hash(good.mid(payload,size),QCryptographicHash::Sha256))
        return issue("volume checksum differs from original Qt implementation");
    // A partially updated producer must not publish an incomplete scene or silently
    // reconstruct its missing reslice geometry. Report the field, not patient metadata.
    {
        WorkspaceActions::Scene incomplete;
        if(!WorkspaceActions::read(file,incomplete,error)) return issue("read saved manifest",error);
        auto images=incomplete.manifest["images"].toArray();
        auto first=images[0].toObject();
        first.remove("axes"); images[0]=first; incomplete.manifest["images"]=images;
        if(WorkspaceActions::save(file,incomplete,error) || !error.contains("images[0].axes") ||
           contents(file)!=good) return issue("incomplete manifest was not rejected safely",error);
    }
    if(source.openWorkspace(file,error) || dm->getMeshes().size()!=1 || dm->getImages().size()!=2) return issue("nonempty scene overwritten");
    auto original=dm->getMeshes()[0]->getPolydata(); dm->getMeshes()[0]->setPolydata(nullptr);
    bool invalid=source.saveWorkspace(file,error); dm->getMeshes()[0]->setPolydata(original);
    if(invalid || contents(file)!=good) return issue("failed save replaced existing file");

    OmniNav dest; auto restored=dest.getModule<DataManager>(); auto* destRail=opacity(dest);
    const auto damaged=scratch.filePath("corrupt.omnw"); auto corrupted=good;
    corrupted[corrupted.size()-1]=char(corrupted.at(corrupted.size()-1)^0x01);
    auto changedVoxel=good;
    changedVoxel[payload+size-1]=char(changedVoxel.at(payload+size-1)^1);
    for(const auto& data : {good.left(good.size()-10),corrupted,changedVoxel,good+QByteArray("trailing")}) {
        if(!writeBytes(damaged,data) || dest.openWorkspace(damaged,error) || !restored->getImages().empty() ||
            !restored->getMeshes().empty() || !restored->getLandmarks().empty()) return issue("corrupt file mutated destination");
    }
    if(dest.openWorkspace(scratch.filePath("absent.omnw"),error)) return issue("missing file accepted");
    if(!dest.openWorkspace(file,error)) return issue("valid workspace refused",error);
    if(restored->getImages().size()!=2 || restored->getMeshes().size()!=1 || restored->getLandmarks().size()!=1 ||
       restored->getCurrentVisualImageIndex()!=0 || restored->getCurrentImageIndex()!=1 || !destRail || destRail->value()!=37 ||
       dest.getCrossLineSign()!=source.getCrossLineSign() || dest.getUi().layout_cbb->currentIndex()!=1) return issue("selection or display state");
    auto* im=restored->getImages()[0]; auto id=im->getImageData();
    if(im->getAge()!="032Y" || im->getName()!="Synthetic A" || im->getOrientation()!="RAS" || im->getPath()!="missing-DICOM-folder" ||
        std::memcmp(id->GetExtent(),image->GetExtent(),6*sizeof(int)) || std::memcmp(id->GetOrigin(),image->GetOrigin(),3*sizeof(double)) ||
        std::memcmp(id->GetSpacing(),image->GetSpacing(),3*sizeof(double)) || id->GetScalarType()!=VTK_SHORT ||
        std::memcmp(id->GetScalarPointer(),vox,image->GetNumberOfPoints()*sizeof(short))) return issue("voxel data or geometry changed");
    auto* model=restored->getMeshes()[0]; auto poly=model->getPolydata(); auto* lm=restored->getLandmarks()[0];
    if(!model->getPath().empty() || model->getName()!="Reconstruction" || model->getOpacity()!=.42 || model->getVisible() ||
       model->getOrientation()!="RAS" || model->getActor()->GetMatrix()->GetElement(0,3)!=9.875 ||
       poly->GetNumberOfPoints()!=3 || poly->GetNumberOfPolys()!=1 || poly->GetPoint(0)[0]!=vertices->GetPoint(0)[0] ||
       !poly->GetPointData()->GetScalars() || poly->GetPointData()->GetScalars()->GetTuple1(2)!=.75 ||
       lm->getVisible() || lm->getOpacity()!=.63 || lm->getRadius()!=3.5 || lm->getPointset()!="Group" ||
       lm->getOrientation()!="RAS" || std::memcmp(lm->getCoordinates(),world,sizeof(world)) ||
       std::memcmp(lm->getColor(),color,sizeof(color))) return issue("model or landmark round-trip");
    if (restored->getUi().image_tw->item(1,0)->checkState()!=Qt::Unchecked || restored->getUi().volume_cbox->isChecked() ||
        im->getActors()[1]->GetVisibility() || dest.getUi().view_box0->findChild<QScrollBar*>("scrollbar")->value()!=2 ||
        std::memcmp(dest.getRenderers()[1]->GetActiveCamera()->GetPosition(),camera->GetPosition(),3*sizeof(double)))
        return issue("actor visibility, slice or camera not restored");
    vtkNew<vtkIdList> ids; poly->GetCellPoints(0,ids);
    if(ids->GetNumberOfIds()!=3 || ids->GetId(1)!=2 || ids->GetId(2)!=1) return issue("mesh topology changed");
    destRail->setValue(100); if(!restored->deleteImage(0) || destRail->isEnabled()) return issue("active volume deletion");
    OmniNav guarded;
    if(!QMetaObject::invokeMethod(&guarded,"noteWorkspaceDeviceUse") || guarded.openWorkspace(file,error) ||
        !guarded.getModule<DataManager>()->getImages().empty()) return issue("device use did not block restore");
    std::printf("workspace_roundtrip=1 workspace_atomic_save=1 workspace_device_guard=1 workspace_opacity_sync=1\n"); return true;
}

// Opt-in: a large synthetic fixture for comparing Release builds on the same host.
// Keep file hashing and the full byte comparison outside the measured intervals.
bool benchmarkWorkspaceIO(OmniNav& source, const QTemporaryDir& scratch) {
    auto dm = source.getModule<DataManager>();
    if (!dm || !scratch.isValid()) return false;
    vtkNew<vtkImageData> image;
    image->SetDimensions(512, 512, 192);
    image->SetSpacing(.75, .75, 1.5);
    image->AllocateScalars(VTK_SHORT, 1);
    auto* voxels = static_cast<short*>(image->GetScalarPointer());
    for (vtkIdType i = 0; i < image->GetNumberOfPoints(); ++i)
        voxels[i] = static_cast<short>(i % 3072 - 1024);
    vtkNew<vtkSphereSource> sphere;
    sphere->SetThetaResolution(600);
    sphere->SetPhiResolution(400);
    sphere->Update();
    double color[] = {.25, .5, .75};
    if (!dm->addWorkspaceImage(image, "Synthetic", "", "", "IJK") ||
        !dm->addWorkspaceMesh(sphere->GetOutput(), "Surface", "", "IJK", color, .75, true))
        return issue("benchmark fixture");
    const auto path = scratch.filePath("large.omnw");
    QString error;
    QElapsedTimer timer;
    timer.start();
    if (!source.saveWorkspace(path, error)) return issue("benchmark save", error);
    const auto saveMs = timer.elapsed();
    WorkspaceActions::Scene restored;
    timer.restart();
    if (!WorkspaceActions::read(path, restored, error)) return issue("benchmark read", error);
    const auto readMs = timer.elapsed();
    if (restored.images.size() != 1 || restored.meshes.size() != 1 ||
        restored.images[0]->GetNumberOfPoints() != image->GetNumberOfPoints() ||
        restored.images[0]->GetScalarType() != VTK_SHORT ||
        std::memcmp(voxels, restored.images[0]->GetScalarPointer(), image->GetNumberOfPoints()*sizeof(short)) ||
        restored.meshes[0]->GetNumberOfCells() != sphere->GetOutput()->GetNumberOfCells())
        return issue("benchmark round trip");
    QFile file(path);
    QCryptographicHash digest(QCryptographicHash::Sha256);
    if (!file.open(QIODevice::ReadOnly) || !digest.addData(&file)) return false;
    std::printf("workspace_save_ms=%lld read_ms=%lld bytes=%lld sha256=%s\n",
                saveMs, readMs, file.size(), digest.result().toHex().constData());
    return true;
}
