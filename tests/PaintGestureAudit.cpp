#include "PaintGestureAudit.h"
#include "OmniNav.h"
#include <QApplication>
#include <QFile>
#include <QFocusEvent>
#include <QMouseEvent>
#include <QScopeGuard>
#include <QScrollBar>
#include <QTemporaryDir>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vtkCamera.h>
#include <vtkImageMapper3D.h>
#include <vtkMatrix4x4.h>
#include <vtkNew.h>
#include <vtkPolyDataMapper.h>
#include <vtkSphereSource.h>

namespace {
constexpr int X = 41, Y = 37, Z = 33;
bool issue(const char* what) { std::fprintf(stderr, "paint_gesture_failed=%s\n", what); return false; }

void mouse(QWidget& w, QEvent::Type type, QPointF local, Qt::MouseButton changed, Qt::MouseButtons held) {
    const QPoint origin = w.mapToGlobal(QPoint(0,0));
    QMouseEvent event(type, local, local + QPointF(w.mapTo(w.window(), QPoint(0,0))),
                      local + QPointF(origin), changed, held, Qt::NoModifier);
    QApplication::sendEvent(&w, &event);
}

// Project a known point through the actual camera. Qt uses top-left logical pixels.
QPointF screenPoint(OmniNav& window, int view, QWidget& widget, double x, double y, double z) {
    auto* ren = window.getRenderers()[view].GetPointer();
    ren->SetWorldPoint(x,y,z,1);
    ren->WorldToDisplay();
    const double* pt = ren->GetDisplayPoint();
    const int* size = window.getVtkRenderWindows()[view]->GetSize();
    return { (std::round(pt[0])+0.25)*widget.width()/size[0],
             (size[1]-1-std::round(pt[1])+0.25)*widget.height()/size[1] };
}

void camera(OmniNav& window, int view, double center, double scale) {
    auto* c = window.getRenderers()[view]->GetActiveCamera();
    c->SetFocalPoint(center,center,center);
    c->SetPosition(center,center,center+500);
    c->SetViewUp(0,1,0);
    c->ParallelProjectionOn();
    c->SetParallelScale(scale);
    c->SetClippingRange(1,1000);
    window.getVtkRenderWindows()[view]->Render();
}

void stamp(QByteArray& expected, int cx, int cy, int cz) {
    for (int z=0; z<Z; ++z) for (int y=0; y<Y; ++y) for (int x=0; x<X; ++x) {
        const int dx=x-cx, dy=y-cy, dz=z-cz;
        if (dx*dx+dy*dy+dz*dz <= 25) expected[(z*Y+y)*X+x] = 1;
    }
}

bool measureMiss(OmniNav& window, DataManager& data, QWidget& widget) {
    auto* renderer = window.getRenderers()[1].GetPointer();
    // Isolate the pick target spatially from any existing anatomy or overlays.
    constexpr double c = 10000;
    vtkNew<vtkSphereSource> sphere;
    sphere->SetCenter(c,c,c);
    sphere->SetRadius(2);
    vtkNew<vtkPolyDataMapper> mapper;
    mapper->SetInputConnection(sphere->GetOutputPort());
    vtkNew<vtkActor> target;
    target->SetMapper(mapper);
    renderer->AddActor(target);
    auto& ui = data.getUi();
    ui.measure_btn->setChecked(true);
    const auto cleanup = qScopeGuard([&] { ui.measure_btn->setChecked(false); renderer->RemoveActor(target); });
    camera(window,1,c,14);
    auto right = [&](double dx, double dy) {
        const auto p = screenPoint(window,1,widget,c+dx,c+dy,c);
        mouse(widget,QEvent::MouseButtonPress,p,Qt::RightButton,Qt::RightButton);
        mouse(widget,QEvent::MouseButtonRelease,p,Qt::RightButton,Qt::NoButton);
    };
    ui.info_te->clear();
    right(7,8);
    if (!ui.info_te->toPlainText().isEmpty()) return issue("background measurement accepted");
    right(0,0);
    const auto first = ui.info_te->toPlainText();
    if (!first.contains("Point A:") || first.contains("Distance:")) return issue("positive 3D pick");
    right(7,8);
    if (ui.info_te->toPlainText()!=first) return issue("3D miss advanced pair");
    right(0,0);
    return ui.info_te->toPlainText().contains("Distance:") || issue("second valid 3D pick");
}
}

