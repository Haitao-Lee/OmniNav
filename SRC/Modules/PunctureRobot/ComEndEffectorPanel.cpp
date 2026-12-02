#include "ComEndEffectorWidget.h"
#include "ComEndEffectorHold.h"
#include "UiTheme.h"

#include <QCheckBox>
#include <QComboBox>
#include <QCoreApplication>
#include <QEvent>
#include <QFrame>
#include <QGridLayout>
#include <QLabel>
#include <QLineEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QResizeEvent>
#include <QScrollArea>
#include <QScrollBar>
#include <QSpinBox>
#include <QStackedLayout>
#include <QStackedWidget>
#include <QSignalBlocker>
#include <QTabBar>
#include <QStyle>
#include <QStyleOptionSpinBox>
#include <QToolButton>
#include <QVBoxLayout>

namespace {
constexpr int kGutter = 8;
constexpr int kColumnGap = 6;
struct Parameter { const char* key; const char* label; int low, high, initial; const char* suffix; };
constexpr Parameter kParameters[] = {
    {"screw_mm", "First screw stop", 1, 150, 150, " mm"},
    {"retract_mm", "Retract / cycle", 1, 150, 20, " mm"},
    {"belt_steps", "Belt stroke", 1, 10666, 10400, " pulses"},
    {"cycles", "Belt cycles", 1, 3, 3, ""},
    {"delay_ms", "Start delay", 0, 10000, 3000, " ms"},
    {"pause_ms", "Stage pause", 0, 10000, 500, " ms"},
};
QLabel* label(QWidget* parent, const QString& text, const char* kind) {
    auto* l = new QLabel(text, parent);
    l->setTextFormat(Qt::PlainText);
    l->setProperty("ink", kind);
    return l;
}
void changeText(QLabel* l, const QString& s) { if (l->text() != s) l->setText(s); }
QString maxJog(bool screw) {
    const double travel = screw ? static_cast<double>(COM_JOG_SCREW_STEPS) / 400.0 :
                                  static_cast<double>(COM_JOG_BELT_STEPS) * 60.0 / 3200.0;
    return QString::number(travel, 'f', 2);
}
void tone(QWidget* w, const char* value) {
    if (w->property("tone").toString() == QLatin1String(value)) return;
    w->setProperty("tone", QString::fromLatin1(value));
    w->style()->unpolish(w);
    w->style()->polish(w);
    w->update();
}
QVBoxLayout* card(QWidget* parent, QFrame*& frame) {
    frame = new QFrame(parent);
    frame->setProperty("panel", true);
    frame->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Maximum);
    auto* layout = new QVBoxLayout(frame);
    layout->setContentsMargins(11, 8, 11, 10);
    layout->setSpacing(6);
    return layout;
}
void reserveWhenHidden(QWidget* widget) {
    auto policy = widget->sizePolicy();
    policy.setRetainSizeWhenHidden(true);
    widget->setSizePolicy(policy);
}
int fullValueWidth(QSpinBox* box) {
    box->ensurePolished();
    const auto* edit = box->findChild<QLineEdit*>();
    if (!edit) return box->minimumSizeHint().width();
    QStyleOptionSpinBox opt;
    opt.initFrom(box);
    opt.frame = box->hasFrame();
    opt.buttonSymbols = box->buttonSymbols();
    opt.rect = QRect(0, 0, 512, box->sizeHint().height());
    const auto field = box->style()->subControlRect(QStyle::CC_SpinBox, &opt, QStyle::SC_SpinBoxEditField, box);
    const auto margins = edit->contentsMargins() + edit->textMargins();
    const QString text = box->prefix() + QString::number(box->maximum()) + box->suffix();
    // The native line edit reserves two pixels at each end for the caret.
    return qMax(box->minimumSizeHint().width(), edit->fontMetrics().horizontalAdvance(text) +
        opt.rect.width() - field.width() + margins.left() + margins.right() + 6);
}
QPushButton* action(QWidget* parent, const QString& name, const QString& text, UiTheme::Role role,
                    UiTheme::Family family = UiTheme::Family::Action) {
    auto* b = new QPushButton(text, parent);
    b->setObjectName(name);
    b->setAutoDefault(false);
    b->setDefault(false);
    UiTheme::sizing(b, family);
    UiTheme::button(b, role);
    return b;
}
}

QSize ComEndEffectorWidget::minimumSizeHint() const {
    // The wide form's current row width must not prevent switching to the narrow form.
    return {250, 285};
}

