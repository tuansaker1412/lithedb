use std::fs::{self, File};
use std::io::{BufWriter, Write};
use std::path::{Path, PathBuf};
use std::time::{Duration, Instant};

use serde::Deserialize;
use tokio::sync::watch;

use super::csv::write_field;
use super::{delimiter_byte, Progress};
use crate::config::connection::DriverType;
use crate::db::catalog::TableRef;
use crate::db::ddl::{quote_ident, quote_table};
use crate::db::driver::{ColumnInfo, DatabaseDriver};
use crate::db::literal::{base_type, export_literal, is_boolean, is_number, is_numeric_type};
use crate::db::rows::{select_sql, Select, TableQuery};
use crate::db::session::{stream_cancellable, QueryError, QuerySession, RowSink};

const PROGRESS_INTERVAL: Duration = Duration::from_millis(200);
const ROWS_PER_INSERT: u64 = 100;

#[derive(Debug, Clone, Copy, PartialEq, Eq, Deserialize)]
#[serde(rename_all = "snake_case")]
pub enum ExportFormat {
    Csv,
    Json,
    Sql,
}

#[derive(Debug, Clone, Deserialize)]
pub struct ExportOptions {
    pub path: PathBuf,
    pub format: ExportFormat,
    #[serde(default = "comma")]
    pub delimiter: String,
    #[serde(default = "yes")]
    pub header: bool,
    /// Excel reads a CSV file as UTF-8 only when it starts with a byte order mark.
    #[serde(default)]
    pub byte_order_mark: bool,
}

fn comma() -> String {
    ",".to_string()
}

fn yes() -> bool {
    true
}

/// Removes an unfinished file unless it is kept.
struct PartialFile(Option<PathBuf>);

impl PartialFile {
    fn next_to(path: &Path) -> Result<Self, String> {
        let name = path
            .file_name()
            .ok_or("Choose a file to export to")?
            .to_string_lossy();
        let partial = format!(".{name}.{}.part", std::process::id());
        Ok(Self(Some(path.with_file_name(partial))))
    }

    fn path(&self) -> &Path {
        self.0.as_deref().unwrap_or(Path::new(""))
    }

    fn keep_as(mut self, path: &Path) -> Result<(), String> {
        fs::rename(self.path(), path).map_err(|e| e.to_string())?;
        self.0 = None;
        Ok(())
    }
}

impl Drop for PartialFile {
    fn drop(&mut self) {
        if let Some(path) = &self.0 {
            let _ = fs::remove_file(path);
        }
    }
}

struct Writer<'a> {
    out: BufWriter<File>,
    driver: DriverType,
    options: &'a ExportOptions,
    columns: &'a [ColumnInfo],
    delimiter: char,
    insert: String,
    line: String,
    rows: u64,
    progress: Progress<'a>,
    reported: Instant,
}

impl Writer<'_> {
    fn start(&mut self) -> Result<(), String> {
        self.line.clear();
        match self.options.format {
            ExportFormat::Csv => {
                if self.options.byte_order_mark {
                    self.line.push('\u{feff}');
                }
                if self.options.header {
                    for (index, column) in self.columns.iter().enumerate() {
                        if index > 0 {
                            self.line.push(self.delimiter);
                        }
                        write_field(&mut self.line, Some(&column.name), self.delimiter);
                    }
                    self.line.push('\n');
                }
            }
            ExportFormat::Json => self.line.push('['),
            ExportFormat::Sql => {}
        }
        self.flush_line()
    }

    fn finish(&mut self) -> Result<(), String> {
        self.line.clear();
        self.line.push_str(match self.options.format {
            ExportFormat::Csv => "",
            ExportFormat::Json if self.rows == 0 => "]\n",
            ExportFormat::Json => "\n]\n",
            ExportFormat::Sql if self.rows == 0 => "",
            ExportFormat::Sql => ";\n",
        });
        self.flush_line()?;
        self.out.flush().map_err(|e| e.to_string())
    }

    fn flush_line(&mut self) -> Result<(), String> {
        self.out
            .write_all(self.line.as_bytes())
            .map_err(|e| format!("Could not write the file: {e}"))
    }

    fn write_json(&mut self, values: &[Option<String>]) {
        self.line
            .push_str(if self.rows == 0 { "\n  {" } else { ",\n  {" });
        for (index, (column, value)) in self.columns.iter().zip(values).enumerate() {
            if index > 0 {
                self.line.push_str(", ");
            }
            push_json_string(&mut self.line, &column.name);
            self.line.push_str(": ");
            match value {
                None => self.line.push_str("null"),
                Some(value) => push_json_value(&mut self.line, &self.driver, column, value),
            }
        }
        self.line.push('}');
    }

    fn write_insert(&mut self, values: &[Option<String>]) {
        if self.rows.is_multiple_of(ROWS_PER_INSERT) {
            if self.rows > 0 {
                self.line.push_str(";\n");
            }
            self.line.push_str(&self.insert);
        } else {
            self.line.push(',');
        }
        self.line.push_str("\n    (");
        for (index, (column, value)) in self.columns.iter().zip(values).enumerate() {
            if index > 0 {
                self.line.push_str(", ");
            }
            match value {
                None => self.line.push_str("NULL"),
                // SQLite already wrote these as literals.
                Some(value) if self.driver == DriverType::SQLite => self.line.push_str(value),
                Some(value) => {
                    let literal = export_literal(&self.driver, &column.data_type, value);
                    self.line.push_str(&literal);
                }
            }
        }
        self.line.push(')');
    }
}

