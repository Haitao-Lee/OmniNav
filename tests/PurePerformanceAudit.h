#pragma once

class DataManager;
class QTemporaryDir;
class vtkRenderWindow;

bool verifyPurePerformance(DataManager& manager, const QTemporaryDir& fixtures,
                           vtkRenderWindow& volumeView);