void ComEndEffectorWidget::buildPanel() {
    setObjectName("comBench");
    setAccessibleName("Dual-axis end effector bench");
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    setStyleSheet(UiTheme::bench());
    auto* page = new QVBoxLayout(this);
    page->setSizeConstraint(QLayout::SetNoConstraint);
    page->setContentsMargins(0, 0, 0, 0);
    page->setSpacing(0);

    auto* head = new QFrame(this);
    head->setObjectName("benchHead");
    auto* header = new QHBoxLayout(head);
    header->setContentsMargins(kGutter + 3, 3, kGutter + 3, 4);
    header->setSpacing(6);
    m_badge = label(head, {}, "badge");
    m_badge->setObjectName("comBadge");
    m_badge->setFixedSize(8, 8);
    header->addWidget(m_badge, 0, Qt::AlignVCenter);
    m_status = label(head, "Disconnected", "status");
    m_status->setWordWrap(true);
    m_status->setObjectName("comStatus");
    header->addWidget(m_status, 1);

    m_scroll = new QScrollArea(this);
    m_scroll->setObjectName("comScroll");
    m_scroll->setFrameShape(QFrame::NoFrame);
    m_scroll->setWidgetResizable(true);
    m_scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_scroll->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Ignored);
    auto* body = new QWidget;
    body->setObjectName("benchBody");
    auto* contents = new QVBoxLayout(body);
    contents->setContentsMargins(0, 0, 0, 0);
    contents->setSpacing(0);
    contents->setSizeConstraint(QLayout::SetMinAndMaxSize);
    m_cards = new QGridLayout;
    m_cards->setContentsMargins(kGutter, 4, kGutter, kGutter);
    m_cards->setSpacing(7);
    m_cards->setAlignment(Qt::AlignTop);
    contents->addLayout(m_cards);
    contents->addStretch(1);
    auto* connection = new QFrame(this);
    connection->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    connection->setObjectName("comLinkBar");
    auto* link = new QHBoxLayout(connection);
    link->setContentsMargins(kGutter, 7, kGutter, 7);
    link->setSpacing(kColumnGap);
    m_ports = new QComboBox(connection);
    m_ports->setObjectName("comPort");
    m_ports->setAccessibleName("Controller serial port");
    m_ports->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    m_ports->setMinimumContentsLength(6);
    m_ports->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    UiTheme::field(m_ports, UiTheme::Family::Action);
    m_refresh = action(connection, "comRefresh", {}, UiTheme::Role::Icon, UiTheme::Family::InlineIcon);
    UiTheme::glyph(m_refresh, ":/OmniTheme/refresh.svg");
    m_refresh->setAccessibleName("Refresh ports");
    m_refresh->setToolTip("Refresh ports");
    m_connect = action(connection, "comConnect", "Connect", UiTheme::Role::Normal);
    m_connect->ensurePolished();
    m_connect->setMinimumWidth(m_connect->fontMetrics().horizontalAdvance("Disconnect") + 18);
    link->addWidget(m_ports, 1);
    link->addWidget(m_refresh);
    link->addWidget(m_connect);
    page->addWidget(connection);

    auto* controls = new QFrame(this);
    controls->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    controls->setObjectName("comCommands");
    auto* group = new QVBoxLayout(controls);
    group->setContentsMargins(kGutter, 6, kGutter, 4);
    group->setSpacing(6);
    m_mode = new QTabBar(controls);
    m_mode->setObjectName("comMode");
    m_mode->setAccessibleName("Motion mode");
    m_mode->setDrawBase(false);
    m_mode->setExpanding(true);
    m_mode->addTab("Manual jog");
    m_mode->addTab("Sequence");
    m_mode->setTabToolTip(0, "Move only one axis while holding its direction button.");
    m_mode->setTabToolTip(1, "Review and start the full multi-axis sequence.");
    UiTheme::field(m_mode);
    group->addWidget(m_mode);
    auto* surface = new QFrame(controls);
    surface->setProperty("panel", true);
    group->addWidget(surface);
    auto* commands = new QVBoxLayout(surface);
    commands->setContentsMargins(8, 6, 8, 7);
    commands->setSpacing(5);
    auto* gate = new QWidget(surface);
    m_confirmationRow = new QStackedLayout(gate);
    m_confirmationRow->setContentsMargins(0, 0, 0, 0);
    m_confirm = new QCheckBox("Setup, travel and cut-off checked", gate);
    m_confirm->setToolTip("Verify both starting positions, directions, available travel and an independent motor power cut-off before each move.");
    m_confirm->setAccessibleDescription(m_confirm->toolTip());
    m_confirm->setObjectName("comConfirm");
    UiTheme::field(m_confirm);
    m_commandHint = label(gate, "Release to stop", "caption");
    m_confirmationRow->addWidget(m_confirm);
    m_confirmationRow->addWidget(m_commandHint);
    m_confirm->ensurePolished();
    m_commandHint->ensurePolished();
    gate->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    gate->setFixedHeight(qMax(m_confirm->sizeHint().height(), m_commandHint->sizeHint().height()) + 2);
    commands->addWidget(gate);
    // Keep the same physical grid (including the Stop column) in both modes.
    m_commandDeck = new QWidget(surface);
    auto* jogGrid = m_commandGrid = new QGridLayout(m_commandDeck);
    jogGrid->setContentsMargins(0, 0, 0, 0);
    jogGrid->setHorizontalSpacing(kColumnGap);
    jogGrid->setVerticalSpacing(5);
    for (int i = 0; i < 4; ++i) {
        const auto axis = i < 2 ? "Screw" : "Belt";
        const auto direction = i % 2 ? "Forward" : "Reverse";
        if (i % 2 == 0) {
            auto* meta = m_axisLabels[i/2] = new QWidget(m_commandDeck);
            auto* lines = new QVBoxLayout(meta);
            lines->setContentsMargins(0, 0, 0, 0);
            lines->setSpacing(0);
            auto* name = label(meta, axis, "section");
            auto* cap = label(meta, QStringLiteral("\u2264 %1 mm").arg(maxJog(i == 0)), "limit");
            cap->setToolTip(QString("Maximum %1 travel per press (estimated from pulses).").arg(QString(axis).toLower()));
            cap->setAccessibleName(QString("%1 limit per press: %2 mm").arg(axis, maxJog(i == 0)));
            lines->addWidget(name);
            lines->addWidget(cap);
            reserveWhenHidden(meta);
        }
        const auto name = QString("com%1%2").arg(axis, direction);
        auto* b = m_jogButtons[i] = action(m_commandDeck, name, direction, UiTheme::Role::Normal);
        reserveWhenHidden(b);
        b->setAutoRepeat(false);
        b->setFocusPolicy(Qt::ClickFocus);
        b->setAccessibleName(QString("Jog %1 %2").arg(axis, direction));
        b->setToolTip(QString("Hold to jog %1 %2; release to stop. Limit per press: %3 mm (from pulses).")
            .arg(QString(axis).toLower(), QString(direction).toLower(), maxJog(i < 2)));
        b->setIconSize({13, 19});
        UiTheme::glyph(b, i % 2 ? ":/OmniTheme/right.svg" : ":/OmniTheme/left.svg");
        if (i % 2) b->setLayoutDirection(Qt::RightToLeft);
    }
    m_reviewPage = new QWidget(m_commandDeck);
    m_reviewPage->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Ignored);
    auto* reviewLayout = new QStackedLayout(m_reviewPage);
    reviewLayout->setContentsMargins(0, 0, 0, 0);
    m_planSummary = new QWidget(m_reviewPage);
    auto* preview = new QGridLayout(m_planSummary);
    preview->setContentsMargins(0, 1, 0, 1);
    preview->setHorizontalSpacing(kColumnGap);
    preview->setVerticalSpacing(4);
    preview->setAlignment(Qt::AlignVCenter);
    preview->setColumnStretch(1, 1);
    auto plannedValue = [&](const char* caption, int row) {
        preview->addWidget(label(m_planSummary, caption, "caption"), row, 0);
        auto* value = label(m_planSummary, {}, "value");
        value->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        value->setAccessibleName(caption);
        preview->addWidget(value, row, 1);
        return value;
    };
    m_planStops = plannedValue("Screw stops", 0);
    m_planStroke = plannedValue("Belt each way", 1);
    reviewLayout->addWidget(m_planSummary);
    m_plan = label(m_reviewPage, {}, "preview");
    m_plan->setObjectName("comPreview");
    m_plan->setWordWrap(true);
    reviewLayout->addWidget(m_plan);
    m_actionRule = new QFrame(m_commandDeck);
    m_actionRule->setProperty("rule", true);
    m_actionRule->setFixedHeight(1);
    m_primaryAction = new QStackedWidget(m_commandDeck);
    m_primaryAction->setFrameShape(QFrame::NoFrame);
    m_jogHelp = label(m_primaryAction, "Hold to move", "muted");
    m_jogHelp->setObjectName("comJogCue");
    m_jogHelp->setAlignment(Qt::AlignVCenter | Qt::AlignLeft);
    m_primaryAction->addWidget(m_jogHelp);
    m_start = action(m_primaryAction, "comStart", "Start sequence", UiTheme::Role::Primary);
    m_primaryAction->addWidget(m_start);
    m_cancel = action(m_commandDeck, "comCancel", "Stop", UiTheme::Role::Danger);
    UiTheme::glyph(m_start, ":/OmniTheme/play.svg");
    UiTheme::glyph(m_cancel, ":/OmniTheme/stop.svg");
    m_cancel->setAccessibleName("Stop end effector motion");
    m_cancel->setToolTip("Withdraw this start or request a stop. This does not cut motor power.");
    m_primaryAction->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    m_primaryAction->setFixedHeight(UiTheme::metrics(UiTheme::Family::Action).height);
    commands->addWidget(m_commandDeck);
    page->addWidget(controls);
    page->addWidget(head);  // Longer status messages never displace the stop button above them.
    m_ackRow = new QWidget(this);
    auto* acknowledge = new QHBoxLayout(m_ackRow);
    acknowledge->setContentsMargins(kGutter, 0, kGutter, 1);
    m_ackStop = action(m_ackRow, "comAcknowledgeStop", "I verified power off and stop", UiTheme::Role::Pending);
    m_ackStop->setToolTip("Local acknowledgement only. This does not send a stop command.");
    acknowledge->addWidget(m_ackStop);
    m_ackRow->hide();
    page->addWidget(m_ackRow);
    m_hold = new ComEndEffectorHold(m_jogButtons, this);

    QFrame* sequence;
    auto* plan = card(body, sequence);
    m_sequence = sequence;
    m_settings = new QToolButton(sequence);
    m_settings->setObjectName("comSettings");
    UiTheme::sizing(m_settings, UiTheme::Family::Section);
    m_settings->setText("Sequence settings");
    m_settings->setCheckable(true);
    m_settings->setChecked(true);
    m_settings->setArrowType(Qt::DownArrow);
    m_settings->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    m_settings->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    plan->addWidget(m_settings);
    m_editor = new QWidget(sequence);
    m_editor->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    m_inputs = new QGridLayout(m_editor);
    m_inputs->setContentsMargins(0, 0, 0, 0);
    m_inputs->setHorizontalSpacing(8);
    m_inputs->setVerticalSpacing(4);
    for (unsigned i = 0; i < m_parameters.size(); ++i) {
        const auto& p = kParameters[i];
        auto* caption = m_captions[i] = label(m_editor, p.label, "caption");
        auto* box = m_parameters[i] = new QSpinBox(m_editor);
        box->setObjectName(p.key);
        box->setAccessibleName(p.label);
        box->setRange(p.low, p.high);
        box->setValue(p.initial);
        box->setSuffix(p.suffix);
        box->setKeyboardTracking(false);
        box->setFocusPolicy(Qt::StrongFocus);
        box->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        UiTheme::field(box);
        caption->setBuddy(box);
        connect(box, QOverload<int>::of(&QSpinBox::valueChanged), this, [this] {
            m_confirm->setChecked(false);
            updatePlan();
        });
        box->installEventFilter(this);
    }
    plan->addWidget(m_editor);
    connect(m_settings, &QToolButton::toggled, this, [this](bool open) {
        m_settings->setArrowType(open ? Qt::DownArrow : Qt::RightArrow);
        m_editor->setVisible(open);
    });
    QFrame* feedback;
    auto* live = card(body, feedback);
    m_feedback = feedback;
    auto* title = label(feedback, "Feedback", "section");
    title->setObjectName("comFeedbackTitle");
    live->addWidget(title);
    auto metric = [&](const char* text, const char* id, QLabel** captionOut = nullptr) {
        auto* row = new QWidget(feedback);
        auto* pair = new QHBoxLayout(row);
        pair->setContentsMargins(0, 0, 0, 0);
        pair->setSpacing(kColumnGap);
        auto* caption = label(row, text, "caption");
        if (captionOut) *captionOut = caption;
        pair->addWidget(caption);
        auto* value = label(row, "--", "value");
        value->setObjectName(id);
        value->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        pair->addWidget(value, 1);
        row->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        live->addWidget(row);
        return value;
    };
    m_cycle = metric("Cycle", "comCycle");
    m_axis = metric("Active axis", "comAxis");
    m_divider = new QFrame(feedback);
    m_divider->setProperty("rule", true);
    m_divider->setFixedHeight(1);
    live->addWidget(m_divider);
    m_screw = metric("Screw travel", "comScrew", &m_screwCaption);
    m_belt = metric("Belt travel", "comBelt", &m_beltCaption);
    m_progress = label(feedback, "Segment pulses: --", "caption");
    m_progress->setObjectName("comProgress");
    live->addWidget(m_progress);
    m_meter = new QProgressBar(feedback);
    m_meter->setAccessibleName("Completed pulses in this segment");
    m_meter->setTextVisible(false);
    m_meter->setFixedHeight(5);
    live->addWidget(m_meter);
    m_reference = label(feedback, {}, "muted");
    m_reference->setObjectName("comReference");
    m_reference->setWordWrap(true);
    live->addWidget(m_reference);
    m_scroll->setWidget(body);
    page->addWidget(m_scroll, 1);

    connect(m_ports, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this] {
        m_ports->setToolTip(m_ports->currentData(Qt::ToolTipRole).toString());
        updateButtons();
    });
    clearReadout();
    badge("Offline", "neutral");
    connect(m_mode, &QTabBar::currentChanged, this, [this](int tab) {
        if (navigationLocked() || (!tab && m_capsKnown && !m_hasJog)) {
            QSignalBlocker block(m_mode);
            m_mode->setCurrentIndex(m_manualMode ? 0 : 1);
            return;
        }
        setManualMode(tab == 0);
    });
    setManualMode(true);
    reflow(width());
}

