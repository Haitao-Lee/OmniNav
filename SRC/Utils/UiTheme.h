#pragma once

#include <QString>

class QApplication;
class QColor;
class QComboBox;
class QLabel;
class QPushButton;
class QWidget;

namespace UiTheme {
enum class Role { Normal, Primary, Active, Pending, Danger, Icon };
enum class Link { Offline, Checking, Online };
enum class Family { Action, Toolbar, Palette, Viewport, InlineIcon, Cell, Form, Section };
struct Metrics { const char* name; int height, radius, icon; };
const Metrics& metrics(Family family);
void sizing(QWidget* widget, Family family);
void caption(QLabel* label);
void connection(QPushButton* button, Link state);
void install(QApplication& app);
void button(QPushButton* button, Role role = Role::Normal);
void glyph(QPushButton* button, const QString& resource);
const QString& rails();
void field(QWidget* widget);
void field(QWidget* widget, Family family);
void controls(QWidget* container);
void swatch(QPushButton* button, const QColor& color);
void visibility(QPushButton* button, bool visible);
void tracking(QComboBox* combo, bool visible);
const QString& fields();
const QString& bench();
}
