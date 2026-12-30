#include "mainwindow_shared.h"

#include "../models/connection_tree_roles.h"
#include "../theme.h"
#include "../icons.h"

#include <QIcon>
#include <QJsonObject>
#include <QPainter>
#include <QPen>
#include <QPixmap>
#include <QStandardItem>
#include <QStringList>
#include <QWidget>

namespace lith_mainwindow {
namespace {

/// A dot in the color of the connection: filled when it is connected, a ring when it is not.
QIcon connection_status_icon(bool connected, const QColor& color)
{
    QPixmap pixmap(28, 28);
    pixmap.setDevicePixelRatio(2);
    pixmap.fill(Qt::transparent);
    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing, true);
    const auto fill = color.isValid() ? color : connected ? QColor("#2e9d57") : QColor("#8b8880");
    painter.setPen(QPen(fill, 1.8));
    painter.setBrush(connected ? QBrush(fill) : QBrush(Qt::NoBrush));
    painter.drawEllipse(QRectF(3, 3, 8, 8));
    return QIcon(pixmap);
}

QPixmap draw_loading_pixmap(int angleDegrees)
{
    QPixmap pixmap(28, 28);
    pixmap.setDevicePixelRatio(2);
    pixmap.fill(Qt::transparent);
    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setPen(QPen(lith_theme::token_color("ACCENT_LINE"), 1.8, Qt::SolidLine, Qt::RoundCap));
    painter.drawArc(QRectF(2, 2, 10, 10), -angleDegrees * 16, 250 * 16);
    return pixmap;
}

} // namespace

Qt::CursorShape cursor_shape_for_edges(Qt::Edges edges)
{
    const bool left = edges.testFlag(Qt::LeftEdge);
    const bool right = edges.testFlag(Qt::RightEdge);
    const bool top = edges.testFlag(Qt::TopEdge);
    const bool bottom = edges.testFlag(Qt::BottomEdge);

    if ((top && left) || (bottom && right)) {
        return Qt::SizeFDiagCursor;
    }
    if ((top && right) || (bottom && left)) {
        return Qt::SizeBDiagCursor;
    }
    if (left || right) {
        return Qt::SizeHorCursor;
    }
    if (top || bottom) {
        return Qt::SizeVerCursor;
    }
    return Qt::ArrowCursor;
}

QWidget* make_corner_hint(QWidget* parent, const QString& objectName)
{
    auto* hint = new QWidget(parent);
    hint->setObjectName(objectName);
    hint->setAttribute(Qt::WA_TransparentForMouseEvents, true);
    hint->hide();
    return hint;
}

QIcon object_item_icon(const QString& kind)
{
    const auto name = kind.endsWith("view")          ? "view"
        : kind == "function" || kind == "procedure" ? "function"
        : kind == "trigger"                         ? "trigger"
        : kind == "sequence"                        ? "sequence"
                                                    : "table";
    return lith_ui::icon(name, lith_ui::IconTone::Muted);
}

QString connection_label(const QStandardItem* item)
{
    const auto settings = item->data(lith_models::RoleSettings).toJsonObject();
    const auto name = settings.value("name").toString();
    return settings.value("options").toObject().value("read_only").toBool() ? QObject::tr("%1 (read-only)").arg(name) : name;
}

void apply_connection_status_icon(QStandardItem* item, bool connected)
{
    if (!item) {
        return;
    }
    const auto options = item->data(lith_models::RoleSettings).toJsonObject().value("options").toObject();
    item->setIcon(connection_status_icon(connected, lith_theme::connection_color(options.value("color").toString())));
    item->setToolTip(connected ? QObject::tr("Connected") : QObject::tr("Not connected"));
}

QIcon rotated_connection_loading_icon(int angleDegrees)
{
    return QIcon(draw_loading_pixmap(angleDegrees));
}

} // namespace lith_mainwindow
