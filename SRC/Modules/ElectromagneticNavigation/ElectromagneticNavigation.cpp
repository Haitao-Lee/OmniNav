#include "UiTheme.h"
#include "ElectromagneticNavigation.h"

ElectromagneticNavigation::ElectromagneticNavigation(QWidget* parent)
    : BaseModule(parent)
{
    ui.setupUi(this);
    init();
}

ElectromagneticNavigation::~ElectromagneticNavigation()
{
}

void ElectromagneticNavigation::init()
{
    UiTheme::controls(ui.centralwidget);
    bindInformationButtons(ui.about_btn, ui.acknowledgement_btn,
        tr("This page is reserved for electromagnetic navigation. "
           "This build has no electromagnetic tracker connection or acquisition controls."));
}
