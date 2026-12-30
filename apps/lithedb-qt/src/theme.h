#pragma once

#include <QColor>
#include <QEvent>
#include <QIcon>
#include <QObject>
#include <QPixmap>
#include <QStringList>

class QApplication;
class QString;
class QSize;

namespace lith_theme {

enum class ThemeMode {
    FollowSystem,
    ForceLight,
    ForceDark,
};

/// Applies the saved theme, or the current mode when none was saved.
void initialize_application_theme(QApplication& app);
ThemeMode current_theme_mode();
/// Keeps the current theme for the next start.
void save_theme_mode();
void apply_theme_mode(ThemeMode mode);
QPixmap app_logo_pixmap(const QSize& size);
bool is_dark_mode();
/// A color of the current theme by its name in theme.cpp, such as "TEXT_MUTED".
QColor token_color(const QString& name);
/// Names of the colors a connection can have.
QStringList connection_colors();
/// A small dot in the color of a connection; empty for a name that is not known.
QIcon connection_mark(const QString& color);
QColor connection_color(const QString& color);

class ThemeWatcher : public QObject {
    Q_OBJECT
public:
    explicit ThemeWatcher(QObject* parent = nullptr);
    
signals:
    void themeChanged(bool isDark);
    
protected:
    bool eventFilter(QObject* obj, QEvent* event) override;
};

} // namespace lith_theme

