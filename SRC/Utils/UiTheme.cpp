#include "UiTheme.h"
#include <QAbstractSpinBox>
#include <QApplication>
#include <QBoxLayout>
#include <QCheckBox>
#include <QColor>
#include <QComboBox>
#include <QFile>
#include <QFocusEvent>
#include <QHash>
#include <QIcon>
#include <QHeaderView>
#include <QImageReader>
#include <QLabel>
#include <QPainter>
#include <QPointer>
#include <QPushButton>
#include <QRegularExpression>
#include <QStyle>
#include <QScrollBar>
#include <QTableWidget>
#include <QTabBar>
#include <QTabWidget>
#include <QVariant>

namespace {
using UiTheme::Family;
constexpr UiTheme::Metrics kFamilies[] = {
    {"action", 36, 15, 22}, {"toolbar", 40, 15, 34}, {"palette", 44, 18, 38},
    {"viewport", 28, 10, 24}, {"inlineIcon", 36, 14, 30}, {"cell", 24, 9, 20},
    {"form", 32, 13, 20}, {"section", 30, 12, 18}
};
QString resolve(QString css) {
    css.replace("@purple@", "#4d4d73");
    css.replace("@wash@", "rgba(77,77,115,136)");
    css.replace("@primaryGlass@", "qlineargradient(x1:0,y1:0,x2:0,y2:1,"
        "stop:0 #73738e,stop:0.18 #4d4d73,stop:0.82 #4d4d73,stop:1 #60607e)");
    // The broad middle band is the original translucent button, not a new opaque purple.
    css.replace("@glass@", "qlineargradient(x1:0,y1:0,x2:0,y2:1,"
        "stop:0 rgba(165,165,183,140),stop:0.16 rgba(77,77,115,136),"
        "stop:0.82 rgba(77,77,115,136),stop:1 rgba(113,113,137,145))");
    for (const auto& family : kFamilies)
        css.replace("@" + QString::fromLatin1(family.name) + "Radius@", QString::number(family.radius) + "px");
    return css;
}
QString load(const char* path) {
    QFile file(QString::fromLatin1(path));
    if (!file.open(QIODevice::ReadOnly)) {
        qWarning("Missing interface resource: %s", path);
        return {};
    }
    return resolve(QString::fromUtf8(file.readAll()));
}
const QString& buttons() {
    static const QString css = load(":/OmniTheme/buttons.qss");
    return css;
}
struct GlyphSet { QIcon normal, hover, pressed; };

struct GlyphCache final : QObject {
    using QObject::QObject;
    QHash<QString, GlyphSet> icons;

