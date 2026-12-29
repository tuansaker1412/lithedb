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

    /// Expects a row from the text protocol, where every value is text or raw bytes.
    pub(super) fn row_to_strings(row: &sqlx::mysql::MySqlRow) -> Vec<Option<String>> {
        row.columns()
            .iter()
            .enumerate()
            .map(|(idx, column)| {
                let bytes = row.try_get_unchecked::<Option<Vec<u8>>, _>(idx).ok()??;
                Some(Self::value_to_string(bytes, column.type_info().name()))
            })
            .collect()
    }

    fn value_to_string(bytes: Vec<u8>, type_name: &str) -> String {
        match type_name {
            "BIT" => {
                let number = bytes.iter().fold(0u64, |n, byte| n << 8 | u64::from(*byte));
                format!("0x{number:X}")
            }
            "GEOMETRY" => format!("0x{}", hex::encode(bytes)),
            "BINARY" | "VARBINARY" | "TINYBLOB" | "BLOB" | "MEDIUMBLOB" | "LONGBLOB" => {
                Self::bytes_to_string(bytes)
            }
            _ => String::from_utf8(bytes)
                .unwrap_or_else(|error| format!("0x{}", hex::encode(error.into_bytes()))),
        }
    }
}
