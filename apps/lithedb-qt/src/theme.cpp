#include "theme.h"

#include "models/preferences.h"

#include <QApplication>
#include <QCoreApplication>
#include <QLinearGradient>
#include <QPainter>
#include <QPainterPath>
#include <QHash>
#include <QPalette>
#include <QStyleFactory>

#include <algorithm>
#include <utility>

namespace lith_theme {
namespace {

QString theme_mode_key(ThemeMode mode)
{
    switch (mode) {
    case ThemeMode::ForceLight:
        return "light";
    case ThemeMode::ForceDark:
        return "dark";
    case ThemeMode::FollowSystem:
    default:
        return "system";
    }
}

ThemeMode theme_mode_from_key(const QString& mode)
{
    if (mode == "light") {
        return ThemeMode::ForceLight;
    }
    if (mode == "dark") {
        return ThemeMode::ForceDark;
    }
    return ThemeMode::FollowSystem;
}

struct ThemeToken {
    const char* name;
    const char* light;
    const char* dark;
};

/// The stylesheet refers to these as __LITHEDB_<name>__.
constexpr ThemeToken Tokens[] = {
    {"SURFACE", "#ffffff", "#1f1f21"},
    {"SIDEBAR", "#f6f5f2", "#262629"},
    {"BAR", "#fbfaf8", "#232326"},
    {"TEXT", "#22211e", "#ecebe8"},
    {"TEXT_MUTED", "#66635c", "#a9a6a0"},
    {"TEXT_ON_ACCENT", "#2a1f00", "#2a1f00"},
    {"LINE", "#e3e1db", "#38383c"},
    {"FIELD_BORDER", "#cbc8c0", "#55555b"},
    {"HOVER", "#eceae5", "#323236"},
    {"PRESSED", "#e0ddd6", "#3c3c41"},
    {"ACCENT", "#f5bd1f", "#f5bd1f"},
    {"ACCENT_HOVER", "#e8ae0a", "#ffce45"},
    {"ACCENT_LINE", "#b98500", "#f5bd1f"},
    {"SELECTION", "#fdf0c6", "#4b3d12"},
    {"DISABLED_TEXT", "#a3a098", "#6c6a67"},
    {"DISABLED_LINE", "#e3e1db", "#3a3a3e"},
    {"SCROLLBAR", "#cfccc4", "#4b4b50"},
    {"SCROLLBAR_HOVER", "#aeaaa0", "#66666c"},
    {"LINK", "#8a5a00", "#f5bd1f"},
    {"SUCCESS_TEXT", "#2e7d46", "#7fd199"},
    {"DANGER", "#b3261e", "#d9534a"},
    {"DANGER_HOVER", "#931d17", "#e26a62"},
    {"DANGER_TEXT", "#b3261e", "#ff9a90"},
    {"DANGER_SOFT", "#fbe4e1", "#4a2523"},
    {"ROW_EDITED", "#edf4fd", "#22303f"},
    {"CELL_EDITED", "#d3e5fb", "#28507c"},
    {"ROW_ADDED", "#e3f3e6", "#1f3b27"},
    {"ROW_DELETED", "#fbe4e1", "#4a2523"},
    {"SQL_KEYWORD", "#7a3e9d", "#d3a4f0"},
    {"SQL_FUNCTION", "#2a62a8", "#8dbcf0"},
    {"SQL_TYPE", "#a8325a", "#f09ab4"},
    {"SQL_NUMBER", "#a8480f", "#f0a878"},
    {"SQL_STRING", "#2f6f3e", "#93cf9f"},
    {"SQL_COMMENT", "#6f6c65", "#9c9993"},
    {"IMAGES", "light", "dark"},
};

QString token_value(const QString& name, bool dark)
{
    for (const auto& token : Tokens) {
        if (name == QLatin1String(token.name)) {
            return QString::fromLatin1(dark ? token.dark : token.light);
        }
    }
    Q_ASSERT_X(false, "theme token", qPrintable(name));
    return {};
}

QPalette build_palette(bool dark)
{
    const std::pair<QPalette::ColorRole, const char*> roles[] = {
        {QPalette::Window, "SURFACE"},
        {QPalette::WindowText, "TEXT"},
        {QPalette::Base, "SURFACE"},
        {QPalette::AlternateBase, "BAR"},
        {QPalette::ToolTipBase, "SIDEBAR"},
        {QPalette::ToolTipText, "TEXT"},
        {QPalette::Text, "TEXT"},
        {QPalette::Button, "SURFACE"},
        {QPalette::ButtonText, "TEXT"},
        {QPalette::BrightText, "TEXT"},
        {QPalette::PlaceholderText, "TEXT_MUTED"},
        {QPalette::Highlight, "SELECTION"},
        {QPalette::HighlightedText, "TEXT"},
        {QPalette::Link, "LINK"},
        {QPalette::LinkVisited, "LINK"},
        {QPalette::Light, "HOVER"},
        {QPalette::Midlight, "HOVER"},
        {QPalette::Mid, "FIELD_BORDER"},
        {QPalette::Dark, "FIELD_BORDER"},
        {QPalette::Shadow, "FIELD_BORDER"},
    };
    QPalette palette;
    for (const auto& [role, token] : roles) {
        palette.setColor(role, QColor(token_value(token, dark)));
    }
    for (const auto role : {QPalette::WindowText, QPalette::Text, QPalette::ButtonText}) {
        palette.setColor(QPalette::Disabled, role, QColor(token_value("DISABLED_TEXT", dark)));
    }
    return palette;
}

QString themed_stylesheet(bool dark)
{
    auto* app = qobject_cast<QApplication*>(QCoreApplication::instance());
    if (!app) {
        return QString();
    }

    const auto baseStyle = app->property("lithedbBaseStyleSheet").toString();
    if (baseStyle.isEmpty()) {
        return QString();
    }
    auto themed = baseStyle;
    for (const auto& token : Tokens) {
        themed.replace(QString("__LITHEDB_%1__").arg(token.name), QString::fromLatin1(dark ? token.dark : token.light));
    }
    return themed;
}

} // namespace

QPixmap app_logo_pixmap(const QSize& size)
{
    if (!size.isValid()) {
        return {};
    }

    QPixmap pixmap(size);
    pixmap.fill(Qt::transparent);

    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setPen(Qt::NoPen);

    const qreal width = size.width();
    const qreal height = size.height();
    const qreal scale = std::min(width, height) / 128.0;
    painter.translate((width - (128.0 * scale)) / 2.0, (height - (128.0 * scale)) / 2.0);
    painter.scale(scale, scale);

    QLinearGradient backgroundGradient(QPointF(18.0, 16.0), QPointF(110.0, 112.0));
    backgroundGradient.setColorAt(0.0, QColor("#f4ece5"));
    backgroundGradient.setColorAt(1.0, QColor("#e7d8ca"));
    painter.setBrush(backgroundGradient);
    painter.drawRoundedRect(QRectF(0.0, 0.0, 128.0, 128.0), 28.0, 28.0);

    QLinearGradient mochaGradient(QPointF(36.0, 28.0), QPointF(92.0, 92.0));
    mochaGradient.setColorAt(0.0, QColor("#b18872"));
    mochaGradient.setColorAt(1.0, QColor("#8f6956"));
    QPainterPath vessel;
    vessel.moveTo(36.0, 38.0);
    vessel.lineTo(36.0, 72.0);
    vessel.cubicTo(36.0, 82.493, 48.536, 91.0, 64.0, 91.0);
    vessel.cubicTo(79.464, 91.0, 92.0, 82.493, 92.0, 72.0);
    vessel.lineTo(92.0, 38.0);
    vessel.closeSubpath();
    painter.setBrush(mochaGradient);
    painter.drawPath(vessel);

    painter.setBrush(QColor("#bc927c"));
    painter.drawEllipse(QRectF(36.0, 25.0, 56.0, 26.0));

    painter.setBrush(QColor("#8a6553"));
    painter.drawEllipse(QRectF(36.0, 59.0, 56.0, 26.0));

    QPainterPath mark;
    mark.moveTo(50.0, 46.0);
    mark.cubicTo(50.0, 43.791, 51.791, 42.0, 54.0, 42.0);
    mark.lineTo(61.0, 42.0);
    mark.lineTo(61.0, 70.0);
    mark.lineTo(77.0, 70.0);
    mark.cubicTo(79.209, 70.0, 81.0, 71.791, 81.0, 74.0);
    mark.cubicTo(81.0, 76.209, 79.209, 78.0, 77.0, 78.0);
    mark.lineTo(54.0, 78.0);
    mark.cubicTo(51.791, 78.0, 50.0, 76.209, 50.0, 74.0);
    mark.closeSubpath();
    painter.setBrush(QColor("#fffaf5"));
    painter.drawPath(mark);

    painter.setBrush(QColor(217, 184, 162, 166));
    painter.drawEllipse(QRectF(46.0, 30.5, 36.0, 15.0));
    return pixmap;
}

ThemeMode current_theme_mode()
{
    auto* app = qobject_cast<QApplication*>(QCoreApplication::instance());
    if (!app) {
        return ThemeMode::ForceLight;
    }
    return theme_mode_from_key(app->property("lithedbThemeMode").toString());
}

void apply_theme_mode(ThemeMode mode)
{
    auto* app = qobject_cast<QApplication*>(QCoreApplication::instance());
    if (!app) {
        return;
    }

    const bool useDark = mode == ThemeMode::ForceDark
        || (mode == ThemeMode::FollowSystem
            && app->property("lithedbSystemPrefersDark").toBool());
    app->setStyle(QStyleFactory::create("Fusion"));
    app->setPalette(build_palette(useDark));
    app->setStyleSheet(themed_stylesheet(useDark));
    app->setProperty("lithedbThemeMode", theme_mode_key(mode));
}

void initialize_application_theme(QApplication& app)
{
    Q_UNUSED(app);
    const auto saved = QSettings().value(lith_models::preferences::ThemeKey).toString();
    apply_theme_mode(saved.isEmpty() ? current_theme_mode() : theme_mode_from_key(saved));
}

void save_theme_mode()
{
    QSettings().setValue(lith_models::preferences::ThemeKey, theme_mode_key(current_theme_mode()));
}

bool is_dark_mode()
{
    auto* app = qobject_cast<QApplication*>(QCoreApplication::instance());
    if (!app) {
        return false;
    }
    return app->palette().color(QPalette::Window).lightness() < 128;
}

QColor token_color(const QString& name)
{
    return QColor(token_value(name, is_dark_mode()));
}

QStringList connection_colors()
{
    return {"red", "orange", "yellow", "green", "blue", "purple"};
}

QColor connection_color(const QString& color)
{
    static const QHash<QString, QColor> colors{
        {"red", "#dc2626"}, {"orange", "#ea7a17"}, {"yellow", "#d9a406"},
        {"green", "#2f9e44"}, {"blue", "#2f7fd6"}, {"purple", "#9b51c9"}};
    return colors.value(color);
}

QIcon connection_mark(const QString& color)
{
    const auto fill = connection_color(color);
    if (!fill.isValid()) {
        return {};
    }
    QPixmap pixmap(14, 14);
    pixmap.fill(Qt::transparent);
    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setPen(Qt::NoPen);
    painter.setBrush(fill);
    painter.drawEllipse(QRectF(2, 2, 10, 10));
    return QIcon(pixmap);
}

ThemeWatcher::ThemeWatcher(QObject* parent)
    : QObject(parent)
{
    auto* app = qobject_cast<QApplication*>(QCoreApplication::instance());
    if (app) {
        app->installEventFilter(this);
    }
}

bool ThemeWatcher::eventFilter(QObject* obj, QEvent* event)
{
    if (event->type() == QEvent::ApplicationPaletteChange) {
        emit themeChanged(is_dark_mode());
    }
    return QObject::eventFilter(obj, event);
}

} // namespace lith_theme