    void refresh(QPushButton* button) const {
        const auto it = icons.constFind(button->property("omniGlyphKey").toString());
        if (it == icons.cend()) return;
        const bool quiet = button->isEnabled() && button->property("omniIconOnly").toBool();
        const auto& icon = quiet && button->isDown() ? it->pressed :
            quiet && button->property("omniPointerOver").toBool() ? it->hover : it->normal;
        if (button->icon().cacheKey() != icon.cacheKey()) button->setIcon(icon);
    }
    void attach(QPushButton* button) {
        button->setProperty("omniIconOnly", true);
        button->setFlat(true);
        button->installEventFilter(this);
        connect(button, &QPushButton::pressed, this, [this, button] { refresh(button); });
        connect(button, &QPushButton::released, this, [this, button] { refresh(button); });
    }
    bool eventFilter(QObject* object, QEvent* event) override {
        auto* button = qobject_cast<QPushButton*>(object);
        if (!button) return false;
        switch (event->type()) {
        case QEvent::Enter: case QEvent::Leave: case QEvent::Hide:
            button->setProperty("omniPointerOver", event->type() == QEvent::Enter);
            refresh(button);
            break;
        case QEvent::EnabledChange:
            refresh(button);
            break;
        case QEvent::FocusIn: case QEvent::FocusOut: case QEvent::MouseButtonPress: case QEvent::KeyPress: {
            const auto reason = event->type() == QEvent::FocusIn ?
                static_cast<QFocusEvent*>(event)->reason() : Qt::OtherFocusReason;
            const bool visible = reason == Qt::TabFocusReason || reason == Qt::BacktabFocusReason ||
                                 reason == Qt::ShortcutFocusReason || (event->type() == QEvent::KeyPress && button->hasFocus());
            if (button->property("omniKeyFocus").toBool() != visible) {
                button->setProperty("omniKeyFocus", visible);
                button->style()->unpolish(button);
                button->style()->polish(button);
                button->update();
            }
            break;
        }
        default: break;
        }
        return false;  // Observes appearance only; Qt retains ownership of every input event.
    }
};
GlyphCache& glyphCache() {
    static QPointer<GlyphCache> cache;
    if (!cache) cache = new GlyphCache(qApp);
    return *cache;
}
QPixmap pointerArt(const QPixmap& original, int lift, int inset) {
    QPixmap result(original.size());
    result.fill(Qt::transparent);
    QPainter p(&result);
    p.setRenderHint(QPainter::SmoothPixmapTransform);
    p.drawPixmap(result.rect().adjusted(inset,inset,-inset,-inset), original, original.rect());
    p.setCompositionMode(QPainter::CompositionMode_SourceAtop);
    p.fillRect(result.rect(), QColor(255,255,255,lift));
    return result;
}
bool within(const QWidget* widget, const char* objectName) {
    for (const auto* w = widget; w; w = w->parentWidget())
        if (w->objectName() == QLatin1String(objectName)) return true;
    return false;
}
Family buttonFamily(const QWidget* w) {
    if (within(w, "manu_widget")) return Family::Toolbar;
    if (within(w, "operation_box")) return Family::Palette;
    if (within(w, "editWidget_box")) return Family::Viewport;
    return Family::Action;
}
QImage trimArt(const QImage& original, bool& darkArt) {
    const auto image = original.convertToFormat(QImage::Format_ARGB32);
    int left = image.width(), right = -1, top = image.height(), bottom = -1;
    int solid = 0, dark = 0;
    for (int y = 0; y < image.height(); ++y) {
        const auto* row = reinterpret_cast<const QRgb*>(image.constScanLine(y));
        for (int x = 0; x < image.width(); ++x) {
            if (!qAlpha(row[x])) continue;
            if (qAlpha(row[x]) > 128) { ++solid; dark += qGray(row[x]) < 40; }
            left = qMin(left, x); right = qMax(right, x);
            top = qMin(top, y); bottom = qMax(bottom, y);
        }
    }
    darkArt = solid && dark * 4 >= 3 * solid;
    return right < left ? QImage() : image.copy(left, top, right-left+1, bottom-top+1);
}
}

