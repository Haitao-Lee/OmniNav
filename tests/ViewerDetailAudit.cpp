#include "UiSurfaceAudit.h"
#include "DataManager.h"
#include "UiTheme.h"
#include "ViewerScrollBar.h"

#include <QApplication>
#include <QDir>
#include <QHash>
#include <QHeaderView>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPointer>
#include <QSaveFile>
#include <QScopeGuard>
#include <QStyleOptionSlider>
#include <QTableWidget>
#include <QVBoxLayout>
#include <QVector>
#include <QWheelEvent>
#include <cstdio>

namespace {
bool issue(const char* what) {
    std::fprintf(stderr, "ui_detail_failed=%s\n", what);
    return false;
}
bool save(QWidget& w, const QString& dir, const char* name) {
    if (dir.isEmpty()) return true;
    QSaveFile file(QDir(dir).filePath(name));
    return (file.open(QIODevice::WriteOnly) && w.grab().save(&file,"PNG") && file.commit()) || issue(name);
}
int distance(QRgb a, QRgb b) {
    return qMax(qAbs(qRed(a)-qRed(b)), qMax(qAbs(qGreen(a)-qGreen(b)), qAbs(qBlue(a)-qBlue(b))));
}
QRgb fillColor(QWidget& w, QRect area) {
    const auto pixels = w.grab().toImage().scaled(w.size(), Qt::IgnoreAspectRatio, Qt::SmoothTransformation)
                             .convertToFormat(QImage::Format_RGB32);
    area = area.adjusted(3,3,-3,-3).intersected(pixels.rect());
    QHash<QRgb,int> counts;
    int best = 0;
    QRgb fill = 0;
    for (int y = area.top(); y <= area.bottom(); ++y) {
        const auto* row = reinterpret_cast<const QRgb*>(pixels.constScanLine(y));
        for (int x = area.left(); x <= area.right(); ++x) {
            const int n = ++counts[row[x]];
            if (n > best) { best = n; fill = row[x]; }
        }
    }
    return fill;
}
QStyleOptionSlider option(QScrollBar& bar) {
    QStyleOptionSlider o;
    o.initFrom(&bar);
    o.orientation = bar.orientation(); o.minimum = bar.minimum(); o.maximum = bar.maximum();
    o.singleStep = bar.singleStep(); o.pageStep = bar.pageStep();
    o.sliderPosition = bar.sliderPosition(); o.sliderValue = bar.value(); o.upsideDown = bar.invertedAppearance();
    o.state |= QStyle::State_Horizontal;
    return o;
}
QRect part(QScrollBar& bar, QStyle::SubControl sub) {
    const auto o = option(bar);
    return bar.style()->subControlRect(QStyle::CC_ScrollBar, &o, sub, &bar);
}
void mouse(QScrollBar& bar, QEvent::Type type, QPoint point) {
    QMouseEvent e(type, point, bar.mapTo(bar.window(),point), bar.mapToGlobal(point),
                  type == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton,
                  type == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(&bar, &e);
}
void click(QScrollBar& bar, QPoint point) {
    mouse(bar,QEvent::MouseButtonPress,point);
    mouse(bar,QEvent::MouseButtonRelease,point);
}
void key(QScrollBar& bar, int code) {
    QKeyEvent e(QEvent::KeyPress, code, Qt::NoModifier);
    QApplication::sendEvent(&bar, &e);
}
void wheel(QScrollBar& bar) {
    const auto p = bar.rect().center();
    QWheelEvent e(p, bar.mapToGlobal(p), {}, QPoint(0,-120), Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
    QApplication::sendEvent(&bar, &e);
}
}

bool verifyViewerRail(QScrollBar& bar, const QString& directory) {
    if (!bar.isVisible() || bar.height() != 28 || bar.accessibleName().isEmpty()) return issue("viewer rail geometry or name");
    for (const auto backdrop : {qRgb(4,10,17), qRgb(178,179,201)}) {
        QImage image(bar.size(),QImage::Format_RGB32);
        image.fill(backdrop);
        QPainter p(&image);
        bar.render(&p, {}, {}, QWidget::RenderFlags());
        p.end();
        int marks = 0;
        for (int x = 0; x < image.width(); ++x) {
            bool ink = false;
            for (int y = 0; y < image.height(); ++y) {
                if (distance(image.pixel(x,y),backdrop) <= 4) continue;
                if (qAbs(y - image.height()/2) > 6) return issue("viewer rail painted a slab or an arrow tile");
                ink = true;
            }
            marks += ink;
        }
        if (marks < image.width()*2/3) return issue("viewer rail was invisible on its backdrop");
    }
    std::printf("ui_viewer_rail=%s hit_height=%d no_backplate=1\n", qPrintable(bar.accessibleName()), bar.height());
    return save(*bar.parentWidget(),directory,"viewer-toolbar.png");
}

bool verifyViewerRailInput() {
    QWidget host;
    host.setAttribute(Qt::WA_DontShowOnScreen);
    host.setAttribute(Qt::WA_ShowWithoutActivating);
    host.resize(300,60);
    ViewerScrollBar viewer(&host);
    QScrollBar native(Qt::Horizontal,&host);
    for (auto* bar : {static_cast<QScrollBar*>(&viewer), &native}) {
        bar->setObjectName("scrollbar");
        bar->setStyleSheet(UiTheme::rails());
        bar->setGeometry(0,bar == &viewer ? 0 : 30,300,28);
        bar->setRange(0,100); bar->setPageStep(10); bar->setSingleStep(2);
    }
    host.show();
    if (!(viewer.focusPolicy() & Qt::TabFocus)) return issue("viewer rail not keyboard accessible");
    for (auto direction : {Qt::LeftToRight, Qt::RightToLeft}) {
        for (bool inverted : {false,true}) {
            QVector<int> values[2];
            int n = 0;
            for (auto* bar : {static_cast<QScrollBar*>(&viewer), &native}) {
                bar->setLayoutDirection(direction); bar->setInvertedAppearance(inverted); bar->setValue(50);
                for (auto sc : {QStyle::SC_ScrollBarSubLine, QStyle::SC_ScrollBarAddLine}) {
                    const QPoint p(part(*bar,sc).center().x(), 2);
                    const int before = bar->value();
                    click(*bar,p);
                    if (qAbs(bar->value()-before) != bar->singleStep()) return issue("naked arrow lost its full-height step target");
                    values[n] << bar->value();
                }
                const QPoint page(part(*bar,QStyle::SC_ScrollBarAddPage).center().x(),2);
                click(*bar,page); values[n] << bar->value();
                const QPoint thumb(part(*bar,QStyle::SC_ScrollBarSlider).center().x(),2);
                mouse(*bar,QEvent::MouseButtonPress,thumb);
                if (!bar->isSliderDown()) return issue("invisible margin above thumb not draggable");
                const QPoint far(bar->width()+20,thumb.y());
                mouse(*bar,QEvent::MouseMove,far); mouse(*bar,QEvent::MouseButtonRelease,far);
                if (bar->isSliderDown() || (bar->value() != 0 && bar->value() != 100)) return issue("drag did not reach an endpoint");
                values[n] << bar->value();
                key(*bar,Qt::Key_Home); values[n] << bar->value();
                key(*bar,Qt::Key_End); values[n] << bar->value();
                bar->setValue(50); wheel(*bar); values[n] << bar->value();
                ++n;
            }
            if (values[0] != values[1] || values[0][2] == 50 || values[0][4] != 0 || values[0][5] != 100 ||
                values[0].back() == 50) return issue("page, drag, wheel or keys differ from native scrollbar");
        }
    }
    viewer.setEnabled(false);
    viewer.setValue(20);
    const auto disabled = viewer.grab().toImage();
    viewer.setValue(75);
    if (viewer.grab().toImage() == disabled) return issue("disabled rail hid a valid thumb position");
    viewer.setEnabled(true);
    viewer.setAccessibleName("Single-slice fixture");
    viewer.setRange(7,7);
    key(viewer,Qt::Key_End);
    return (viewer.value() == 7 && verifyViewerRail(viewer,{})) || issue("single-value viewer rail");
}

bool verifyTableAppearance(const QString& directory) {
    QMainWindow formHost;
    Ui::DataManagerClass form;
    form.setupUi(&formHost);
    UiTheme::controls(formHost.centralWidget());
    // Use the actual Designer image table but no DataManager slots or patient records.
    QWidget sample;
    sample.setAttribute(Qt::WA_DontShowOnScreen);
    sample.setAttribute(Qt::WA_ShowWithoutActivating);
    QVBoxLayout layout(&sample);
    layout.setContentsMargins(0,0,0,0);
    auto& t = *form.image_tw;
    layout.addWidget(&t);
    if (t.columnCount() != 6 || !t.alternatingRowColors()) return issue("image table not themed");
    for (const int col : {1,4,5}) t.hideColumn(col);
    auto* head = t.horizontalHeader();
    head->setSectionResizeMode(QHeaderView::Stretch);
    t.setRowCount(4);
    for (int row = 0; row < t.rowCount(); ++row) {
        t.setItem(row,0,new QTableWidgetItem("Phantom " + QString(QChar('A'+row))));
        t.setItem(row,2,new QTableWidgetItem(QString("256, 256, %1").arg(96+16*row)));
        t.setItem(row,3,new QTableWidgetItem("0.8, 0.8, 1.0"));
    }
    sample.resize(470,180);
    sample.show();
    QApplication::processEvents(QEventLoop::ExcludeUserInputEvents);
    sample.resize(470,head->height()+4*t.rowHeight(0)+2*t.frameWidth());
    t.clearSelection();
    const auto cell = [&](int row, int col) {
        return fillColor(*t.viewport(),t.visualRect(t.model()->index(row,col)));
    };
    const auto heading = fillColor(*head->viewport(),QRect(head->sectionViewportPosition(0),0,head->sectionSize(0),head->height()));
    const auto base = cell(0,0), alternate = cell(1,0);
    if (distance(heading,qRgb(77,77,115))>3 || distance(base,qRgb(46,47,50))>3 ||
        distance(alternate,qRgb(57,59,63))>3 || base != cell(2,2) || alternate != cell(3,2))
        return issue("header or alternating real item fills");
    const QPointer<QWidget> active = QApplication::activeWindow(), focus = QApplication::focusWidget();
    const auto restore = qScopeGuard([&] {
        QApplication::setActiveWindow(active.data());
        if (focus) focus->setFocus(Qt::OtherFocusReason);
    });
    QApplication::setActiveWindow(&sample);
    t.setFocus(Qt::TabFocusReason);
    for (const int selected : {0,1,2}) {
        t.selectRow(selected);
        if (distance(cell(selected,0),qRgb(70,100,119))>3 || cell(selected,0) != cell(selected,2) ||
            cell((selected+1)%4,0) != ((selected+1)%2 ? alternate : base))
            return issue("selected stripe confused with header or parity");
    }
    QApplication::setActiveWindow(nullptr);
    const auto inactive = cell(2,0);
    if (distance(inactive,qRgb(70,100,119))>3) return issue("inactive selection no longer distinct");
    std::printf("ui_table_fills header=%06x base=%06x alternate=%06x selection=%06x\n",
        unsigned(heading & 0xffffff), unsigned(base & 0xffffff), unsigned(alternate & 0xffffff), unsigned(inactive & 0xffffff));
    if (!save(t,directory,"data-table-states.png")) return false;
    t.clearSelection();
    return cell(2,0) == base || issue("deselected row did not recover its stripe");
}