void ComEndEffectorWidget::setManualMode(bool manual) {
    m_manualMode = manual;
    const int tab = manual ? 0 : 1;
    QSignalBlocker block(m_mode);
    m_mode->setCurrentIndex(tab);
    for (auto* label : m_axisLabels) label->setVisible(manual);
    for (auto* button : m_jogButtons) button->setVisible(manual);
    m_reviewPage->setVisible(!manual);
    m_primaryAction->setCurrentIndex(tab);
    m_confirm->setChecked(false);
    m_confirm->setText(manual ? "Clearance and cut-off OK" : "Start, direction, travel OK");
    m_sequence->setVisible(!manual);
    updateButtons();
    m_scroll->verticalScrollBar()->setValue(0);
}

void ComEndEffectorWidget::resizeEvent(QResizeEvent* event) {
    QWidget::resizeEvent(event);
    if (event->size().width() != event->oldSize().width()) reflow(event->size().width());
}

bool ComEndEffectorWidget::eventFilter(QObject* obj, QEvent* event) {
    if ((event->type() == QEvent::FontChange || event->type() == QEvent::StyleChange ||
         event->type() == QEvent::ScreenChangeInternal) && qobject_cast<QSpinBox*>(obj) && !m_measureInputs) {
        m_measureInputs = true;
        QTimer::singleShot(0, this, [this] { reflow(width()); });
    }
    if (event->type() == QEvent::FocusIn) {
        if (auto* field = qobject_cast<QSpinBox*>(obj)) {
            // Qt normally scrolls only the editing caret into view, not the field and its arrows.
            const auto center = field->mapTo(m_scroll->widget(), field->rect().center());
            m_scroll->ensureVisible(center.x(), center.y(), 0, (field->height() + 1) / 2 + 4);
        }
    }
    if (event->type() == QEvent::Wheel && qobject_cast<QSpinBox*>(obj) && !static_cast<QWidget*>(obj)->hasFocus()) {
        QCoreApplication::sendEvent(m_scroll->viewport(), event);
        return true;  // Scrolling the page must not change an unselected motion parameter.
    }
    return QWidget::eventFilter(obj, event);
}

