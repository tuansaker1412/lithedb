#include "ui_helpers.h"

#include <QCoreApplication>
#include <QHBoxLayout>
#include <QLabel>
#include <QProgressBar>
#include <QPushButton>
#include <QStyle>
#include <QToolButton>
#include <QVBoxLayout>

namespace lith_ui {
namespace {

QPushButton* make_styled_button(const QString& text, const QString& iconName, IconTone tone, QWidget* parent)
{
    auto* button = new QPushButton(text, parent);
    if (!iconName.isEmpty()) {
        button->setIcon(icon(iconName, tone));
    }
    return button;
}

QVBoxLayout* make_centered_page(QWidget*& page)
{
    page = new QWidget;
    auto* layout = new QVBoxLayout(page);
    layout->setContentsMargins(20, 20, 20, 20);
    layout->setSpacing(8);
    layout->addStretch(1);
    return layout;
}

void add_state_text(QVBoxLayout* layout, const QString& title, const QString& description)
{
    for (const auto& [text, role] : {std::pair(title, "placeholderTitle"), std::pair(description, "placeholderDescription")}) {
        auto* label = new QLabel(text);
        label->setObjectName(role);
        label->setWordWrap(true);
        label->setAlignment(Qt::AlignHCenter);
        layout->addWidget(label);
    }
    layout->addStretch(1);
}

} // namespace

QWidget* make_row(const QString& role, QHBoxLayout*& layout, QWidget* parent)
{
    auto* row = new QWidget(parent);
    row->setObjectName(role);
    row->setAttribute(Qt::WA_StyledBackground);
    row->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    layout = new QHBoxLayout(row);
    layout->setContentsMargins(12, 7, 12, 7);
    layout->setSpacing(8);
    return row;
}

QToolButton* make_icon_button(const QString& iconName, const QString& name, QWidget* parent)
{
    auto* button = new QToolButton(parent);
    button->setObjectName("flatButton");
    button->setIcon(icon(iconName));
    button->setIconSize(QSize(16, 16));
    button->setToolTip(name);
    button->setAccessibleName(name);
    button->setFocusPolicy(Qt::TabFocus);
    return button;
}

QPushButton* make_button(const QString& text, const QString& iconName, QWidget* parent)
{
    return make_styled_button(text, iconName, IconTone::Normal, parent);
}

QPushButton* make_flat_button(const QString& text, const QString& iconName, QWidget* parent)
{
    auto* button = make_styled_button(text, iconName, IconTone::Normal, parent);
    button->setObjectName("flatButton");
    return button;
}

QPushButton* make_primary_button(const QString& text, const QString& iconName, QWidget* parent)
{
    auto* button = make_styled_button(text, iconName, IconTone::OnAccent, parent);
    button->setObjectName("primaryButton");
    return button;
}

void set_role(QWidget* widget, const QString& role)
{
    widget->setObjectName(role);
    widget->style()->unpolish(widget);
    widget->style()->polish(widget);
}

QLabel* make_read_only_chip(QWidget* parent)
{
    auto* chip = new QLabel(QCoreApplication::translate("lith_ui", "Read-only"), parent);
    chip->setObjectName("readOnlyChip");
    chip->setToolTip(QCoreApplication::translate("lith_ui", "This connection refuses every change"));
    chip->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    return chip;
}

QWidget* create_dialog_card(QWidget* parent, QVBoxLayout*& cardLayout)
{
    auto* card = new QWidget(parent);
    cardLayout = new QVBoxLayout(card);
    cardLayout->setContentsMargins(0, 0, 0, 0);
    cardLayout->setSpacing(8);
    return card;
}

QWidget* make_loading_state(const QString& title, const QString& description)
{
    QWidget* page = nullptr;
    auto* layout = make_centered_page(page);
    auto* progress = new QProgressBar;
    progress->setRange(0, 0);
    progress->setTextVisible(false);
    progress->setFixedWidth(160);
    layout->addWidget(progress, 0, Qt::AlignHCenter);
    add_state_text(layout, title, description);
    return page;
}

QWidget* make_empty_state(const QString& title, const QString& description, const QString& iconName)
{
    QWidget* page = nullptr;
    auto* layout = make_centered_page(page);
    if (!iconName.isEmpty()) {
        // A pixmap does not follow the theme, so its color has to work on both.
        auto* picture = new QLabel;
        picture->setPixmap(icon(iconName, QColor("#8b8880")).pixmap(28, 28));
        layout->addWidget(picture, 0, Qt::AlignHCenter);
    }
    add_state_text(layout, title, description);
    return page;
}

} // namespace lith_ui