namespace UiTheme {
const Metrics& metrics(Family family) { return kFamilies[static_cast<int>(family)]; }
void sizing(QWidget* w, Family family) {
    const auto& m = metrics(family);
    const auto previous = w->property("omniFamily");
    if (previous.toString() == QLatin1String(m.name)) return;
    w->setProperty("omniFamily", QString::fromLatin1(m.name));
    const bool square = qobject_cast<QPushButton*>(w) &&
        (family == Family::Toolbar || family == Family::Viewport || family == Family::InlineIcon);
    if (square) w->setFixedSize(m.height, m.height);
    else w->setFixedHeight(m.height);
    if (auto* button = qobject_cast<QAbstractButton*>(w)) button->setIconSize({m.icon, m.icon});
    if (previous.isValid()) { w->style()->unpolish(w); w->style()->polish(w); w->update(); }
}
void caption(QLabel* label) {
    if (!label) return;
    static const QString css = resolve("QLabel {background:@wash@; color:white; border:1px solid rgba(255,255,255,42); "
                                      "border-radius:@formRadius@; padding:1px 5px;}");
    sizing(label, Family::Form);
    label->setAlignment(Qt::AlignCenter);
    label->setStyleSheet(css);
}
const QString& fields() {
    static const QString css = load(":/OmniTheme/fields.qss");
    return css;
}
const QString& rails() {
    static const QString css = load(":/OmniTheme/rails.qss");
    return css;
}
const QString& bench() {
    static const QString css = load(":/OmniTheme/bench.qss");
    return css;
}
void install(QApplication& app) {
    app.setStyleSheet(buttons() + fields() +
        "QToolTip { color:white; background:#323232; border:1px solid #888888; padding:4px; }");
}
void glyph(QPushButton* b, const QString& resource) {
    auto& cache = glyphCache();
    const auto logical = b->iconSize().expandedTo({1,1});
    const bool direction = resource == ":/OmniTheme/left.svg" || resource == ":/OmniTheme/right.svg";
    if (direction) b->setProperty("omniDirectionArt", resource);
    const bool darkOnGreen = direction && b->property("omniRole").toString() == "active";
    const bool quiet = b->property("omniIconOnly").toBool();
    const bool inkOnly = b->property("omniFamily").toString() == "palette";
    const auto key = QString("%1:%2x%3:%4:%5:%6").arg(resource).arg(logical.width()).arg(logical.height()).arg(darkOnGreen).arg(quiet).arg(inkOnly);
    if (!cache.icons.contains(key)) {
        GlyphSet art;
        bool dark = false;
        QImageReader reader(resource);
        const bool vector = resource.endsWith(".svg");
        if (vector) reader.setScaledSize(reader.size().scaled(192,192,Qt::KeepAspectRatio));
        const auto raw = reader.read();
        const QImage source = vector && !inkOnly ? raw : trimArt(raw, dark);
        if (source.isNull()) { qWarning("Missing action glyph: %s", qPrintable(resource)); return; }
        // Keep the original per-tool RGB and build crisp device-pixel sizes only once.
        for (const int quarters : {4, 5, 6, 8, 12}) {
            const QSize size((logical.width() * quarters + 2) / 4, (logical.height() * quarters + 2) / 4);
            const int rim = dark && !inkOnly ? qMax(1, quarters / 4) : 0;
            const auto scaled = source.scaled(size - QSize(2 * rim, 2 * rim), Qt::KeepAspectRatio, Qt::SmoothTransformation);
            const QPoint center((size.width() - scaled.width()) / 2, (size.height() - scaled.height()) / 2);
            for (const auto mode : {QIcon::Normal, QIcon::Disabled}) {
                QPixmap mask(size);
                mask.fill(Qt::transparent);
                QPainter painter(&mask);
                if (dark && !inkOnly && mode == QIcon::Normal) {
                    // A narrow silver edge separates the original black artwork from charcoal.
                    auto edge = scaled.convertToFormat(QImage::Format_ARGB32_Premultiplied);
                    QPainter tint(&edge);
                    tint.setCompositionMode(QPainter::CompositionMode_SourceIn);
                    tint.fillRect(edge.rect(), QColor(230,230,234,90));
                    tint.end();
                    for (const auto delta : {QPoint(-rim,0), QPoint(rim,0), QPoint(0,-rim), QPoint(0,rim)})
                        painter.drawImage(center + delta, edge);
                }
                painter.drawImage(center, scaled);
                if (inkOnly || mode == QIcon::Disabled || darkOnGreen) {
                    painter.setCompositionMode(QPainter::CompositionMode_SourceIn);
                    painter.fillRect(mask.rect(), inkOnly ? QColor(0,0,0,mode == QIcon::Disabled ? 130 : 255) :
                        mode == QIcon::Disabled ? QColor(153,153,160) : QColor(16,41,26));
                }
                painter.end();
                art.normal.addPixmap(mask, mode);
                if (quiet && mode == QIcon::Normal) {
                    art.hover.addPixmap(pointerArt(mask, dark ? 165 : 120, 0));
                    art.pressed.addPixmap(pointerArt(mask, dark ? 210 : 165, qMax(1, quarters/4)));
                }
            }
        }
        cache.icons.insert(key, art);
    }
    b->setProperty("omniGlyphKey", key);
    cache.refresh(b);
}
void button(QPushButton* b, Role role) {
    if (!b) return;
    if (!b->property("omniFamily").isValid()) sizing(b, buttonFamily(b));
    const auto family = b->property("omniFamily").toString();
    if (role == Role::Icon && (family == "viewport" || family == "toolbar" || family == "cell") &&
        !b->property("omniIconOnly").toBool()) glyphCache().attach(b);
    if (!b->property("omniRole").isValid()) {
        static const QRegularExpression image("image\\s*:\\s*url\\((:[^)]+)\\)");
        const auto match = image.match(b->styleSheet());
        if (match.hasMatch()) glyph(b, match.captured(1));
    }
    static const char* const names[] = {"normal", "primary", "active", "pending", "danger", "icon"};
    const QString name = QString::fromLatin1(names[static_cast<int>(role)]);
    const bool changed = b->property("omniRole").toString() != name;
    if (changed) b->setProperty("omniRole", name);
    if (changed && b->property("omniDirectionArt").isValid()) glyph(b, b->property("omniDirectionArt").toString());
    if (b->styleSheet() != buttons()) b->setStyleSheet(buttons());
    else if (changed) {
        b->style()->unpolish(b);
        b->style()->polish(b);
        b->update();
    }
}
void connection(QPushButton* b, Link state) {
    if (!b) return;
    if (!b->property("omniConnection").toBool()) b->setProperty("omniConnection", true);
    button(b, state == Link::Online ? Role::Active : state == Link::Checking ? Role::Pending : Role::Normal);
}
void field(QWidget* widget) {
    if ((qobject_cast<QComboBox*>(widget) || qobject_cast<QAbstractSpinBox*>(widget)) &&
        !widget->property("omniFamily").isValid())
        sizing(widget, within(widget, "manu_widget") ? Family::Toolbar : Family::Form);
    if (!widget) return;
    if (widget->property("omniPriorTip").isValid()) {
        widget->setToolTip(widget->property("omniPriorTip").toString());
        widget->setProperty("omniPriorTip", QVariant());
    }
    if (widget->styleSheet() != fields()) widget->setStyleSheet(fields());
}
void field(QWidget* widget, Family family) { sizing(widget, family); field(widget); }
void controls(QWidget* parent) {
    // Touching rounded bevels read as a single button on the welcome pages.
    for (auto* stack : parent->findChildren<QVBoxLayout*>()) {
        if (stack->spacing() != 0) continue;
        for (int i = 1; i < stack->count(); ++i) {
            if (qobject_cast<QPushButton*>(stack->itemAt(i-1)->widget()) &&
                qobject_cast<QPushButton*>(stack->itemAt(i)->widget())) {
                stack->setSpacing(4);
                break;
            }
        }
    }
    for (auto* b : parent->findChildren<QPushButton*>()) {
        if (b->objectName().startsWith("color3D_btn_") || b->property("omniRole") == "swatch") continue;
        const auto label = b->text().trimmed();
        const bool icon = label.isEmpty();
        if (b->text() != label) b->setText(label);
        const auto key = b->objectName().section('_', 0, 0);
        const bool dataAction = key == "add" || key == "delete" || key == "export";
        if (dataAction) b->setProperty("omniDataAction", true);
        button(b, icon ? Role::Icon : b->objectName().startsWith("delete_") ? Role::Danger : Role::Normal);
        if (dataAction) glyph(b, QString(":/DataManager/%1.png").arg(key));
        if (icon && b->accessibleName().isEmpty()) {
            QString action = b->toolTip();
            if (action.isEmpty()) action = b->objectName().section("_btn", 0, 0).replace('_', ' ');
            b->setAccessibleName(action);
            if (b->toolTip().isEmpty()) b->setToolTip(action);
        }
    }
    for (auto* w : parent->findChildren<QComboBox*>()) field(w);
    for (auto* w : parent->findChildren<QAbstractSpinBox*>()) field(w);
    for (auto* w : parent->findChildren<QCheckBox*>()) field(w);
    for (auto* w : parent->findChildren<QTabWidget*>()) w->setTabShape(QTabWidget::Rounded);
    for (auto* w : parent->findChildren<QTabBar*>()) field(w);
    for (auto* w : parent->findChildren<QTableWidget*>()) {
        w->setAlternatingRowColors(true);
        w->setStyleSheet(fields());
        auto* rows = w->verticalHeader();
        const int height = metrics(Family::Cell).height + 8;
        rows->setMinimumSectionSize(qMax(rows->minimumSectionSize(), height));
        rows->setDefaultSectionSize(qMax(rows->defaultSectionSize(), height));
    }
    for (auto* w : parent->findChildren<QScrollBar*>()) w->setStyleSheet(rails());
}
void swatch(QPushButton* b, const QColor& color) {
    // A style change must never substitute a theme colour for a data colour.
    const auto family = b->objectName().startsWith("color3D_btn_") ? Family::Form : Family::Cell;
    sizing(b, family);
    b->setProperty("omniRole", "swatch");
    b->setAccessibleName("Choose colour");
    b->setStyleSheet(QStringLiteral(
        "QPushButton {background:%1; border:1px solid #999999; border-top-color:#d4d4d4; border-radius:%2px; padding:0;}"
        "QPushButton:hover,QPushButton:focus {border:2px solid white;}")
        .arg(color.name()).arg(metrics(family).radius));
}
void visibility(QPushButton* b, bool visible) {
    sizing(b, Family::Cell);
    b->setFixedWidth(metrics(Family::Cell).height);
    button(b, Role::Icon);
    glyph(b, visible ? ":/DataManager/visible.png" : ":/DataManager/unvisible.png");
    b->setToolTip(visible ? "Hide item" : "Show item");
    b->setAccessibleName(b->toolTip());
}
void tracking(QComboBox* combo, bool visible) {
    static const QString seen = fields() + "QComboBox {color:#a5e2c7; border-color:#619c85;}";
    static const QString missing = fields() + "QComboBox {color:#ffbdc9; border-color:#ba7284;}";
    const auto& sheet = visible ? seen : missing;
    if (combo->styleSheet() == sheet) return;
    if (!combo->property("omniPriorTip").isValid()) combo->setProperty("omniPriorTip", combo->toolTip());
    combo->setStyleSheet(sheet);
    combo->setToolTip(visible ? "Selected tool: visible" : "Selected tool: not visible");
}
}
