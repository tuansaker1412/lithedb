#pragma once

#include <Qt>

namespace lith_models {

inline constexpr int RoleKind = Qt::UserRole + 1;
inline constexpr int RoleConnectionId = Qt::UserRole + 2;
inline constexpr int RoleDatabase = Qt::UserRole + 3;
inline constexpr int RoleTable = Qt::UserRole + 4;
inline constexpr int RoleDriver = Qt::UserRole + 5;
inline constexpr int RoleBaseName = Qt::UserRole + 6;
inline constexpr int RoleSchema = Qt::UserRole + 11;
/// Branch name understood by the bridge, such as `tables`.
inline constexpr int RoleGroup = Qt::UserRole + 12;
/// The object as the bridge described it.
inline constexpr int RoleObject = Qt::UserRole + 13;
/// Number of the request that fills the branch; 0 when it has not been loaded.
inline constexpr int RoleLoad = Qt::UserRole + 14;

/// Settings of a connection as the bridge described them.
inline constexpr int RoleSettings = Qt::UserRole + 15;

} // namespace lith_models
