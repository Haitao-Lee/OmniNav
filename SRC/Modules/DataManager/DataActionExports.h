#pragma once

#include <QString>
#include <QPair>
#include <initializer_list>
#include <vector>

class Landmark;
class QWidget;

namespace DataActionExports {
QString choosePath(QWidget* parent, const QString& title, const QString& suggestion,
                   std::initializer_list<QPair<QString, QString>> formats);
bool writeLandmarkVertices(const QString& path, const std::vector<Landmark*>& landmarks);
}
