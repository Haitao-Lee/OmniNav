#include "UiTheme.h"
#include "Display.h"
#include <QSignalBlocker>
#include <QVTKOpenGLNativeWidget.h>
#include <vtkGenericOpenGLRenderWindow.h>
#include <vtkNew.h>

Display::Display(QWidget *parent)
    : QMainWindow(parent)
{
    ui.setupUi(this);
    ui.zoom_btn->setToolTip(tr("Maximize view"));
    ui.rotate90_btn->setToolTip(tr("Rotate view 90 degrees"));
    ui.resetCamera_btn->setToolTip(tr("Reset camera"));
    UiTheme::controls(ui.centralwidget);
    ui.horizontalLayout_6->setSpacing(5);
    ui.horizontalLayout_6->setStretch(3, 1);
    ui.horizontalLayout_6->setStretch(4, 0);

    if (ui.view) {
        vtkNew<vtkGenericOpenGLRenderWindow> renderWindow;
        ui.view->SetRenderWindow(renderWindow);

        ui.view->resize(ui.view->size());

        QSizePolicy sizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
        sizePolicy.setHorizontalStretch(1);
        sizePolicy.setVerticalStretch(1);
        sizePolicy.setHeightForWidth(ui.view->sizePolicy().hasHeightForWidth());
        
        ui.view->setSizePolicy(sizePolicy);
    }

    if (ui.scrollbar) {
        ui.scrollbar->setFixedHeight(UiTheme::metrics(UiTheme::Family::Viewport).height);
        ui.scrollbar->setStyleSheet(UiTheme::rails());
    }
}

Display::~Display()
{
}

void Display::setViewMaximized(bool maximized)
{
    QSignalBlocker block(ui.zoom_btn);
    ui.zoom_btn->setChecked(maximized);
    UiTheme::glyph(ui.zoom_btn, maximized ? ":/Display/zoom_in.png" : ":/Display/full_screen.png");
    const auto action = maximized ? tr("Restore four views") : tr("Maximize view");
    ui.zoom_btn->setToolTip(action);
    ui.zoom_btn->setAccessibleName(action);
}
