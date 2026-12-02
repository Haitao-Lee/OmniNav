#include "UiSurfaceAudit.h"
#include "OmniNav.h"
#include "UiTheme.h"
#include "ModuleShortcuts.h"
#include "BaseModule.h"
#include "ElectromagneticNavigation.h"
#include "OpticalNavigation.h"
#include "PunctureRobot.h"
#ifdef OMNINAV_ENABLE_COM_EFFECTOR
#include "ComEndEffectorPort.h"
#include "ComEndEffectorWidget.h"
#include "ComEndEffectorWorkspace.h"
#endif
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QEventLoop>
#include <QFontMetrics>
#include <QFocusEvent>
#include <QImage>
#include <QMouseEvent>
#include <QPainter>
#include <QPointer>
#include <QPushButton>
#include <QSaveFile>
#include <QScopeGuard>
#include <QSignalBlocker>
#include <QStyle>
#include <QStyleOptionButton>
#include <QTimer>
#include <QTabBar>
#include <QVTKOpenGLNativeWidget.h>
#include <array>
#include <cstdio>
#include <type_traits>

namespace {
bool fail(const char* surface, const char* reason) {
    std::fprintf(stderr, "ui_surface_failed=%s reason=%s\n", surface, reason);
    return false;
}

int rgbDistance(QRgb a, QRgb b) {
    return qMax(qAbs(qRed(a) - qRed(b)), qMax(qAbs(qGreen(a) - qGreen(b)), qAbs(qBlue(a) - qBlue(b))));
}

QImage logicalGrab(QWidget& w) {
    const auto image = w.grab().toImage().convertToFormat(QImage::Format_ARGB32);
    if (image.isNull() || image.size() == w.size()) return image;
    return image.scaled(w.size(), Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
}

bool footprint(QWidget& w, const char* family, int height, bool square = false) {
    w.ensurePolished();
    // A hidden tab/stack page has size constraints, but not necessarily an assigned rectangle yet.
    if (w.minimumHeight() == height && w.maximumHeight() == height &&
        (!w.isVisible() || (w.height() == height && (!square || w.width() == height)))) return true;
    std::fprintf(stderr, "ui_size=%s/%s expected_h=%d square=%d min_h=%d max_h=%d actual=%dx%d visible=%d\n",
                 family, qPrintable(w.objectName()), height, square, w.minimumHeight(), w.maximumHeight(),
                 w.width(), w.height(), w.isVisible());
    return false;
}

QPixmap currentGlyph(const QPushButton& b) {
    return b.icon().pixmap(b.iconSize(), b.isEnabled() ? QIcon::Normal : QIcon::Disabled,
                           b.isChecked() ? QIcon::On : QIcon::Off);
}

// The alpha bounds catch padded assets. Two real grabs also catch clipped art, QSS overrides
// and recolouring. A transparent icon of identical size keeps a text button's label in place.
bool glyph(QPushButton& b, const char* family, int slot, QRgb originalInk = 0) {
    const auto pix = currentGlyph(b);
    if (pix.isNull() || !b.isVisible()) return fail(family, "missing glyph or its page is not displayed");
    const auto mask = pix.toImage().convertToFormat(QImage::Format_ARGB32);
    QRect alphaBounds, paintedBounds;
    for (int y = 0; y < mask.height(); ++y)
        for (int x = 0; x < mask.width(); ++x)
            if (qAlpha(mask.pixel(x,y)) >= 24) alphaBounds |= QRect(x,y,1,1);

    // Inspect native device pixels, not a second resample of a fine outline.
    const auto nativeGrab = [&] { return b.grab().toImage().convertToFormat(QImage::Format_ARGB32); };
    const auto on = nativeGrab();
    const auto off = [&] {
        const auto original = b.icon();
        const auto restore = qScopeGuard([&] { b.setIcon(original); });
        QPixmap clear(pix.size());
        clear.setDevicePixelRatio(pix.devicePixelRatio());
        clear.fill(Qt::transparent);
        b.setIcon(QIcon(clear));
        return nativeGrab();
    }();
    if (on.isNull() || on.size() != off.size()) return fail(family, "cannot capture glyph on its button");
    int inkPixels = 0;
    for (int y = 0; y < on.height(); ++y)
        for (int x = 0; x < on.width(); ++x) {
            const auto rgb = on.pixel(x,y);
            if (rgbDistance(rgb, off.pixel(x,y)) <= 6) continue;
            paintedBounds |= QRect(x,y,1,1);
            if (originalInk && rgbDistance(rgb, originalInk) <= 12) ++inkPixels;
        }
    const qreal alphaSide = qMax(alphaBounds.width(), alphaBounds.height()) / pix.devicePixelRatioF();
    const qreal paintedSide = qMax(paintedBounds.width() * qreal(b.width()) / on.width(),
                                   paintedBounds.height() * qreal(b.height()) / on.height());
    // Use the long side, not area or both axes: a slender eye, ruler or cable is legitimate.
    const bool sized = !slot || (b.iconSize() == QSize(slot, slot) && alphaSide >= 0.90 * slot &&
                                 paintedSide >= 0.90 * slot);
    if (sized && !alphaBounds.isEmpty() && !paintedBounds.isEmpty() && (!originalInk || inkPixels >= 6)) return true;
    std::fprintf(stderr, "ui_glyph=%s/%s target=%d slot=%dx%d alpha_long=%.1f painted_long=%.1f "
                 "expected_ink=%06x matching_pixels=%d\n", family, qPrintable(b.objectName()), slot,
                 b.iconSize().width(), b.iconSize().height(), double(alphaSide), paintedSide,
                 unsigned(originalInk & 0xffffff), inkPixels);
    return false;
}

// Paint the actual widget's native bevel without its label: most of a 28px button can be ink.
// A controlled backdrop and resting state make translucency independent of cursor position/DPI.
QImage face(QPushButton& b, int gray, QStyle::State extra = QStyle::State_None) {
    QStyleOptionButton opt;
    opt.initFrom(&b);
    opt.features.setFlag(QStyleOptionButton::Flat, b.isFlat());
    opt.state &= ~(QStyle::State_MouseOver | QStyle::State_HasFocus | QStyle::State_Sunken);
    opt.state.setFlag(QStyle::State_Raised, !b.isFlat());
    opt.state.setFlag(QStyle::State_On, b.isChecked());
    opt.state |= extra;
    QImage img(b.size(), QImage::Format_ARGB32_Premultiplied);
    img.fill(qRgb(gray,gray,gray));
    QPainter p(&img);
    b.style()->drawControl(QStyle::CE_PushButtonBevel, &opt, &p, &b);
    return img;
}

bool unframed(QPushButton& b) {
    const std::array<QStyle::State, 3> states{QStyle::State_None, QStyle::State_MouseOver,
                                              QStyle::State_MouseOver | QStyle::State_Sunken};
    for (const int gray : {0, 92}) {
        const auto backdrop = qRgb(gray,gray,gray);
        for (auto state : states) {
            const auto image = face(b, gray, state);
            for (int y = 0; y < image.height(); ++y)
                for (int x = 0; x < image.width(); ++x)
                    if (image.pixel(x,y) != backdrop)
                        return fail(qPrintable(b.objectName()), "an icon-only tool painted a background or border");
        }
    }
    return true;
}

bool pointerAndKeyboardCues() {
    QWidget strip;
    strip.setObjectName("editWidget_box");
    strip.setAttribute(Qt::WA_DontShowOnScreen);
    strip.setAttribute(Qt::WA_ShowWithoutActivating);
    QPushButton b(&strip);
    b.setObjectName("viewer-cue-test");
    b.setCheckable(true);
    UiTheme::button(&b, UiTheme::Role::Icon);
    UiTheme::glyph(&b, ":/Display/full_screen.png");
    int clicks = 0;
    QObject::connect(&b, &QPushButton::clicked, &strip, [&] { ++clicks; });
    strip.show();
    QEvent enter(QEvent::Enter), leave(QEvent::Leave);
    QApplication::sendEvent(&b, &leave);
    const auto idle = currentGlyph(b).toImage();
    const auto bounds = b.geometry();
    QApplication::sendEvent(&b, &enter);
    const auto hover = currentGlyph(b).toImage();
    if (hover == idle || clicks || !unframed(b)) return fail("viewer cues", "hover did not change the icon alone");
    QMouseEvent press(QEvent::MouseButtonPress, b.rect().center(), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    QMouseEvent release(QEvent::MouseButtonRelease, b.rect().center(), Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
    QApplication::sendEvent(&b, &press);
    const bool pressed = b.isDown() && clicks == 0 && currentGlyph(b).toImage() != hover && unframed(b);
    QApplication::sendEvent(&b, &release);
    QApplication::sendEvent(&b, &leave);
    if (!pressed || !b.isChecked() || clicks != 1 || currentGlyph(b).toImage() != idle || !unframed(b))
        return fail("viewer cues", "press/release or checked appearance");
    QFocusEvent keyboard(QEvent::FocusIn, Qt::TabFocusReason), mouse(QEvent::FocusIn, Qt::MouseFocusReason);
    QApplication::sendEvent(&b, &keyboard);
    const auto ring = face(b, 50, QStyle::State_HasFocus);
    QApplication::sendEvent(&b, &mouse);
    const auto noRing = face(b, 50, QStyle::State_HasFocus);
    if (ring == noRing || noRing != face(b,50) || ring.pixel(ring.rect().center()) != qRgb(50,50,50))
        return fail("viewer cues", "keyboard-only outline");
    b.setEnabled(false);
    return (unframed(b) && currentGlyph(b).toImage() != idle && b.geometry() == bounds && clicks == 1) ||
           fail("viewer cues", "disabled or input geometry");
}

bool glass(QPushButton& b) {
    if (!b.isVisible() || b.width() < 12 || b.height() < 12) return fail(qPrintable(b.objectName()), "no glass surface");
    for (int gray : {50, 110}) {
        const auto img = face(b, gray);
        const auto mix = [gray](int c) { return (136*c + 119*gray + 127)/255; };
        const auto backing = qRgb(gray,gray,gray), expected = qRgb(mix(77),mix(77),mix(115));
        const int w = img.width(), h = img.height();
        const auto center = img.pixel(w/2,h/2);
        if (rgbDistance(center, expected) > 6) {
            std::fprintf(stderr, "ui_glass=%s backdrop=%d expected=%06x center=%06x\n", qPrintable(b.objectName()),
                         gray, unsigned(expected & 0xffffff), unsigned(center & 0xffffff));
            return false;
        }
        for (int x : {1, w-2})
            for (int y : {1, h-2})
                if (rgbDistance(img.pixel(x,y), backing) > 4)
                    return fail(qPrintable(b.objectName()), "rounded corners do not reveal the backdrop");
        bool rim = false;
        for (int y = 0; y < h/6 && !rim; ++y) {
            int different = 0;
            for (int x = w/4; x < w-w/4; ++x) {
                const auto edge = img.pixel(x,y);
                if (rgbDistance(edge, center) > 6 && rgbDistance(edge, backing) > 6) ++different;
            }
            rim = different * 2 >= w - 2*(w/4);
        }
        if (!rim) return fail(qPrintable(b.objectName()), "upper glass rim indistinguishable from resting fill");
    }
    return true;
}

bool statusColor(QPushButton& b, bool online) {
    if (!b.isVisible() || !b.isEnabled() || b.size().isEmpty()) return fail(qPrintable(b.objectName()), "no status face");
    const auto img = face(b, 50);
    const auto rgb = img.pixel(img.rect().center());
    const int r = qRed(rgb), g = qGreen(rgb), blue = qBlue(rgb);
    // Keep green and amber distinct without prescribing highlight brightness or opacity.
    const bool correct = online ? g > r+40 && g > blue+30 : r > g && g > blue+60;
    if (!correct) std::fprintf(stderr, "ui_status=%s expected=%s center=%06x\n", qPrintable(b.objectName()),
                               online ? "green" : "amber", unsigned(rgb & 0xffffff));
    return correct;
}

bool inspect(QWidget& root, const char* name) {
    const auto buttons = root.findChildren<QPushButton*>();
    int iconCount = 0;
    for (auto* b : buttons) {
        const auto role = b->property("omniRole").toString();
        if (role.isEmpty() || (role == "icon" && (b->icon().pixmap(16).isNull() ||
            (b->accessibleName().isEmpty() && b->toolTip().isEmpty())))) {
            std::fprintf(stderr, "unthemed_control=%s/%s\n", name, qPrintable(b->objectName()));
            return false;
        }
        if (!b->icon().isNull()) ++iconCount;
    }
    std::printf("ui_surface=%s buttons=%d icons=%d\n", name, buttons.size(), iconCount);
    return !buttons.isEmpty();
}

bool designerPreview(QWidget& group, const QString& directory, const char* file, const QString& title) {
    if (directory.isEmpty()) return true;
    QRect crop;
    for (auto* b : group.findChildren<QPushButton*>()) {
        if (!b->isVisible()) continue;
        const QRect box(b->mapTo(&group, QPoint()), b->size());
        if (box.isEmpty() || !group.rect().contains(box)) return fail(file, "Designer button clipped by its group");
        crop |= box;
    }
    if (crop.isEmpty()) return fail(file, "no visible Designer controls");
    const auto grab = logicalGrab(group);
    if (grab.isNull()) return fail(file, "Designer group grab");
    const auto body = grab.copy(crop.adjusted(-4,-4,4,4).intersected(group.rect()));
    auto font = group.font();
    font.setBold(true);
    const QFontMetrics fm(font);
    const int pad = 8, header = fm.height() + 2*pad;
    QImage card(qMax(body.width(), fm.horizontalAdvance(title)) + 2*pad,
                header + body.height() + pad, QImage::Format_RGB32);
    card.fill(qRgb(50,50,50));
    {
        QPainter p(&card);
        p.setFont(font);
        p.setPen(Qt::white);
        p.drawText(QRect(pad, 0, card.width()-2*pad, header), Qt::AlignVCenter | Qt::AlignLeft, title);
        p.drawImage(QRect(pad, header, body.width(), body.height()), body, body.rect());
    }
    QSaveFile out(QDir(directory).filePath(file));
    return (out.open(QIODevice::WriteOnly) && card.save(&out, "PNG") && out.commit()) || fail(file, "cannot save preview");
}

// BaseClass, DisplayClass and DataManagerClass run in the live synthetic workspace. Use the
// other four actual Designer forms directly: no module constructors, workers, or hardware slots.
template<class Form>
bool formControls(const char* name, const QString& directory) {
    QMainWindow fixture;
    fixture.setAttribute(Qt::WA_DontShowOnScreen);
    fixture.setAttribute(Qt::WA_ShowWithoutActivating);
    Form form;
    form.setupUi(&fixture);
    UiTheme::controls(fixture.centralWidget());
    if constexpr (std::is_same_v<Form, Ui::PunctureRobotClass>) form.urfd_tab->setCurrentWidget(form.urFreedrive);
    fixture.show();
    fixture.layout()->activate();
    if (!inspect(fixture, name)) return false;
    for (auto* b : fixture.findChildren<QPushButton*>())
        if (!footprint(*b, name, 36)) return false;
    if constexpr (std::is_same_v<Form, Ui::BaseModuleClass>) {
        return glass(*form.about_btn) && designerPreview(*form.about_btn->parentWidget(), directory,
            "designer-base.png", "Base module / Welcome actions");
    } else if constexpr (std::is_same_v<Form, Ui::OpticalNavigationClass>) {
        auto& b = *form.connect_btn;
        if (!glass(b) || !designerPreview(*form.init_box, directory, "designer-optical.png",
                                         "Optical navigation / Connection and tracking")) return false;
        UiTheme::connection(&b, UiTheme::Link::Checking);
        if (!footprint(b, name, 36) || !statusColor(b, false)) return false;
        UiTheme::connection(&b, UiTheme::Link::Online);
        if (!footprint(b, name, 36) || !statusColor(b, true)) return false;
        UiTheme::connection(&b, UiTheme::Link::Offline);
        return glass(b);
    } else if constexpr (std::is_same_v<Form, Ui::PunctureRobotClass>) {
        for (auto axis : {"X", "Y", "Z", "XRotation", "YRotation", "ZRotation"})
            for (auto sign : {"Plus", "Minus"}) {
                const auto key = QString("ur%1%2_btn").arg(axis, sign);
                auto* jog = form.urFreedrive->template findChild<QPushButton*>(key);
                if (!jog || !jog->isVisible()) return fail(name, qPrintable(key));
            }
        return glass(*form.urXPlus_btn) && designerPreview(*form.urFreedrive, directory, "designer-arm-jog.png",
                                                           "Puncture robot / Arm jog - translation and rotation");
    }
    return true;
}

// Only the synthetic prop changes between the two renders: crosshairs, the orientation
// marker and the 3D gradient cannot pass this check by themselves.
bool captureView(QVTKOpenGLNativeWidget& view, vtkProp& prop, QImage& frame,
                 const char* surface, int index) {
    auto read = [&] {
        view.GetRenderWindow()->Render();
        return view.grabFramebuffer().convertToFormat(QImage::Format_RGB32);
    };
    QImage background;
    {
        const int visibility = prop.GetVisibility();
        const auto restore = qScopeGuard([&] { prop.SetVisibility(visibility); });
        prop.VisibilityOff();
        background = read();
    }
    frame = read();
    if (frame.isNull() || frame.size() != background.size()) return fail(surface, "framebuffer read");

    // Ignore the border and count visible luminance differences in actual device pixels.
    const QRect roi = frame.rect().adjusted(frame.width()/8, frame.height()/8,
                                             -frame.width()/8, -frame.height()/8);
    int changed = 0;
    for (int y = roi.top(); y <= roi.bottom(); ++y) {
        const auto* off = reinterpret_cast<const QRgb*>(background.constScanLine(y));
        const auto* on = reinterpret_cast<const QRgb*>(frame.constScanLine(y));
        for (int x = roi.left(); x <= roi.right(); ++x)
            if (qAbs(qGray(on[x]) - qGray(off[x])) >= 8) ++changed;
    }
    const int area = roi.width() * roi.height();
    std::printf("ui_frame=%s view=%d data_pixels=%d/%d\n", surface, index, changed, area);
    return changed >= qMax(64, area / 100) || fail(surface, "no visible synthetic data");
}

bool captureWorkspace(OmniNav& window, DataManager& data, const QString& directory, const char* file) {
    if (data.getCurrentVisualImageIndex() != 0 || data.getImages().size() != 1 ||
        data.getMeshes().size() != 1) return fail(file, "expected one synthetic CT and one mesh");
    const auto props = data.getImages().front()->getActors();
    const auto& renders = window.getRenderers();
    const auto& windows = window.getVtkRenderWindows();
    auto& ui = window.getUi();
    const std::array<QWidget*, 4> boxes{ui.view_box0, ui.view_box1, ui.view_box2, ui.view_box3};
    if (props.size() != boxes.size() || renders.size() != 4 || windows.size() != 4)
        return fail(file, "expected four viewports");

    QApplication::processEvents(QEventLoop::ExcludeUserInputEvents);
    std::array<QRect, 4> targets;
    std::array<QImage, 4> frames;
    for (int i = 0; i < 4; ++i) {
        auto* view = boxes[i]->findChild<QVTKOpenGLNativeWidget*>();
        vtkProp* prop = i == Base::VIEW3D ? data.getMeshes().front()->getActor().GetPointer()
                                          : props[i].GetPointer();
        if (!view || !view->isVisible() || !view->isValid() || !windows[i] ||
            view->GetRenderWindow() != windows[i].GetPointer() || !renders[i] ||
            !prop || !prop->GetVisibility() || !renders[i]->HasViewProp(prop))
            return fail(file, "fixture not visible in its production viewport");
        targets[i] = QRect(view->mapTo(&window, QPoint()), view->size());
        if (targets[i].isEmpty() || !window.rect().contains(targets[i])) return fail(file, "clipped viewport");
        if (!captureView(*view, *prop, frames[i], file, i)) return false;
    }

    auto picture = window.grab();
    if (picture.isNull()) return fail(file, "main window grab");
    {
        QPainter painter(&picture);
        if (!painter.isActive()) return fail(file, "main window composition");
        for (int i = 0; i < 4; ++i)
            painter.drawImage(targets[i], frames[i], frames[i].rect());
    }
    if (directory.isEmpty()) return true;  // Pixel checks run even without exporting PNGs.
    QSaveFile output(QDir(directory).filePath(file));
    if (!output.open(QIODevice::WriteOnly) || !picture.save(&output, "PNG") || !output.commit())
        return fail(file, "cannot save preview");
    return true;
}

struct WindowPlacement {
    OmniNav& window;
    const QSize size = window.size();
    const QList<int> widths = window.getOperVisHsplitter()->sizes();
    const QList<int> heights = window.getWholeVsplitter()->sizes();
    const QPointer<QWidget> focus = QApplication::focusWidget();

    void restore() const {
        window.getUi().module_widget->layout()->activate();
        if (window.size() != size) window.resize(size);
        if (window.getWholeVsplitter()->sizes() != heights) window.getWholeVsplitter()->setSizes(heights);
        if (window.getOperVisHsplitter()->sizes() != widths) window.getOperVisHsplitter()->setSizes(widths);
        if (focus) focus->setFocus(Qt::OtherFocusReason);
        else if (auto* gained = QApplication::focusWidget(); gained && gained->window() == &window)
            gained->clearFocus();
    }
    bool matches() const {
        return window.size() == size && window.getOperVisHsplitter()->sizes() == widths &&
               window.getWholeVsplitter()->sizes() == heights;
    }
};

bool workspaceControls(OmniNav& window, const QString& directory) {
    auto& ui = window.getUi();
    for (auto* b : {ui.file_btn, ui.folder_btn, ui.save_btn, ui.setting_btn, ui.cross_line_btn}) {
        const QRgb ink = b == ui.folder_btn ? qRgb(191,191,191) : 0;
        if (!footprint(*b, "toolbar", 40) || !glyph(*b, "toolbar", 34, ink) || !unframed(*b)) return false;
    }
    for (auto* selector : {ui.modules_cbb, ui.layout_cbb})
        if (!footprint(*selector, "toolbar selector", 40)) return false;
    const auto shell = logicalGrab(*ui.manu_widget);
    if (shell.isNull()) return fail("toolbar", "no shell capture");
    const auto blank = shell.rect().adjusted(2*shell.width()/3, shell.height()/4, 0, -shell.height()/4);
    int purple = 0;
    for (int y = blank.top(); y <= blank.bottom(); ++y)
        for (int x = blank.left(); x <= blank.right(); ++x)
            if (rgbDistance(shell.pixel(x,y), qRgb(77,77,115)) <= 4) ++purple;
    if (blank.isEmpty() || purple*2 < blank.width()*blank.height()) return fail("toolbar", "original shell purple lost");
    if (window.getViewMode() != Base::ALLWIN) return fail("display", "expected four views before zoom");
    const WindowPlacement placement{window};
    const auto restorePlacement = qScopeGuard([&] { placement.restore(); });
    for (auto* box : {ui.view_box0, ui.view_box1, ui.view_box2, ui.view_box3}) {
        auto* zoom = box->findChild<QPushButton*>("zoom_btn");
        auto* rail = box->findChild<QScrollBar*>("scrollbar");
        if (!rail || !verifyViewerRail(*rail, box == ui.view_box0 ? directory : QString())) return false;
        if (!inspect(*box, qPrintable(box->objectName()))) return false;
        for (auto key : {"zoom_btn", "rotate90_btn", "resetCamera_btn"}) {
            auto* b = box->findChild<QPushButton*>(key);
            if (!b) return fail(qPrintable(box->objectName()), key);
            if (!footprint(*b, "display", 28, true) || !glyph(*b, "display", 24, qRgb(18,150,219)) ||
                !unframed(*b)) return false;
        }
        // Drive both production icon swaps, not a manually assigned example QIcon.
        const auto initial = currentGlyph(*zoom).toImage();
        const bool checked = zoom->isChecked();
        const bool swapped = [&] {
            zoom->click();
            const auto restore = qScopeGuard([&] { zoom->click(); ui.display_widget->layout()->activate(); });
            ui.display_widget->layout()->activate();
            return window.getViewMode() != Base::ALLWIN && box->isVisible() && initial != currentGlyph(*zoom).toImage() &&
                   zoom->isChecked() && unframed(*zoom) && footprint(*zoom, "display zoomed", 28, true) &&
                   glyph(*zoom, "display zoomed", 24);
        }();
        if (!swapped || window.getViewMode() != Base::ALLWIN || zoom->isChecked() != checked ||
            currentGlyph(*zoom).toImage() != initial) return fail(qPrintable(box->objectName()), "zoom icon swap/restore");
        if (!footprint(*zoom, "display restored", 28, true) || !glyph(*zoom, "display restored", 24)) return false;
    }
    const int oldLayout = ui.layout_cbb->currentIndex();
    auto* zoom = ui.view_box0->findChild<QPushButton*>("zoom_btn");
    const auto normal = currentGlyph(*zoom).toImage();
    const auto restoreLayout = qScopeGuard([&] { ui.layout_cbb->setCurrentIndex(oldLayout); });
    zoom->click();
    ui.layout_cbb->setCurrentIndex((oldLayout + 1) % ui.layout_cbb->count());
    if (window.getViewMode() != Base::ALLWIN || zoom->isChecked() || zoom->accessibleName() != "Maximize view" ||
        currentGlyph(*zoom).toImage() != normal) return fail("display", "layout selector left a stale zoom icon");
    return true;
}

bool swatchColor(QPushButton& b, const QColor& expected, const char* name) {
    if (!expected.isValid() || !b.isVisible() || b.width() < 5 || b.height() < 5) return fail(name, "no visible swatch");
    const auto img = logicalGrab(b);
    if (img.isNull()) return fail(name, "swatch grab");
    const auto center = img.rect().center();
    for (int y = -1; y <= 1; ++y)
        for (int x = -1; x <= 1; ++x) {
            const auto color = img.pixel(center + QPoint(x,y));
            if (rgbDistance(color, expected.rgb()) > 3) {
                std::fprintf(stderr, "ui_swatch=%s data=%06x painted=%06x\n", name,
                             unsigned(expected.rgb() & 0xffffff), unsigned(color & 0xffffff));
                return false;
            }
        }
    return true;
}

bool meshRow(DataManager& data) {
    auto* table = data.getUi().mesh_tw;
    auto* cell = table->cellWidget(0, 1);
    auto* eye = cell ? cell->findChild<QPushButton*>() : nullptr;
    auto* colorCell = table->cellWidget(0, 3);
    auto* swatch = colorCell ? colorCell->findChild<QPushButton*>() : nullptr;
    if (data.getMeshes().empty() || !eye || !swatch || eye->icon().pixmap(16).isNull() ||
        swatch->property("omniRole") != "swatch") return fail("mesh row", "missing visibility or colour control");
    const auto* mesh = data.getMeshes().front();
    const auto* rgb = mesh->getColor();
    if (!footprint(*swatch, "mesh swatch", 24) || !swatchColor(*swatch, QColor::fromRgbF(rgb[0],rgb[1],rgb[2]), "mesh") ||
        !footprint(*eye, "mesh eye", 24) || !glyph(*eye, "mesh eye", 20)) return false;
    const auto visible = [mesh] { return mesh->getVisible() != 0; };
    const bool before = visible();
    const auto initial = currentGlyph(*eye).toImage();
    const bool toggled = [&] {
        eye->click();
        const auto restore = qScopeGuard([&] { eye->click(); });
        return visible() != before && currentGlyph(*eye).toImage() != initial &&
               footprint(*eye, "mesh eye toggled", 24) && glyph(*eye, "mesh eye toggled", 20) && unframed(*eye);
    }();
    return (toggled && visible() == before && currentGlyph(*eye).toImage() == initial) ||
           fail("mesh row", "visibility or eye icon did not toggle and restore");
}

bool dataControls(DataManager& data) {
    auto& ui = data.getUi();
    const std::pair<QPushButton*,const char*> tools[] = {
        {ui.reset_btn, ":/DataManager/reset1.png"}, {ui.threshold_btn, ":/DataManager/segmentation.png"},
        {ui.paint_btn, ":/OmniTheme/actions/brush.svg"}, {ui.callibration_btn, ":/OmniTheme/actions/calibrate.svg"},
        {ui.robotics_btn, ":/OmniTheme/actions/robot-panel"}, {ui.location_btn, ":/DataManager/localization.png"},
        {ui.measure_btn, ":/DataManager/measure.png"}, {ui.volume_btn, ":/DataManager/3D.png"},
        {ui.project_btn, ":/OmniTheme/actions/project-contour.svg"}, {ui.sliceplanes_btn, ":/OmniTheme/actions/slice-planes.svg"}
    };
    for (auto* table : {ui.image_tw, ui.mesh_tw, ui.landmark_tw, ui.tool_tw, ui.transform_tw})
        if (!table->alternatingRowColors()) return fail(qPrintable(table->objectName()), "row banding is off");
    for (const auto& entry : tools) {
        auto* b = entry.first;
        if (!b->property("omniGlyphKey").toString().startsWith(QLatin1String(entry.second)))
            return fail(qPrintable(b->objectName()), "wrong action glyph");
        for (auto mode : {QIcon::Normal, QIcon::Disabled}) {
            const auto mask = b->icon().pixmap(b->iconSize(), mode).toImage().convertToFormat(QImage::Format_ARGB32);
            for (int y = 0; y < mask.height(); ++y) for (int x = 0; x < mask.width(); ++x) {
                const auto rgb = mask.pixel(x,y);
                if (qAlpha(rgb) && (qRed(rgb) || qGreen(rgb) || qBlue(rgb)))
                    return fail(qPrintable(b->objectName()), "non-black ink or an outline in palette glyph");
            }
        }
        const QRgb ink = b->isEnabled() ? qRgb(0,0,0) : 0;
        if (!footprint(*b, "data palette", 44) || !glyph(*b, "data palette", 38, ink)) return false;
    }
    if (!glass(*ui.reset_btn)) return false;
    const int oldTab = ui.data_widget->currentIndex(), oldProperty = ui.tabWidget->currentIndex();
    const auto restore = qScopeGuard([&] {
        ui.data_widget->setCurrentIndex(oldTab);
        ui.tabWidget->setCurrentIndex(oldProperty);
    });
    struct Page { QWidget* widget; const char* suffix; };
    const Page pages[] = {{ui.image_widget, "img"}, {ui.model__widget, "model"}, {ui.landmark_widget, "landmark"},
                          {ui.tool_widget, "tool"}, {ui.rom_widget, "transform"}};
    for (const auto& page : pages) {
        ui.data_widget->setCurrentWidget(page.widget);
        QApplication::processEvents(QEventLoop::ExcludeUserInputEvents);
        for (auto action : {"add", "delete", "export"}) {
            const auto key = QString("%1_%2_btn").arg(action, page.suffix);
            auto* b = page.widget->findChild<QPushButton*>(key);
            if (!b || !b->isVisible()) return fail("data actions", qPrintable(key));
            if (!footprint(*b, "data actions", 36)) return false;
            if (!glyph(*b, "data actions", 0, b->isEnabled() ? qRgb(216,30,6) : 0)) return false;
        }
        if (page.widget == ui.image_widget && !glass(*ui.add_img_btn)) return false;
        if (page.widget == ui.model__widget && !meshRow(data)) return false;
    }
    ui.tabWidget->setCurrentWidget(ui.Property);
    QApplication::processEvents(QEventLoop::ExcludeUserInputEvents);
    return swatchColor(*ui.color3D_btn_top, data.getTop3DColor(), "3D gradient top") &&
           swatchColor(*ui.color3D_btn_bot, data.getBottom3DColor(), "3D gradient bottom");
}

bool captureDataWorkspace(OmniNav& window, DataManager& data, const QString& directory) {
    auto* selector = window.getUi().modules_cbb;
    auto* host = window.getUi().module_widget;
    auto* layout = host->layout();
    auto* previous = layout && layout->count() == 1 ? layout->itemAt(0)->widget() : nullptr;
    auto* panel = data.getCentralwidget();
    auto* owner = panel->parentWidget();
    auto* central = data.centralWidget();
    const int oldIndex = selector->currentIndex(), dataIndex = selector->findText("DataManager");
    if (!previous || oldIndex < 0 || dataIndex < 0 || (central != panel && owner != host))
        return fail("workspace", "cannot select and restore DataManager");

    const WindowPlacement placement{window};
    auto& ui = data.getUi();
    const int oldTab = ui.data_widget->currentIndex();
    const bool hidden = panel->isHidden(), previousHidden = previous->isHidden();
    const bool captured = [&] {
        const auto restore = qScopeGuard([&] {
            ui.data_widget->setCurrentIndex(oldTab);
            selector->setCurrentIndex(oldIndex);
            if (central == panel) data.setCentralWidget(panel);
            if (panel->isHidden() != hidden) panel->setHidden(hidden);
            if (previous->isHidden() != previousHidden) previous->setHidden(previousHidden);
            placement.restore();
        });
        // Use OmniNav's real module-switch slot. Return the borrowed central widget to its owner.
        if (central == panel) data.takeCentralWidget();
        selector->setCurrentIndex(dataIndex);
        ui.data_widget->setCurrentWidget(ui.image_widget);
        QApplication::processEvents(QEventLoop::ExcludeUserInputEvents);
        if (selector->currentIndex() != dataIndex || layout->indexOf(panel) < 0 ||
            panel->window() != &window || !ui.image_tw->isVisible())
            return fail("workspace", "DataManager image table is not displayed in the main window");
        return dataControls(data) && captureWorkspace(window, data, directory, "workspace.png");
    }();
    QApplication::processEvents(QEventLoop::ExcludeUserInputEvents);
    const bool restored = selector->currentIndex() == oldIndex && layout->count() == 1 &&
        layout->itemAt(0)->widget() == previous && previous->isHidden() == previousHidden &&
        panel->parentWidget() == owner && data.centralWidget() == central && panel->isHidden() == hidden &&
        ui.data_widget->currentIndex() == oldTab && placement.matches();
    std::printf("ui_workspace module=DataManager captured=%d restored=%d\n", captured, restored);
    return captured && restored;
}

#ifdef OMNINAV_ENABLE_COM_EFFECTOR
constexpr auto kFakePort = "COM42";
struct PortCalls { int scans = 0, opens = 0, reads = 0, motion = 0; };

class OfflinePort final : public ComEndEffectorPort {
public:
    explicit OfflinePort(PortCalls& calls) : calls(calls) {}
    QStringList names() const override { ++calls.scans; return {kFakePort}; }
    QString description(const QString& name) const override { return name == kFakePort ? "Simulated STM32" : ""; }
    bool open(const QString& name) override { ++calls.opens; return opened = name == kFakePort; }
    bool isOpen() const override { return opened; }
    bool write(const QByteArray& bytes) override {
        ComFrame request{}, reply{};
        ComDecoder decoder{};
        bool valid = false;
        for (auto byte : bytes) valid = ComWire_Feed(&decoder, static_cast<uint8_t>(byte), &request);
        if (!opened || bytes.size() != COM_WIRE_BYTES || !valid) return false;
        const auto op = ComWire_Get(&request, COM_W_OP);
        if (op != COM_HELLO && op != COM_CAPS && op != COM_STATUS) { ++calls.motion; return false; }
        ++calls.reads;
        ComWire_Set(&reply, COM_W_OP, COM_WIRE_REPLY | op);
        ComWire_Set(&reply, COM_W_TOKEN, ComWire_Get(&request, COM_W_TOKEN));
        ComWire_Set(&reply, COM_W_SEQ, ComWire_Get(&request, COM_W_SEQ));
        ComWire_Set(&reply, COM_W_TICK, static_cast<uint32_t>(calls.reads));
        ComWire_Set(&reply, COM_W_RESULT, op == COM_CAPS ? COM_CAPS_JOG_V3 : COM_OK);
        ComWire_Finish(&reply);
        const QByteArray payload(reinterpret_cast<const char*>(reply.bytes), COM_WIRE_BYTES);
        QTimer::singleShot(0, this, [this, payload] { if (opened) emit received(payload); });
        return true;
    }
    void close() override { opened = false; }
    QString error() const override { return "Offline UI audit"; }
private:
    PortCalls& calls;
    bool opened = false;
};

bool verifyBench(OmniNav& window, DataManager& data, const QString& directory) {
    auto* host = window.getUi().module_widget;
    auto* layout = host->layout();
    auto* previous = layout && layout->count() == 1 ? layout->itemAt(0)->widget() : nullptr;
    if (!previous) return fail("bench", "expected occupied module sidebar");
    const bool wasHidden = previous->isHidden();
    auto* selector = window.getUi().modules_cbb;
    const int oldIndex = selector->currentIndex(), oldCount = selector->count();
    const int robot = selector->findText("PunctureRobot");
    const WindowPlacement placement{window};
    PortCalls calls;
    const bool captured = [&] {
        // The production workspace owns both children. No robot module, worker or real port.
        ComEndEffectorWorkspace pages(new QWidget(host), host, new OfflinePort(calls));
        const QSignalBlocker block(selector);
        const auto restore = qScopeGuard([&] {
            pages.hide();
            layout->removeWidget(&pages);
            previous->setVisible(!wasHidden);
            if (robot < 0) selector->removeItem(oldCount);
            selector->setCurrentIndex(oldIndex);
            placement.restore();
        });
        if (robot < 0) selector->addItem("PunctureRobot");
        selector->setCurrentIndex(robot < 0 ? oldCount : robot);
        previous->hide();  // Keep the original widget, parent and layout item in place.
        layout->addWidget(&pages);
        pages.selectBench();
        pages.show();
        QApplication::processEvents(QEventLoop::ExcludeUserInputEvents);
        auto* bench = pages.bench();
        if (pages.currentWidget() != bench || bench->window() != &window || !bench->isVisible() ||
            bench->size().isEmpty() || !host->rect().contains(QRect(bench->mapTo(host, QPoint()), bench->size())) ||
            pages.locked() || QApplication::activeModalWidget())
            return fail("bench", "bench not displayed inline and idle");
        auto* ports = bench->findChild<QComboBox*>("comPort");
        const int fake = ports ? ports->findData(kFakePort) : -1;
        if (fake < 0) return fail("bench", "fake port not listed");
        ports->setCurrentIndex(fake);
        if (ports->currentText() != kFakePort) return fail("bench", "simulated COM42 is not selected");
        for (auto* b : bench->findChildren<QPushButton*>())
            if (!footprint(*b, "bench actions", 36)) return false;
        auto* refresh = bench->findChild<QPushButton*>("comRefresh");
        if (!refresh || !glyph(*refresh, "bench inline refresh", 30)) return fail("bench", "refresh glyph");
        if (!inspect(*bench, "bench") || calls.opens || calls.reads ||
            !captureWorkspace(window, data, directory, "workspace-bench-offline.png")) return false;
        auto* link = bench->findChild<QPushButton*>("comConnect");
        auto* confirm = bench->findChild<QCheckBox*>("comConfirm");
        if (!link || !confirm) return fail("bench", "controls missing");
        link->click();  // In-memory capability negotiation only; never press any motion control.
        for (int i = 0; i < 8 && !confirm->isEnabled(); ++i)
            QApplication::processEvents(QEventLoop::ExcludeUserInputEvents);
        if (!confirm->isEnabled() || link->property("omniRole") != "active" || !statusColor(*link, true))
            return fail("bench", "controller was not verified");
        confirm->setChecked(true);
        for (auto name : {"comScrewReverse", "comScrewForward", "comBeltReverse", "comBeltForward"}) {
            auto* b = bench->findChild<QPushButton*>(name);
            if (!b || !b->isVisible() || !b->isEnabled()) return fail("bench", name);
        }
        auto* mode = bench->findChild<QTabBar*>("comMode");
        auto* start = bench->findChild<QPushButton*>("comStart");
        auto* stop = bench->findChild<QPushButton*>("comCancel");
        if (!mode || !start || !stop || start->isEnabled() ||
            !captureWorkspace(window, data, directory, "workspace-bench.png")) return false;
        const QRect before(stop->mapTo(bench, QPoint()), stop->size());
        mode->setCurrentIndex(1);
        QApplication::processEvents(QEventLoop::ExcludeUserInputEvents);
        if (confirm->isChecked() || start->isEnabled() || !start->isVisible() ||
            QRect(stop->mapTo(bench, QPoint()), stop->size()) != before) return fail("bench", "mode interlock or stop moved");
        confirm->setChecked(true);
        if (!stop->isVisible() || !footprint(*start, "bench start", 36) || !footprint(*stop, "bench stop", 36)) return false;
        return start->isEnabled() && captureWorkspace(window, data, directory, "workspace-bench-sequence.png");
    }();
    QApplication::processEvents(QEventLoop::ExcludeUserInputEvents);
    const bool restored = layout->count() == 1 && layout->itemAt(0)->widget() == previous &&
        previous->isHidden() == wasHidden && selector->count() == oldCount && selector->currentIndex() == oldIndex &&
        placement.matches();
    std::printf("ui_bench scans=%d mock_opens=%d read_requests=%d motion_requests=%d restored=%d fake_port=%s\n",
                calls.scans, calls.opens, calls.reads, calls.motion, restored, kFakePort);
    return captured && restored && calls.scans > 0 && calls.opens == 1 && calls.reads >= 2 && !calls.motion;
}
#endif
}

bool verifyUiSurfaces(OmniNav& window, DataManager& data) {
    QComboBox modules;
    modules.addItems({"DataManager", "OpticalNavigation", "PunctureRobot"});
    QPushButton calibration, robot, missing;
    ModuleShortcuts::bind(&calibration, &modules, "OpticalNavigation", "Open calibration");
    ModuleShortcuts::bind(&robot, &modules, "PunctureRobot", "Open robot controls");
    ModuleShortcuts::bind(&missing, &modules, "Absent", "Not loaded");
    calibration.click();
    if (modules.currentIndex() != 1 || missing.isEnabled()) return fail("module shortcut", "target resolution");
    modules.setEnabled(false);
    robot.click();
    if (modules.currentIndex() != 1) return fail("module shortcut", "bypassed navigation lock");
    modules.setEnabled(true);
    robot.click();
    if (modules.currentIndex() != 2 || robot.isChecked()) return fail("module shortcut", "robot panel navigation");
    const auto checkWelcome = [](auto& page) {
        auto& ui = page.getUi();
        auto* detail = ui.centralwidget->template findChild<QLabel*>("moduleInformation");
        if (!detail || !detail->isHidden()) return false;
        ui.about_btn->click();
        const auto about = detail->text();
        if (detail->isHidden() || about.isEmpty()) return false;
        ui.acknowledgement_btn->click();
        if (detail->isHidden() || detail->text() == about || !detail->text().contains("VTK"))
            return false;
        ui.acknowledgement_btn->click();
        return detail->isHidden();
    };
    BaseModule welcome;
    ElectromagneticNavigation electromagnetic;
    if (!checkWelcome(welcome) || !checkWelcome(electromagnetic))
        return fail("welcome", "information actions did not show their own content");
    const auto directory = qEnvironmentVariable("OMNINAV_UI_PREVIEW_DIR");
    if (!directory.isEmpty() && !QDir().mkpath(directory)) return fail("workspace", "cannot create preview directory");
    if (!pointerAndKeyboardCues() || !verifyViewerRailInput() || !verifyTableAppearance(directory) ||
        !inspect(window, "workspace") || !inspect(*data.getCentralwidget(), "data") ||
        !workspaceControls(window, directory) || !formControls<Ui::BaseModuleClass>("base", directory) ||
        !formControls<Ui::ElectromagneticNavigationClass>("electromagnetic", directory) ||
        !formControls<Ui::OpticalNavigationClass>("optical", directory) ||
        !formControls<Ui::PunctureRobotClass>("robot", directory)) return false;

    auto* table = data.getUi().image_tw;
    QList<int> hidden;
    const auto restore = qScopeGuard([&] {
        for (int col : hidden) table->setColumnHidden(col, false);
    });
    if (!directory.isEmpty()) {
        for (int c = 0; c < table->columnCount(); ++c) {
            auto* header = table->horizontalHeaderItem(c);
            if (header && header->text().contains("path", Qt::CaseInsensitive) && !table->isColumnHidden(c)) {
                table->setColumnHidden(c, true);
                hidden << c;
            }
        }
    }
    if (!captureDataWorkspace(window, data, directory)) return false;
#ifdef OMNINAV_ENABLE_COM_EFFECTOR
    return verifyBench(window, data, directory);
#else
    std::puts("ui_bench=skipped (COM support disabled)");
    return true;
#endif
}
