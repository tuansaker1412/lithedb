use super::*;

use sqlx::ValueRef;

impl PostgresDriver {
    /// Expects a row from the simple query protocol, where every value is text.
    pub(super) fn row_to_strings(row: &sqlx::postgres::PgRow) -> Vec<Option<String>> {
        row.columns()
            .iter()
            .enumerate()
            .map(|(idx, column)| {
                let value = row.try_get_raw(idx).ok()?;
                if value.is_null() {
                    return None;
                }
                let text = match value.as_str() {
                    Ok(text) => text,
                    Err(error) => return Some(format!("<unreadable value: {error}>")),
                };
                // The table view casts to text, which spells booleans out.
                Some(match (column.type_info().name(), text) {
                    ("BOOL", "t") => "true".to_string(),
                    ("BOOL", "f") => "false".to_string(),
                    _ => text.to_string(),
                })
            })
            .collect()
    }
}
