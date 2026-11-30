#include <vtkAutoInit.h>
VTK_MODULE_INIT(vtkRenderingOpenGL2)
VTK_MODULE_INIT(vtkInteractionStyle)
VTK_MODULE_INIT(vtkRenderingFreeType)
#include <qDebug>
#include <QApplication>
#include <QCoreApplication>
#include <QSurfaceFormat>
#include <QVTKOpenGLNativeWidget.h>
#include <QFont>
#include <QMap>
#include <QtGlobal>
#include <vtkNew.h>
#include <vtkOutputWindow.h>

#include "OmniNav.h"

// ---------------- message handler ----------------
void myMessageOutput(QtMsgType type, const QMessageLogContext &, const QString &msg)
{
    if (msg.contains("Unknown property nborder")) return;
    if (msg.contains("connectSlotsByName")) return;

    QByteArray localMsg = msg.toLocal8Bit();
    switch (type) {
    case QtDebugMsg:
        fprintf(stdout, "[Debug] %s\n", localMsg.constData());
        break;
    case QtInfoMsg:
        fprintf(stdout, "[Info] %s\n", localMsg.constData());
        break;
    case QtWarningMsg:
        fprintf(stderr, "[Warning] %s\n", localMsg.constData());
        break;
    case QtCriticalMsg:
        fprintf(stderr, "[Critical] %s\n", localMsg.constData());
        break;
    case QtFatalMsg:
        fprintf(stderr, "[Fatal] %s\n", localMsg.constData());
        abort();
    }
    fflush(stdout);
    fflush(stderr);
}

int main(int argc, char *argv[])
{
    // Keep VTK diagnostics on the console instead of opening a native window.
    vtkNew<vtkOutputWindow> vtkDiagnostics;
    vtkOutputWindow::SetInstance(vtkDiagnostics);
    vtkObject::GlobalWarningDisplayOn();

    // ================== ① OpenGL backend (must be first). ==================
    // QCoreApplication::setAttribute(Qt::AA_UseDesktopOpenGL);
    QCoreApplication::setAttribute(Qt::AA_EnableHighDpiScaling);
    QCoreApplication::setAttribute(Qt::AA_UseHighDpiPixmaps);

    QGuiApplication::setHighDpiScaleFactorRoundingPolicy(
        Qt::HighDpiScaleFactorRoundingPolicy::PassThrough
    );

    // ================== ② OpenGL SurfaceFormat (critical). ==================
    QSurfaceFormat fmt = QVTKOpenGLNativeWidget::defaultFormat();
    fmt.setProfile(QSurfaceFormat::CoreProfile);
    fmt.setVersion(3, 2);               // Most stable for VTK.
    fmt.setDepthBufferSize(24);
    fmt.setStencilBufferSize(8);
    fmt.setSamples(0);                  // Disable MSAA first to avoid pitfalls.
    QSurfaceFormat::setDefaultFormat(fmt);

    // ================== ③ QApplication ==================
    QApplication app(argc, argv);

    // ================== ④ Qt/VTK miscellaneous setup. ==================
    qInstallMessageHandler(myMessageOutput);
    app.setStyleSheet("QToolTip { color: black; background-color: #ffffff; border: 1px solid gray; image: none; }");

    qRegisterMetaType<QMap<QString, QString>>("QMap<QString,QString>");
    qRegisterMetaType<QMap<int, QString>>("QMap<int,QString>");

    QFont font = app.font();
    font.setPointSize(12);
    app.setFont(font);

    // ================== ⑤ Main window. ==================
    OmniNav on;
    on.showMaximized();
    on.update();
    on.repaint();

    return app.exec();
}

