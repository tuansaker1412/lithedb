#pragma once

#include <QList>
#include <QSettings>

/// What the user chose in the Preferences dialog.
namespace lith_models::preferences {

inline constexpr auto ThemeKey = "appearance/theme";
inline constexpr auto PageSizeKey = "behavior/pageSize";
inline constexpr auto ConfirmCloseTabsKey = "behavior/confirmCloseTabs";
inline constexpr auto AutoConnectKey = "behavior/autoConnectStartup";
/// The connection that was opened last, for connecting at startup.
inline constexpr auto LastConnectedKey = "connections/lastConnected";

inline const QList<int> PageSizes{25, 50, 100, 200, 500};

inline int page_size()
{
    const int size = QSettings().value(PageSizeKey, 100).toInt();
    return PageSizes.contains(size) ? size : 100;
}

inline bool confirm_close_tabs() { return QSettings().value(ConfirmCloseTabsKey, true).toBool(); }

inline bool auto_connect() { return QSettings().value(AutoConnectKey, false).toBool(); }

} // namespace lith_models::preferences