void ComEndEffectorWidget::arrangeJog(bool stacked) {
    const int lastColumn = stacked ? 1 : 2;
    const int rows = stacked ? 4 : 2;
    // Removing layout items keeps each button and its live hold on the same widget.
    while (auto* item = m_commandGrid->takeAt(0)) delete item;
    m_commandGrid->setColumnMinimumWidth(0, stacked ? 0 : m_axisWidth);
    m_commandGrid->setColumnStretch(0, stacked ? 1 : 0);
    m_commandGrid->setColumnStretch(1, 1);
    m_commandGrid->setColumnStretch(2, stacked ? 0 : 1);
    const int buttonHeight = qMax(m_jogButtons[0]->minimumHeight(), m_jogButtons[0]->sizeHint().height());
    int height = m_actionRule->height() + m_cancel->height() + (rows + 1) * m_commandGrid->verticalSpacing();
    for (int row = 0; row < m_commandGrid->rowCount(); ++row) m_commandGrid->setRowMinimumHeight(row, 0);
    for (int axis = 0; axis < 2; ++axis) {
        auto* meta = m_axisLabels[axis];
        auto* lines = static_cast<QBoxLayout*>(meta->layout());
        lines->setDirection(stacked ? QBoxLayout::LeftToRight : QBoxLayout::TopToBottom);
        lines->setSpacing(stacked ? kColumnGap : 0);
        lines->setStretch(0, stacked ? 1 : 0);
        const int nameHeight = lines->itemAt(0)->widget()->sizeHint().height();
        const int capHeight = lines->itemAt(1)->widget()->sizeHint().height();
        int row = stacked ? 2 * axis : axis;
        m_commandGrid->addWidget(meta, row, 0, 1, stacked ? 2 : 1, Qt::AlignVCenter);
        if (stacked) {
            const int textHeight = qMax(nameHeight, capHeight);
            m_commandGrid->setRowMinimumHeight(row++, textHeight);
            m_commandGrid->setRowMinimumHeight(row, buttonHeight);
            height += textHeight + buttonHeight;
        } else {
            const int rowHeight = qMax(nameHeight + capHeight, buttonHeight) + 4;
            m_commandGrid->setRowMinimumHeight(row, rowHeight);
            height += rowHeight;
        }
        m_commandGrid->addWidget(m_jogButtons[2 * axis], row, lastColumn - 1);
        m_commandGrid->addWidget(m_jogButtons[2 * axis + 1], row, lastColumn);
    }
    m_commandGrid->addWidget(m_reviewPage, 0, 0, rows, lastColumn + 1);
    m_commandGrid->addWidget(m_actionRule, rows, 0, 1, lastColumn + 1);
    m_commandGrid->addWidget(m_primaryAction, rows + 1, 0, 1, lastColumn);
    m_commandGrid->addWidget(m_cancel, rows + 1, lastColumn);
    m_stackedJog = stacked;
    // Reserve the same height even when the sequence preview covers the jog rows.
    m_commandDeck->setFixedHeight(height);
    auto* surface = m_commandDeck->parentWidget();
    surface->layout()->invalidate();
    surface->updateGeometry();
    auto* controls = m_mode->parentWidget();
    controls->layout()->invalidate();
    controls->setFixedHeight(controls->layout()->sizeHint().height());
    layout()->activate();
}

