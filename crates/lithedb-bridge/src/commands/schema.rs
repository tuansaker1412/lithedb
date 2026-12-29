use lithedb_core::config::connection::DriverType;
use lithedb_core::db::catalog::TableRef;

use crate::payloads::{SchemaDatabase, StructurePayload};
use crate::support::with_connected_state;

pub fn list_schema(connection_id: &str) -> Result<Vec<SchemaDatabase>, String> {
    with_connected_state(connection_id, |state, connection| async move {
        let databases = state.list_schema().await?;
        if matches!(connection.driver, DriverType::SQLite) {
            return Ok(databases
                .into_iter()
                .map(|(database, tables)| SchemaDatabase { database, tables })
                .collect());
        }

        if databases.len() == 1 && !databases[0].1.is_empty() {
            return Ok(databases
                .into_iter()
                .map(|(database, tables)| SchemaDatabase { database, tables })
                .collect());
        }

        let mut out = Vec::new();
        for (database, _tables) in databases {
            state.use_database(&database).await?;
            let tables = state.list_tables_for(&database).await?;
            out.push(SchemaDatabase { database, tables });
        }
        Ok(out)
    })
}

pub fn table_structure(
    connection_id: &str,
    database: &str,
    table: &str,
) -> Result<StructurePayload, String> {
    with_connected_state(connection_id, |state, _| async move {
        if !database.is_empty() {
            state.use_database(database).await?;
        }
        let table = TableRef::from(table);
        let columns = state.list_columns(database, &table).await?;
        let foreign_keys = state.list_foreign_keys(database, &table).await?;
        let indexes = state.list_indexes(database, &table).await?;
        Ok(StructurePayload::new(columns, foreign_keys, indexes))
    })
}
