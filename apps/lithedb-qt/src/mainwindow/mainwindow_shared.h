#pragma once

#include <Qt>

class QIcon;
class QString;
class QStandardItem;
class QWidget;

namespace lith_mainwindow {

inline constexpr int MinSidebarWidth = 220;
inline constexpr int MinWorkspaceWidth = 420;
/// How the last used SQL tab divides its editor and its results.
inline constexpr auto ResultSplitterSetting = "window/resultSplitter";

Qt::CursorShape cursor_shape_for_edges(Qt::Edges edges);
QWidget* make_corner_hint(QWidget* parent, const QString& objectName);
/// The icon of an object by its kind as the bridge names it, such as `view`.
QIcon object_item_icon(const QString& kind);
/// The name of a connection for the tree.
QString connection_label(const QStandardItem* item);
void apply_connection_status_icon(QStandardItem* item, bool connected);
QIcon rotated_connection_loading_icon(int angleDegrees);

} // namespace lith_mainwindow