void ComEndEffectorWidget::reflow(int width) {
    if (m_measureInputs) {
        m_measureInputs = false;
        m_wide = -1;
        m_stackedJog = -1;
        m_columnNeeds = {};
        for (unsigned i = 0; i < m_parameters.size(); ++i) {
            m_captions[i]->ensurePolished();
            auto& need = m_columnNeeds[i % 2];
            need = qMax(need, qMax(fullValueWidth(m_parameters[i]), m_captions[i]->sizeHint().width()));
        }
        m_axisWidth = 0;
        for (auto* meta : m_axisLabels) {
            for (auto* item : meta->findChildren<QLabel*>()) {
                item->ensurePolished();
                m_axisWidth = qMax(m_axisWidth, item->sizeHint().width());
            }
        }
        int directionWidth = 0;
        for (auto* b : m_jogButtons) {
            b->ensurePolished();
            directionWidth = qMax(directionWidth, b->sizeHint().width());
        }
        const auto* surface = m_commandDeck->parentWidget();
        const auto inset = surface->contentsMargins() + surface->layout()->contentsMargins();
        m_inlineWidth = 2 * kGutter + inset.left() + inset.right() + 2 * kColumnGap + m_axisWidth + 2 * directionWidth;
    }
    if (m_stackedJog != (width < m_inlineWidth)) arrangeJog(width < m_inlineWidth);
    const bool wide = width >= 720;
    const bool live = !m_feedback->isHidden();
    const bool sideBySide = wide && live && !m_manualMode;
    // Reserve the scrollbar so that folding to one column cannot toggle it back to two.
    int available = width - 2 * kGutter - m_scroll->verticalScrollBar()->sizeHint().width();
    if (sideBySide) available = (available - m_cards->horizontalSpacing()) * 5 / 9;
    const auto margins = m_sequence->contentsMargins() + m_sequence->layout()->contentsMargins();
    available -= margins.left() + margins.right();
    const int columns = available >= m_columnNeeds[0] + m_columnNeeds[1] + m_inputs->horizontalSpacing() ? 2 : 1;
    const int mode = (wide ? 1 : 0) + (columns == 1 ? 2 : 0) + (live ? 4 : 0) + (m_manualMode ? 8 : 0);
    if (m_wide == mode) return;
    m_wide = mode;
    for (unsigned i = 0; i < m_parameters.size(); ++i) {
        m_inputs->removeWidget(m_captions[i]);
        m_inputs->removeWidget(m_parameters[i]);
        const int row = 2 * (static_cast<int>(i) / columns);
        const int col = static_cast<int>(i) % columns;
        m_inputs->addWidget(m_captions[i], row, col, 1, columns == 1 ? 2 : 1);
        m_inputs->addWidget(m_parameters[i], row + 1, col, 1, columns == 1 ? 2 : 1);
    }
    m_inputs->setColumnMinimumWidth(0, columns == 2 ? m_columnNeeds[0] : 0);
    m_inputs->setColumnMinimumWidth(1, columns == 2 ? m_columnNeeds[1] : 0);
    m_inputs->setColumnStretch(0, 1);
    m_inputs->setColumnStretch(1, columns == 2 ? 1 : 0);
    m_inputs->invalidate();
    m_editor->setMinimumHeight(m_inputs->minimumSize().height());
    m_inputs->activate();
    m_cards->removeWidget(m_sequence);
    m_cards->removeWidget(m_feedback);
    m_cards->addWidget(m_feedback, 0, sideBySide ? 1 : 0, 1, sideBySide ? 1 : 2, Qt::AlignTop);
    if (!m_manualMode)
        m_cards->addWidget(m_sequence, !wide && live ? 1 : 0, 0, 1, sideBySide ? 1 : 2, Qt::AlignTop);
    m_cards->setColumnStretch(0, sideBySide ? 5 : 1);
    m_cards->setColumnStretch(1, sideBySide ? 4 : 0);
    m_scroll->widget()->layout()->activate();
}

