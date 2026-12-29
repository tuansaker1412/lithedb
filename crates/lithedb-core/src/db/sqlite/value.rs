use super::*;

use sqlx::ValueRef;

impl SqliteDriver {
    /// SQLite stores any type in any column, so the type of the value decides, not the
    /// declared type of the column.
    pub(super) fn value_to_string(
        row: &sqlx::sqlite::SqliteRow,
        idx: usize,
        declared_type: &str,
    ) -> Option<String> {
        let value = row.try_get_raw(idx).ok()?;
        if value.is_null() {
            return None;
        }
        let stored_type = value.type_info().name().to_string();
        let text = match stored_type.as_str() {
            "INTEGER" => row.try_get_unchecked::<i64, _>(idx).map(|v| {
                if declared_type.eq_ignore_ascii_case("BOOLEAN") {
                    (v != 0).to_string()
                } else {
                    v.to_string()
                }
            }),
            "REAL" => row.try_get_unchecked::<f64, _>(idx).map(|v| v.to_string()),
            "BLOB" => row
                .try_get_unchecked::<Vec<u8>, _>(idx)
                .map(|v| format!("0x{}", hex::encode(v))),
            _ => row.try_get_unchecked::<String, _>(idx),
        };
        Some(text.unwrap_or_else(|error| format!("<unreadable value: {error}>")))
    }
}
