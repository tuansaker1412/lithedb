#include "icons.h"

#include "theme.h"

#include <QHash>
#include <QIconEngine>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QStringList>

namespace lith_ui {
namespace {

/// Outlines on a 24 x 24 grid. M, L, C and Z work as in SVG. The others take their size:
/// O is a circle (x y radius), E an ellipse (x y rx ry), R a rounded rectangle (x y w h radius)
/// and A an arc (x y radius start span, in degrees counterclockwise from three o'clock).
const QHash<QString, QString>& outlines()
{
    static const QHash<QString, QString> icons{
        {"plus", "M 12 5 L 12 19 M 5 12 L 19 12"},
        {"close", "M 6.5 6.5 L 17.5 17.5 M 17.5 6.5 L 6.5 17.5"},
        {"check", "M 5 12.5 L 10 17.5 L 19.5 7"},
        {"search", "O 11 11 6.5 M 20 20 L 15.8 15.8"},
        {"table", "R 4 5 16 14 1.5 M 4 10 L 20 10 M 10 10 L 10 19"},
        {"view", "M 2.5 12 C 5 7.5 8.5 5.5 12 5.5 C 15.5 5.5 19 7.5 21.5 12 C 19 16.5 15.5 18.5 12 18.5 "
                 "C 8.5 18.5 5 16.5 2.5 12 Z O 12 12 2.7"},
        {"function", "M 16 5 C 12.5 4 12 7 11.5 11 C 11 16 11 20 7.5 19 M 8 11 L 15 11"},
        {"trigger", "M 13 3 L 6 13.5 L 11.5 13.5 L 10.5 21 L 18 10 L 12.5 10 Z"},
        {"sequence", "M 9.5 4 L 7.5 20 M 16.5 4 L 14.5 20 M 4.5 9 L 20 9 M 4 15 L 19.5 15"},
        {"chevron-down", "M 6 9.5 L 12 15.5 L 18 9.5"},
        {"chevron-left", "M 14.5 6 L 8.5 12 L 14.5 18"},
        {"chevron-right", "M 9.5 6 L 15.5 12 L 9.5 18"},
        {"play", "M 8 5.5 L 18.5 12 L 8 18.5 Z"},
        {"stop", "R 7 7 10 10 1"},
        {"refresh", "A 12 12 7.5 50 290 M 17.2 2.6 L 17.2 6.8 L 13 6.8"},
        {"filter", "M 4 7 L 20 7 M 7 12 L 17 12 M 10 17 L 14 17"},
        {"more", "O 6 12 0.6 O 12 12 0.6 O 18 12 0.6"},
        {"database", "E 12 6.5 7 2.8 M 5 6.5 L 5 17.5 C 5 21.2 19 21.2 19 17.5 L 19 6.5 "
                     "M 5 12 C 5 15.7 19 15.7 19 12"},
        {"folder", "M 3.5 6 L 9.5 6 L 11.5 8.5 L 20.5 8.5 L 20.5 19 L 3.5 19 Z"},
        {"history", "O 12 12 8 M 12 7.5 L 12 12 L 15.5 14"},
        {"settings", "M 4 8 L 13 8 M 17 8 L 20 8 M 4 16 L 7 16 M 11 16 L 20 16 O 15 8 2 O 9 16 2"},
        {"export", "M 12 15 L 12 4 M 8 8 L 12 4 L 16 8 M 5 15 L 5 20 L 19 20 L 19 15"},
        {"import", "M 12 4 L 12 15 M 8 11 L 12 15 L 16 11 M 5 15 L 5 20 L 19 20 L 19 15"},
        {"code", "M 9 7.5 L 4.5 12 L 9 16.5 M 15 7.5 L 19.5 12 L 15 16.5"},
        {"copy", "R 8.5 8.5 11 11 1.5 M 5.5 15.5 L 4.5 15.5 L 4.5 4.5 L 15.5 4.5 L 15.5 5.5"},
        {"warning", "M 12 4 L 21 19.5 L 3 19.5 Z M 12 10 L 12 14 M 12 16.7 L 12 16.8"},
        {"plug", "M 9 3 L 9 8 M 15 3 L 15 8 M 6.5 8 L 17.5 8 L 17.5 12 C 17.5 18 6.5 18 6.5 12 Z M 12 16.5 L 12 21"},
    };
    return icons;
}

QPainterPath parse(const QString& outline)
{
    QPainterPath path;
    const auto parts = outline.split(' ', Qt::SkipEmptyParts);
    for (int at = 0; at < parts.size();) {
        const auto command = parts.at(at++).at(0).toLatin1();
        const auto next = [&]() { return parts.value(at++).toDouble(); };
        const auto point = [&]() {
            const double x = next();
            return QPointF(x, next());
        };
        switch (command) {
        case 'M':
            path.moveTo(point());
            break;
        case 'L':
            path.lineTo(point());
            break;
        case 'C': {
            const auto first = point();
            const auto second = point();
            path.cubicTo(first, second, point());
            break;
        }
        case 'Z':
            path.closeSubpath();
            break;
        case 'O': {
            const auto center = point();
            const double radius = next();
            path.addEllipse(center, radius, radius);
            break;
        }
        case 'E': {
            const auto center = point();
            const double width = next();
            path.addEllipse(center, width, next());
            break;
        }
        case 'R': {
            const auto corner = point();
            const auto size = point();
            const double radius = next();
            path.addRoundedRect(QRectF(corner, QSizeF(size.x(), size.y())), radius, radius);
            break;
        }
        case 'A': {
            const auto center = point();
            const double radius = next();
            const double start = next();
            const QRectF box(center.x() - radius, center.y() - radius, 2 * radius, 2 * radius);
            path.arcMoveTo(box, start);
            path.arcTo(box, start, next());
            break;
        }
        default:
            return path;
        }
    }
    return path;
}

class OutlineIconEngine : public QIconEngine
{
public:
    OutlineIconEngine(const QString& name, IconTone tone, const QColor& color)
        : name_(name)
        , path_(parse(outlines().value(name)))
        , tone_(tone)
        , color_(color)
    {
        Q_ASSERT(outlines().contains(name));
    }