void ComEndEffectorWidget::badge(const QString& text, const char* value) {
    if (m_badge->accessibleName() != text) m_badge->setAccessibleName(text);
    tone(m_badge, value);
    tone(m_status, value);
}

void ComEndEffectorWidget::clearReadout() {
    m_feedback->hide();
    for (auto* l : {m_cycle, m_axis, m_screw, m_belt}) changeText(l, "--");
    changeText(m_progress, "Segment pulses: --");
    changeText(m_reference, "Position not referenced.");
    m_meter->setRange(0, 1);
    m_meter->setValue(0);
}

void ComEndEffectorWidget::showReadout(const ComFrame& f) {
    const auto w = [&](unsigned n) { return ComWire_Get(&f, n); };
    static const QStringList statuses = {"Idle", "Running", "Complete", "Cancelled", "Rejected", "Jogging", "Jog complete", "Jog stopped"};
    static const QStringList stages = {"Idle", "Countdown", "Screw forward", "Belt forward", "Belt return",
        "Screw final return", "Between moves", "Done", "Cancelled", "Screw retract",
        "Screw forward", "Screw reverse", "Belt forward", "Belt reverse"};
    static const QStringList errors = {"", "Invalid or stale request", "Controller busy", "Not the current owner",
        "Invalid plan", "Host link expired", "Unexpected command sequence"};
    static const QStringList axes = {"None", "Screw", "Belt"};
    const auto status = w(COM_W_STATUS), stage = w(COM_W_STAGE), result = w(COM_W_RESULT);
    const bool manual = status >= COM_JOGGING;
    const bool tail = (status == 3 || status == COM_JOG_STOPPED) && w(COM_W_AXIS);
    QString message = tail ? QString("Stopping") : statuses[status];
    if (status == 1 || manual) message += ": " + stages[stage];
    if (result) message += " - " + errors[result];
    if (w(COM_W_CONTROL_ERROR)) message += QString(" (firmware error %1)").arg(w(COM_W_CONTROL_ERROR));
    if (m_otherOwner) message += " / owned by another session";
    if (m_uncertain) message += ". Verify the physical stop before confirming a new run.";
    changeText(m_status, message);
    if (m_uncertain) badge("Verify stop", "error");
    else if (result || w(COM_W_CONTROL_ERROR)) badge("Attention", "pending");
    else if (m_otherOwner) badge("In use", "pending");
    else if (m_running) badge(tail ? "Finishing pulse" : manual ? "Jogging" : "Sequence active", "active");
    else badge("Connected", "active");
    const bool ref = w(COM_W_REFERENCE) != 0;
    if (!m_running && !ref && !manual) {
        if (!m_feedback->isHidden()) clearReadout();
        return;
    }
    if (m_feedback->isHidden()) {
        m_feedback->show();
        m_scroll->verticalScrollBar()->setValue(0);
    }
    m_cycle->parentWidget()->setVisible(!manual);
    m_axis->parentWidget()->setVisible(!manual);
    m_divider->setVisible(!manual);
    const bool screwJog = stage < COM_JOG_STAGE_FIRST + 2;
    m_screw->parentWidget()->setVisible(!manual || screwJog);
    m_belt->parentWidget()->setVisible(!manual || !screwJog);
    changeText(m_screwCaption, manual ? "Screw jog" : "Screw travel");
    changeText(m_beltCaption, manual ? "Belt jog" : "Belt travel");
    changeText(m_cycle, w(COM_W_CYCLE) ? QString::number(w(COM_W_CYCLE)) : "--");
    changeText(m_axis, axes[w(COM_W_AXIS)]);
    if (manual) {
        const int sign = (stage - COM_JOG_STAGE_FIRST) % 2 ? -1 : 1;
        const double mm = sign * double(w(COM_W_SENT)) * (screwJog ? 1.0/400.0 : 60.0/3200.0);
        changeText(screwJog ? m_screw : m_belt, QString::number(mm, 'f', 2) + " mm");
        changeText(screwJog ? m_belt : m_screw, "--");
    } else {
        changeText(m_screw, ref ? QString::number(w(COM_W_SCREW) / 400.0, 'f', 2) + " mm" : "--");
        changeText(m_belt, ref ? QString::number(w(COM_W_BELT) * 60.0 / 3200.0, 'f', 2) + " mm" : "--");
    }
    changeText(m_reference, manual ? "This jog only; estimated from pulses." :
        ref ? "Travel is estimated from pulses." : "Position not referenced.");
    const int planned = static_cast<int>(w(COM_W_PLANNED)), sent = static_cast<int>(w(COM_W_SENT));
    changeText(m_progress, planned ? QString("Segment pulses: %1 / %2").arg(sent).arg(planned) : "Segment pulses: --");
    m_meter->setRange(0, qMax(1, planned));
    m_meter->setValue(sent);
}

