#include "UiTheme.h"
#include "BaseModule.h"
#include <QMessageBox>
#include <QCloseEvent>
#include <QJsonDocument>
#include <QJsonArray>
#include <QJsonObject>
#include <QDebug>
#include <QFile>
#include <QCoreApplication>

BaseModule::BaseModule(QWidget* parent)
    : QMainWindow(parent)
{
    ui.setupUi(this);
    loadConfig();
    init();
    createActions();
}

BaseModule::~BaseModule()
{
}

void BaseModule::loadConfig()
{
    QString path = QCoreApplication::applicationDirPath() + "/BaseModule_config.json";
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

void BaseModule::init()
{  
    initSplitters();  
    initButton();        
}

void BaseModule::initSplitters()
{
}

void BaseModule::createActions()
{
    bindInformationButtons(ui.about_btn, ui.acknowledgement_btn,
        tr("OmniNav is a research workstation for viewing CT images and 3D models, "
           "placing landmarks, and working with navigation tools."));
}

void BaseModule::bindInformationButtons(QPushButton* about, QPushButton* credits,
                                        const QString& introduction)
{
    auto* panel = about->parentWidget();
    auto* detail = new QLabel(panel);
    detail->setObjectName("moduleInformation");
    detail->setTextFormat(Qt::PlainText);
    detail->setAlignment(Qt::AlignLeft | Qt::AlignTop);
    detail->setWordWrap(true);
    detail->setMargin(8);
    detail->setTextInteractionFlags(Qt::TextSelectableByMouse);
    panel->layout()->addWidget(detail);
    detail->hide();
    const auto bind = [detail](QPushButton* button, const QString& text) {
        connect(button, &QPushButton::clicked, detail, [detail, text] {
            if (!detail->isHidden() && detail->text() == text) detail->hide();
            else { detail->setText(text); detail->show(); }
        });
    };
    bind(about, introduction);
    bind(credits, tr("OmniNav uses Qt for the interface, VTK for visualization, ITK and "
        "GDCM for medical-image input, and Eigen for matrix calculations. "
        "The optical tracking interface uses Northern Digital software."));
}

void BaseModule::initButton()
{
    UiTheme::controls(ui.centralwidget);
}

void BaseModule::closeEvent(QCloseEvent* event)
{
    QMessageBox::StandardButton reply = QMessageBox::question(
        this,
        tr("Confirm Exit"),
        tr("Are you sure you want to exit this module?"),
        QMessageBox::Yes | QMessageBox::No,
        QMessageBox::No);

    if (reply == QMessageBox::Yes) {
        event->accept();
    } else {
        event->ignore();
    }
}
