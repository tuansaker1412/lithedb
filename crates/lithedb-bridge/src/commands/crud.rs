use lithedb_core::db::driver::CellValue;
use lithedb_core::db::rows::RowChange;

use crate::support::with_connected_state;

pub fn insert_row(
    connection_id: &str,
    database: &str,
    table: &str,
    values_json: &str,
) -> Result<u64, String> {
    let values = parse_cell_values(values_json)?;
    save_row(connection_id, database, table, RowChange::Insert { values })
}

pub fn update_row(
    connection_id: &str,
    database: &str,
    table: &str,
    changes_json: &str,
    keys_json: &str,
) -> Result<u64, String> {
    let values = parse_cell_values(changes_json)?;
    let keys = parse_cell_values(keys_json)?;
    let change = RowChange::Update { values, keys };
    save_row(connection_id, database, table, change)
}

pub fn delete_row(
    connection_id: &str,
    database: &str,
    table: &str,
    keys_json: &str,
) -> Result<u64, String> {
    let keys = parse_cell_values(keys_json)?;
    save_row(connection_id, database, table, RowChange::Delete { keys })
}

fn save_row(
    connection_id: &str,
    database: &str,
    table: &str,
    change: RowChange,
) -> Result<u64, String> {
    with_connected_state(connection_id, |state, _| async move {
        if !database.is_empty() {
            state.use_database(database).await?;
        }
        state.driver()?.save_rows(&table.into(), &[change]).await
    })
}

fn parse_cell_values(json: &str) -> Result<Vec<CellValue>, String> {
    serde_json::from_str(json).map_err(|err| err.to_string())
}
