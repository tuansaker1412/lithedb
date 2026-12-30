use super::driver::{CellValue, TemporalKind};
use crate::config::connection::DriverType;

/// The type name without its length or attributes, in lower case.
pub(crate) fn base_type(data_type: &str) -> String {
    let end = data_type.find(['(', ' ']).unwrap_or(data_type.len());
    data_type[..end].to_ascii_lowercase()
}

pub(crate) fn is_mysql_binary(data_type: &str) -> bool {
    matches!(
        base_type(data_type).as_str(),
        "blob" | "tinyblob" | "mediumblob" | "longblob" | "binary" | "varbinary" | "bit"
    )
}

pub(crate) fn is_boolean(driver: &DriverType, data_type: &str) -> bool {
    let data_type = data_type.trim().to_ascii_lowercase();
    match driver {
        DriverType::MySQL => data_type.starts_with("tinyint(1)"),
        _ => matches!(data_type.as_str(), "boolean" | "bool"),
    }
}

pub(crate) fn is_number(text: &str) -> bool {
    let digits = text.strip_prefix('-').unwrap_or(text);
    let starts_well = digits.starts_with(|c: char| c.is_ascii_digit())
        && !(digits.len() > 1 && digits.starts_with('0') && digits.as_bytes()[1].is_ascii_digit());
    starts_well
        && text.trim_end() == text
        && serde_json::from_str::<serde_json::Number>(text).is_ok()
}

pub(crate) fn is_numeric_type(data_type: &str) -> bool {
    let base = base_type(data_type);
    base != "interval"
        && base != "point"
        && [
            "int", "serial", "numeric", "decimal", "real", "double", "float",
        ]
        .iter()
        .any(|name| base.contains(name))
        && !base.contains("range")
        && !data_type.contains('[')
}

/// The digits of a value shown as `0x...`.
fn hex_digits(value: &str) -> Option<&str> {
    let digits = value
        .strip_prefix("0x")
        .or_else(|| value.strip_prefix("0X"))?;
    digits
        .bytes()
        .all(|b| b.is_ascii_hexdigit())
        .then_some(digits)
}

/// A string literal that means the same in every configuration of the server.
pub(crate) fn quote_string(driver: &DriverType, text: &str) -> String {
    let quoted = text.replace('\'', "''");
    match driver {
        DriverType::PostgreSQL if text.contains('\\') => {
            format!("E'{}'", quoted.replace('\\', "\\\\"))
        }
        // Whether a backslash escapes depends on sql_mode, so it is never sent as is.
        DriverType::MySQL if text.contains('\\') => {
            format!("CONVERT(0x{} USING utf8mb4)", hex::encode(text))
        }
        _ => format!("'{quoted}'"),
    }
}

fn number_for_boolean(value: &str) -> &str {
    match value.trim().to_ascii_lowercase().as_str() {
        "true" | "t" | "yes" => "1",
        "false" | "f" | "no" => "0",
        _ => value,
    }
}

/// A value as SQL, keeping the type of its column.
pub(crate) fn typed_value(driver: &DriverType, data_type: &str, value: &str) -> String {
    match driver {
        DriverType::PostgreSQL => {
            let text = quote_string(driver, value);
            if data_type.trim().is_empty() {
                text
            } else {
                format!("CAST({text} AS {})", data_type.trim())
            }
        }
        DriverType::MySQL => match hex_digits(value) {
            Some("") if is_mysql_binary(data_type) => "''".to_string(),
            Some(digits) if is_mysql_binary(data_type) => format!("0x{digits}"),
            _ if is_boolean(driver, data_type) => quote_string(driver, number_for_boolean(value)),
            _ => quote_string(driver, value),
        },
        DriverType::SQLite => match hex_digits(value) {
            Some(digits) if base_type(data_type).contains("blob") && digits.len() % 2 == 0 => {
                format!("x'{digits}'")
            }
            _ if is_boolean(driver, data_type) => quote_string(driver, number_for_boolean(value)),
            _ => quote_string(driver, value),
        },
    }
}

