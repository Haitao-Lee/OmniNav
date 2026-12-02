#pragma once
class OmniNav;
class DataManager;
class QString;
class QScrollBar;
bool verifyTableAppearance(const QString& directory);
bool verifyViewerRailInput();
bool verifyViewerRail(QScrollBar& actual, const QString& directory);
bool verifyUiSurfaces(OmniNav& window, DataManager& data);
