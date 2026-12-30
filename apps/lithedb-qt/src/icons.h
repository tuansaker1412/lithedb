#pragma once

#include <QIcon>
#include <QString>

namespace lith_ui {

enum class IconTone {
    Normal,
    Muted,
    OnAccent,
    Danger,
};

/// An icon drawn by the app, so it looks the same on every system. It follows the theme by itself.
QIcon icon(const QString& name, IconTone tone = IconTone::Normal);
/// The same icon in a fixed color, such as the color of a connection.
QIcon icon(const QString& name, const QColor& color);

} // namespace lith_ui