bool verifyPaintGestures(OmniNav& window) {
    auto data = window.getModule<DataManager>();
    if (!data || data->isPaintActive()) return issue("requires idle DataManager-only test window");
    QTemporaryDir dir;
    QFile fixture(dir.filePath("input.mha"));
    const QByteArray header("ObjectType = Image\nNDims = 3\nBinaryData = True\nOffset = -35 120 -70\n"
                            "ElementSpacing = 1.25 2 2.5\nDimSize = 41 37 33\nElementType = MET_UCHAR\nElementDataFile = LOCAL\n");
    const QByteArray voxels(X*Y*Z, char(100));
    if (!dir.isValid() || !fixture.open(QIODevice::WriteOnly) || fixture.write(header)!=header.size() ||
        fixture.write(voxels)!=voxels.size()) return issue("fixture write");
    fixture.close();
    auto& ui = data->getUi();
    ui.orientation_cbb->setCurrentText("IJK");
    if (!data->addImage(fixture.fileName().toStdString())) return issue("fixture import");
    const int row = ui.image_tw->rowCount()-1;
    const auto cleanup = qScopeGuard([&] { data->deleteImage(row); });
    if (!QMetaObject::invokeMethod(ui.image_tw,"itemDoubleClicked",Qt::DirectConnection,
            Q_ARG(QTableWidgetItem*,ui.image_tw->item(row,0)))) return issue("display fixture");
    QWidget* boxes[]{window.getUi().view_box0,window.getUi().view_box1,window.getUi().view_box2,window.getUi().view_box3};
    QWidget* views[4]{};
    for (int i=0; i<4; ++i) {
        auto* w = boxes[i]->findChild<QVTKOpenGLNativeWidget*>();
        if (!w || !w->isVisible() || !w->isValid() || w->width()<100 || w->height()<100) return issue("need four rendered views");
        views[i]=w;
    }
    // Scroll all three real controls away from the middle. Expected voxel indices below
    // come directly from the fixture and the axial/coronal/sagittal conventions.
    const int slices[]{23,0,7,3};
    for (int i : {0,2,3}) {
        auto* bar = boxes[i]->findChild<QScrollBar*>();
        if (!bar) return issue("missing slice control");
        bar->setValue(slices[i]);
        camera(window,i,0,50);
    }
    ui.paint_btn->click();
    auto* overlay = data->getPaintOverlayActor(0);
    if (!overlay || !data->isPaintActive()) return issue("paint activation");
    auto* reslice = overlay->GetMapper()->GetInputAlgorithm()->GetInputAlgorithm();
    auto* mask = vtkImageData::SafeDownCast(reslice->GetInputDataObject(0,0));
    if (!mask || !mask->GetScalarPointer() || mask->GetNumberOfPoints()!=X*Y*Z) return issue("missing mask");
    QByteArray expected(X*Y*Z, '\0');
    auto matches = [&](const char* message) {
        return !std::memcmp(expected.constData(),mask->GetScalarPointer(),expected.size()) || issue(message);
    };
    auto send = [&](int view,QEvent::Type type,double u,double v, Qt::MouseButton changed,Qt::MouseButtons held) {
        mouse(*views[view], type, screenPoint(window,view,*views[view],u,v,0), changed, held);
    };
    auto down = [&](int i,double u,double v){send(i,QEvent::MouseButtonPress,u,v,Qt::LeftButton,Qt::LeftButton);};
    auto drag = [&](int i,double u,double v){send(i,QEvent::MouseMove,u,v,Qt::NoButton,Qt::LeftButton);};
    auto up = [&](int i,double u,double v){send(i,QEvent::MouseButtonRelease,u,v,Qt::LeftButton,Qt::NoButton);};
    send(0,QEvent::MouseMove,0,0,Qt::NoButton,Qt::NoButton);
    drag(0,0,0); // Arriving with Left already held isn't a press on this image.
    send(0,QEvent::MouseButtonPress,0,0,Qt::RightButton,Qt::RightButton);
    send(0,QEvent::MouseButtonRelease,0,0,Qt::RightButton,Qt::NoButton);
    vtkNew<vtkSphereSource> decoy;
    decoy->SetCenter(0,46,2); decoy->SetRadius(2);
    vtkNew<vtkPolyDataMapper> decoyMapper;
    decoyMapper->SetInputConnection(decoy->GetOutputPort());
    vtkNew<vtkActor> decoyActor;
    decoyActor->SetMapper(decoyMapper);
    window.getRenderers()[0]->AddActor(decoyActor);
    const auto removeDecoy = qScopeGuard([&] { window.getRenderers()[0]->RemoveActor(decoyActor); });
    down(0,0,46); drag(0,0,0); up(0,0,0);
    if (!matches("hover or background press armed a brush")) return false;
    const auto actors = data->getImages()[row]->getActors();
    actors[0]->VisibilityOff(); down(0,0,0); up(0,0,0); actors[0]->VisibilityOn();
    if (!matches("hidden image accepted a hit")) return false;
    down(0,5,4); stamp(expected,24,16,23);
    if (!matches("axial press did not use scrolled slice")) return false;
    drag(0,-10,4); stamp(expected,12,16,23);
    if (!matches("held drag")) return false;
    up(0,-10,4); drag(0,0,-12);
    if (!matches("release did not disarm")) return false;
    down(2,8.75,-15); stamp(expected,13,7,10);
    if (!matches("coronal sign, spacing or scroll")) return false;
    QFocusEvent lose(QEvent::FocusOut,Qt::OtherFocusReason);
    QApplication::sendEvent(views[2], &lose);
    drag(2,-10,10); up(2,-10,10);
    if (!matches("focus loss did not disarm")) return false;
    down(3,-12,2.5); stamp(expected,3,24,17);
    if (!matches("sagittal sign, spacing or scroll")) return false;
    mouse(*ui.info_te,QEvent::MouseButtonRelease,{1,1},Qt::LeftButton,Qt::NoButton);
    drag(3,8,-10); up(3,8,-10);
    if (!matches("release on another widget left stroke armed")) return false;
    down(0,5,4); drag(0,0,46); drag(0,0,-12); up(0,0,-12);
    if (!matches("drag off image resumed without a fresh press")) return false;
    down(0,5,4);
    QEvent ungrab(QEvent::UngrabMouse);
    QApplication::sendEvent(views[0], &ungrab);
    drag(0,0,-12); up(0,0,-12);
    if (!matches("grab loss left stroke armed")) return false;
    down(0,5,4);
    send(0,QEvent::MouseMove,0,-12,Qt::NoButton,Qt::NoButton);
    drag(0,0,-12); up(0,0,-12);
    if (!matches("missing release followed by buttonless move left stroke armed")) return false;

    // An oblique, translated test slice defeats implementations hard-coded to the three axes.
    auto* axes = data->getImages()[row]->getReslices()[0]->GetResliceAxes();
    axes->SetElement(0,0,0.6); axes->SetElement(2,0,0.8);
    axes->SetElement(0,2,0.8); axes->SetElement(2,2,-0.6);
    axes->SetElement(0,3,axes->GetElement(0,3)+2*1.25);
    axes->SetElement(2,3,axes->GetElement(2,3)+2.5);
    window.getVtkRenderWindows()[0]->Render();
    down(0,12.5,6); up(0,12.5,6);
    stamp(expected,28,15,28);
    if (!matches("full oblique matrix and translation")) return false;
    return measureMiss(window,*data,*views[1]);
}