    void paint(QPainter* painter, const QRect& rect, QIcon::Mode mode, QIcon::State) override
    {
        const double scale = std::min(rect.width(), rect.height()) / 24.0;
        QPen pen(pen_color(mode), 1.8, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing, true);
        painter->translate(QRectF(rect).center());
        painter->scale(scale, scale);
        painter->translate(-12, -12);
        painter->setBrush(name_ == "play" || name_ == "stop" ? QBrush(pen.color()) : QBrush(Qt::NoBrush));
        painter->setPen(pen);
        painter->drawPath(path_);
        painter->restore();
    }

    QPixmap pixmap(const QSize& size, QIcon::Mode mode, QIcon::State state) override
    {
        QPixmap pixmap(size);
        pixmap.fill(Qt::transparent);
        QPainter painter(&pixmap);
        paint(&painter, QRect(QPoint(), size), mode, state);
        return pixmap;
    }

    QIconEngine* clone() const override { return new OutlineIconEngine(*this); }

private:
    /// Read on every paint, so a change of theme needs no new icon.
    QColor pen_color(QIcon::Mode mode) const
    {
        if (mode == QIcon::Disabled) {
            return lith_theme::token_color("DISABLED_TEXT");
        }
        if (color_.isValid()) {
            return color_;
        }
        switch (tone_) {
        case IconTone::Muted:
            return lith_theme::token_color("TEXT_MUTED");
        case IconTone::OnAccent:
            return lith_theme::token_color("TEXT_ON_ACCENT");
        case IconTone::Danger:
            return lith_theme::token_color("DANGER_TEXT");
        case IconTone::Normal:
            break;
        }
        return lith_theme::token_color("TEXT");
    }

    QString name_;
    QPainterPath path_;
    IconTone tone_;
    QColor color_;
};

} // namespace

QIcon icon(const QString& name, IconTone tone)
{
    return QIcon(new OutlineIconEngine(name, tone, QColor()));
}

QIcon icon(const QString& name, const QColor& color)
{
    return QIcon(new OutlineIconEngine(name, IconTone::Normal, color));
}

} // namespace lith_ui
