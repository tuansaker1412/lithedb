#pragma once

namespace lith_models {

/// What the user asked for in the context menu of the schema tree.
enum class SchemaAction {
    Open,
    ViewDdl,
    NewTable,
    RenameTable,
    TruncateTable,
    DropTable,
    Refresh,
};

} // namespace lith_models