/// A value to store. `NOW()` in a date or time column means the current time.
pub(crate) fn cell_value(driver: &DriverType, cell: &CellValue) -> String {
    let Some(value) = &cell.value else {
        return "NULL".to_string();
    };
    if cell.uses_now_keyword() {
        let sqlite = *driver == DriverType::SQLite;
        match cell.temporal_kind() {
            Some(TemporalKind::Date) if sqlite => return "DATE('now')".to_string(),
            Some(TemporalKind::Time) if sqlite => return "TIME('now')".to_string(),
            Some(TemporalKind::Date) => return "CURRENT_DATE".to_string(),
            Some(TemporalKind::Time) => return "CURRENT_TIME".to_string(),
            Some(TemporalKind::DateTime) if sqlite => return "CURRENT_TIMESTAMP".to_string(),
            Some(TemporalKind::DateTime) => return "NOW()".to_string(),
            None => {}
        }
    }
    typed_value(driver, &cell.data_type, value)
}

/// Compares a column with a value the way the grid shows it.
pub(crate) fn equals(driver: &DriverType, column: &str, data_type: &str, value: &str) -> String {
    let base = base_type(data_type);
    let text = quote_string(driver, value);
    match driver {
        // These types have no equality operator.
        DriverType::PostgreSQL
            if matches!(
                base.as_str(),
                "json" | "xml" | "point" | "line" | "lseg" | "box" | "path" | "polygon" | "circle"
            ) =>
        {
            format!("{column}::text = {text}")
        }
        // A FLOAT is stored less precisely than the number it is compared with.
        DriverType::MySQL if matches!(base.as_str(), "json" | "float" | "double") => {
            format!("CAST({column} AS CHAR) = {text}")
        }
        // Without a type affinity SQLite never finds 1 equal to '1'.
        DriverType::SQLite if base.is_empty() || base.contains("blob") => format!(
            "(CAST({column} AS TEXT) = {text} OR \
             (typeof({column}) = 'blob' AND '0x' || lower(hex({column})) = lower({text})))"
        ),
        _ => format!("{column} = {}", typed_value(driver, data_type, value)),
    }
}

/// A literal for an exported INSERT, readable by the usual command line clients.
pub(crate) fn export_literal(driver: &DriverType, data_type: &str, value: &str) -> String {
    if is_numeric_type(data_type) && is_number(value) {
        return value.to_string();
    }
    match driver {
        DriverType::MySQL if is_mysql_binary(data_type) => typed_value(driver, data_type, value),
        DriverType::MySQL => format!("'{}'", value.replace('\\', "\\\\").replace('\'', "''")),
        _ => quote_string(driver, value),
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn strings_are_quoted_for_each_engine_test() {
        assert_eq!(quote_string(&DriverType::SQLite, "a'\\"), "'a''\\'");
        assert_eq!(quote_string(&DriverType::PostgreSQL, "a'\\"), "E'a''\\\\'");
        assert_eq!(
            quote_string(&DriverType::MySQL, "\\'"),
            "CONVERT(0x5c27 USING utf8mb4)"
        );
        assert_eq!(
            export_literal(&DriverType::MySQL, "text", "\\'"),
            "'\\\\'''"
        );
    }

    #[test]
    fn numbers_keep_their_text_test() {
        for number in ["0", "-1.50", "1e20", "123456789012345678901234567890"] {
            assert!(is_number(number), "{number}");
        }
        for text in ["", "NaN", "Infinity", "007", "1 ", "0x1", "-", "+1"] {
            assert!(!is_number(text), "{text}");
        }
        assert!(is_numeric_type("bigint(20) unsigned"));
        assert!(!is_numeric_type("integer[]"));
        assert!(!is_numeric_type("interval"));
        assert!(!is_numeric_type("int4range"));
    }

    #[test]
    fn binary_values_are_written_as_bytes_test() {
        let mysql = |value| typed_value(&DriverType::MySQL, "binary(16)", value);
        assert_eq!(mysql("0x0AFF"), "0x0AFF");
        assert_eq!(mysql("0x"), "''");
        assert_eq!(mysql("0xzz"), "'0xzz'");
        assert_eq!(typed_value(&DriverType::SQLite, "BLOB", "0x0a"), "x'0a'");
        assert_eq!(typed_value(&DriverType::SQLite, "TEXT", "0x0a"), "'0x0a'");
    }
}
