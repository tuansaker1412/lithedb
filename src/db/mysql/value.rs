use super::*;

impl MySqlDriver {
    /// Reads a name from the server catalog. sqlx 0.8 reports text with a `_bin` collation,
    /// which MySQL 8 uses for its catalog, as binary and refuses to decode it as a string.
    pub(super) fn text(row: &sqlx::mysql::MySqlRow, idx: usize) -> Option<String> {
        row.try_get_unchecked::<String, _>(idx).ok()
    }

    /// The same limitation makes text and binary columns look alike in query results, so
    /// readable content is shown as text and everything else as hex.
    fn bytes_to_string(bytes: Vec<u8>) -> String {
        match std::str::from_utf8(&bytes) {
            Ok(text) if !text.contains(|c: char| c.is_control() && !"\t\r\n".contains(c)) => {
                text.to_string()
            }
            _ => format!("0x{}", hex::encode(bytes)),
        }
    }

    pub(super) fn row_to_strings(row: &sqlx::mysql::MySqlRow) -> Vec<Option<String>> {
        row.columns()
            .iter()
            .enumerate()
            .map(|(idx, col)| Self::value_to_string(row, idx, col.type_info().name()))
            .collect()
    }

    pub(super) fn value_to_string(
        row: &sqlx::mysql::MySqlRow,
        idx: usize,
        type_name: &str,
    ) -> Option<String> {
        let upper = type_name.to_ascii_uppercase();
        match upper.as_str() {
            "BOOLEAN" | "BOOL" | "TINYINT(1)" | "TINYINT" => row
                .try_get::<Option<i8>, _>(idx)
                .ok()
                .flatten()
                .map(|v| v.to_string()),
            "SMALLINT" => row
                .try_get::<Option<i16>, _>(idx)
                .ok()
                .flatten()
                .map(|v| v.to_string()),
            "MEDIUMINT" | "INT" | "INTEGER" => row
                .try_get::<Option<i32>, _>(idx)
                .ok()
                .flatten()
                .map(|v| v.to_string()),
            "BIGINT" => row
                .try_get::<Option<i64>, _>(idx)
                .ok()
                .flatten()
                .map(|v| v.to_string()),
            "TINYINT UNSIGNED" => row
                .try_get::<Option<u8>, _>(idx)
                .ok()
                .flatten()
                .map(|v| v.to_string()),
            "SMALLINT UNSIGNED" => row
                .try_get::<Option<u16>, _>(idx)
                .ok()
                .flatten()
                .map(|v| v.to_string()),
            "MEDIUMINT UNSIGNED" | "INT UNSIGNED" => row
                .try_get::<Option<u32>, _>(idx)
                .ok()
                .flatten()
                .map(|v| v.to_string()),
            "BIGINT UNSIGNED" => row
                .try_get::<Option<u64>, _>(idx)
                .ok()
                .flatten()
                .map(|v| v.to_string()),
            "FLOAT" => row
                .try_get::<Option<f32>, _>(idx)
                .ok()
                .flatten()
                .map(|v| v.to_string()),
            "DOUBLE" => row
                .try_get::<Option<f64>, _>(idx)
                .ok()
                .flatten()
                .map(|v| v.to_string()),
            "BLOB" | "TINYBLOB" | "MEDIUMBLOB" | "LONGBLOB" | "VARBINARY" | "BINARY" => row
                .try_get::<Option<Vec<u8>>, _>(idx)
                .ok()
                .flatten()
                .map(Self::bytes_to_string),
            "DATE" => row
                .try_get::<Option<chrono::NaiveDate>, _>(idx)
                .ok()
                .flatten()
                .map(|v| v.to_string()),
            "TIME" => row
                .try_get::<Option<sqlx::mysql::types::MySqlTime>, _>(idx)
                .ok()
                .flatten()
                .map(|v| v.to_string()),
            "DATETIME" | "TIMESTAMP" => row
                .try_get::<Option<chrono::NaiveDateTime>, _>(idx)
                .ok()
                .flatten()
                .map(|v| v.format("%Y-%m-%d %H:%M:%S%.f").to_string()),
            _ => row
                .try_get::<Option<String>, _>(idx)
                .ok()
                .flatten()
                .or_else(|| {
                    row.try_get::<Option<i64>, _>(idx)
                        .ok()
                        .flatten()
                        .map(|v| v.to_string())
                }),
        }
    }
}
