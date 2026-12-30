#pragma once

#include "icons.h"

#include <QString>

class QHBoxLayout;
class QLabel;
class QPushButton;
class QToolButton;
class QVBoxLayout;
class QWidget;

namespace lith_ui {

/// A horizontal bar of a page. `role` picks its look in the stylesheet: toolRow, footerRow or changesRow.
QWidget* make_row(const QString& role, QHBoxLayout*& layout, QWidget* parent = nullptr);
/// A button that shows only its icon. The name is its tooltip and what screen readers say.
QToolButton* make_icon_button(const QString& icon, const QString& name, QWidget* parent = nullptr);
QPushButton* make_button(const QString& text, const QString& icon = QString(), QWidget* parent = nullptr);
/// A button without a frame, for less important actions.
QPushButton* make_flat_button(const QString& text, const QString& icon = QString(), QWidget* parent = nullptr);
/// The main action of a page or dialog. There is only one of them at a time.
QPushButton* make_primary_button(const QString& text, const QString& icon = QString(), QWidget* parent = nullptr);
/// Gives a widget another look from the stylesheet, also after it was shown.
void set_role(QWidget* widget, const QString& role);

QLabel* make_read_only_chip(QWidget* parent = nullptr);
QWidget* create_dialog_card(QWidget* parent, QVBoxLayout*& cardLayout);
QWidget* make_loading_state(const QString& title, const QString& description);
QWidget* make_empty_state(const QString& title, const QString& description, const QString& icon = QString());

} // namespace lith_ui
