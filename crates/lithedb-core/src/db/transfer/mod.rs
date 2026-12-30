//! Moves whole tables between a database and files, one row at a time.

pub mod csv;
mod export;
mod import;

pub use export::{export_table, ExportFormat, ExportOptions};
pub use import::{import_csv, preview_csv, ColumnMapping, CsvPreview, ImportOptions};

/// Called with the number of rows done so far.
pub type Progress<'a> = &'a (dyn Fn(u64) + Send + Sync);

fn delimiter_byte(delimiter: &str) -> Result<u8, String> {
    match delimiter.as_bytes() {
        [byte] if !matches!(byte, b'"' | b'\n' | b'\r') && byte.is_ascii() => Ok(*byte),
        _ => Err("The delimiter must be a single character".to_string()),
    }
}