void ComEndEffectorWidget::updatePlan() {
    QStringList stops;
    const int cycles = m_parameters[3]->value();
    for (int i = 0; i < cycles; ++i)
        stops << QString::number(m_parameters[0]->value() - i * m_parameters[1]->value());
    const bool valid = m_parameters[0]->value() > (cycles - 1) * m_parameters[1]->value();
    changeText(m_planStops, stops.join(" / ") + " mm");
    changeText(m_planStroke, QString::number(m_parameters[2]->value() * 60.0 / 3200.0, 'f', 2) + " mm");
    if (!valid) changeText(m_plan, "Invalid plan: the last screw stop must be above 0 mm.");
    static_cast<QStackedLayout*>(m_plan->parentWidget()->layout())->setCurrentWidget(valid ? m_planSummary : m_plan);
    updateButtons();
}

void ComEndEffectorWidget::updateButtons() {
    const bool valid = m_parameters[0]->value() > (m_parameters[3]->value() - 1) * m_parameters[1]->value();
    const bool locked = awaitingStartOrMoving();
    m_connect->setText(m_verified ? (locked ? "Connected" : "Disconnect") : m_session ? "Cancel link" : "Connect");
    UiTheme::connection(m_connect, m_verified ? UiTheme::Link::Online :
        m_session ? UiTheme::Link::Checking : UiTheme::Link::Offline);
    m_connect->setToolTip(m_verified && locked ? "Connected. Stop motion before disconnecting." :
        m_verified ? "Disconnect from the controller" : m_session ? "Cancel the connection check" : "Connect to the selected port");
    m_connect->setEnabled(!locked && (m_session || !m_ports->currentData().toString().isEmpty()));
    m_ports->setEnabled(!m_session);
    m_refresh->setEnabled(!m_session);
    m_mode->setEnabled(!locked && !m_uncertain);
    m_mode->setTabEnabled(0, !m_capsKnown || m_hasJog);
    const QString manualTab = m_capsKnown && !m_hasJog ? "Manual jog (v3)" : "Manual jog";
    if (m_mode->tabText(0) != manualTab) m_mode->setTabText(0, manualTab);
    for (auto* box : m_parameters) box->setEnabled(!locked);
    m_confirmationRow->setCurrentIndex(m_uncertain || locked ? 1 : 0);
    const bool stopping = m_cancelQueued || m_pending == COM_CANCEL;
    changeText(m_jogHelp, m_uncertain ? "Cut power" : stopping ? "Awaiting stop" :
        m_otherOwner ? "Controls locked" : m_jogTarget >= 0 ? "Release to stop" :
        !m_verified ? "Connect to jog" : !m_capsKnown ? "Checking link" :
        m_confirm->isChecked() ? "Hold to move" : "Confirm setup");
    changeText(m_commandHint, m_uncertain ? "Stop not confirmed" :
        m_otherOwner ? "Another session is in control" : m_manualMode ? "Keep motor cut-off in reach" :
        stopping ? "Waiting for stop" : "Sequence in progress");
    m_ackRow->setVisible(m_uncertain);
    m_ackStop->setEnabled(m_uncertain && !locked);
    m_confirm->setEnabled(m_verified && m_capsKnown && !m_uncertain && !locked && !m_otherOwner &&
        (m_manualMode ? m_hasJog : valid));
    const bool armed = m_confirm->isEnabled() && m_confirm->isChecked() && (!m_pending || m_pending == COM_STATUS);
    m_start->setEnabled(armed && !m_manualMode && valid);
    for (int i = 0; i < 4; ++i) {
        const bool held = m_hold->index() == i && m_jogTarget == i;
        m_jogButtons[i]->setEnabled(m_manualMode && m_hasJog && ((held && !m_uncertain) || armed));
        const bool active = held && m_owned && m_running;
        if ((m_jogButtons[i]->property("omniRole") == "active") != active)
            UiTheme::button(m_jogButtons[i], active ? UiTheme::Role::Active : UiTheme::Role::Normal);
    }
    m_cancel->setEnabled(m_verified && (m_startQueued || m_owned || m_pending == COM_CLAIM) &&
        m_pending != COM_CANCEL && !m_cancelQueued);
    reflow(width());
    if (m_lastLock != navigationLocked()) {
        m_lastLock = navigationLocked();
        emit navigationLockChanged(m_lastLock);
    }
}