fn push_json_string(out: &mut String, text: &str) {
    out.push_str(&serde_json::Value::from(text).to_string());
}

fn push_json_value(out: &mut String, driver: &DriverType, column: &ColumnInfo, value: &str) {
    let data_type = &column.data_type;
    let number = is_numeric_type(data_type) && is_number(value);
    // MySQL has no boolean type, so its values stay numbers.
    let boolean = *driver != DriverType::MySQL
        && is_boolean(driver, data_type)
        && matches!(value, "true" | "false");
    let json = matches!(base_type(data_type).as_str(), "json" | "jsonb")
        && serde_json::from_str::<serde::de::IgnoredAny>(value).is_ok();
    if number || boolean || json {
        out.push_str(value);
    } else {
        push_json_string(out, value);
    }
}

impl RowSink for Writer<'_> {
    fn row(&mut self, values: Vec<Option<String>>) -> Result<(), String> {
        self.line.clear();
        match self.options.format {
            ExportFormat::Csv => {
                for (index, value) in values.iter().enumerate() {
                    if index > 0 {
                        self.line.push(self.delimiter);
                    }
                    write_field(&mut self.line, value.as_deref(), self.delimiter);
                }
                self.line.push('\n');
            }
            ExportFormat::Json => self.write_json(&values),
            ExportFormat::Sql => self.write_insert(&values),
        }
        self.flush_line()?;
        self.rows += 1;
        if self.reported.elapsed() >= PROGRESS_INTERVAL {
            self.reported = Instant::now();
            (self.progress)(self.rows);
        }
        Ok(())
    }
}

/// Writes the rows that match `query` to a file and returns how many there were. The file
/// only appears once it is complete.
pub async fn export_table(
    driver: &dyn DatabaseDriver,
    session: &mut dyn QuerySession,
    table: &TableRef,
    query: &TableQuery,
    options: &ExportOptions,
    progress: Progress<'_>,
    signal: watch::Receiver<bool>,
) -> Result<u64, QueryError> {
    let failed = QueryError::Failed;
    let delimiter = delimiter_byte(&options.delimiter).map_err(failed)?;
    let dialect = driver.driver_type();
    let all = driver.list_columns("", table).await.map_err(failed)?;
    if all.is_empty() {
        return Err(failed("The table has no columns to export".to_string()));
    }
    // The database computes generated columns again on import.
    let sql_format = options.format == ExportFormat::Sql;
    let columns: Vec<ColumnInfo> = all
        .iter()
        .filter(|c| !(sql_format && c.generated))
        .cloned()
        .collect();
    let select = if sql_format {
        Select::Literals
    } else {
        Select::All
    };
    let sql = select_sql(&dialect, table, &all, &columns, query, select).map_err(failed)?;
    let names: Vec<String> = columns
        .iter()
        .map(|c| quote_ident(&dialect, &c.name))
        .collect();

    let partial = PartialFile::next_to(&options.path).map_err(failed)?;
    let file = File::create(partial.path())
        .map_err(|e| failed(format!("Could not create the file: {e}")))?;
    let mut writer = Writer {
        out: BufWriter::new(file),
        insert: format!(
            "INSERT INTO {} ({}) VALUES",
            quote_table(&dialect, table),
            names.join(", ")
        ),
        driver: dialect,
        options,
        columns: &columns,
        delimiter: char::from(delimiter),
        line: String::new(),
        rows: 0,
        progress,
        reported: Instant::now(),
    };
    writer.start().map_err(failed)?;
    stream_cancellable(session, &sql, &mut writer, signal).await?;
    writer.finish().map_err(failed)?;
    let rows = writer.rows;
    drop(writer);
    partial.keep_as(&options.path).map_err(failed)?;
    Ok(rows)
}
