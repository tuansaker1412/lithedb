use std::fs::File;
use std::io::{BufRead, BufReader, Read, Seek};
use std::path::{Path, PathBuf};
use std::time::{Duration, Instant};

use serde::{Deserialize, Serialize};
use tokio::sync::watch;

use super::csv::{detect_delimiter, CsvReader, Field};
use super::{delimiter_byte, Progress};
use crate::config::connection::DriverType;
use crate::db::catalog::TableRef;
use crate::db::driver::CellValue;
use crate::db::rows::insert_sql;
use crate::db::session::{finish_transaction, run_cancellable, QueryError, QuerySession};

const PROGRESS_INTERVAL: Duration = Duration::from_millis(200);
const BATCH_ROWS: usize = 500;
const BATCH_BYTES: usize = 1024 * 1024;
const PREVIEW_ROWS: usize = 20;
const SAVEPOINT: &str = "lithedb_import";

#[derive(Debug, Clone, Deserialize)]
pub struct ColumnMapping {
    /// Position of the value in each row of the file.
    pub field: usize,
    pub column: String,
    #[serde(default)]
    pub data_type: String,
}

#[derive(Debug, Clone, Deserialize)]
pub struct ImportOptions {
    pub path: PathBuf,
    pub delimiter: String,
    pub header: bool,
    /// A value that is empty and not quoted becomes NULL instead of an empty string.
    pub empty_is_null: bool,
    pub mapping: Vec<ColumnMapping>,
}

#[derive(Debug, Clone, PartialEq, Eq, Serialize)]
pub struct CsvPreview {
    pub delimiter: String,
    pub rows: Vec<Vec<String>>,
}

fn open(path: &Path) -> Result<BufReader<File>, String> {
    File::open(path)
        .map(BufReader::new)
        .map_err(|e| format!("Could not open the file: {e}"))
}

/// Reads the first rows. Without a delimiter, it is guessed from the first line.
pub fn preview_csv(path: &Path, delimiter: Option<&str>) -> Result<CsvPreview, String> {
    let mut file = open(path)?;
    let delimiter = match delimiter.filter(|d| !d.is_empty()) {
        Some(delimiter) => delimiter.to_string(),
        None => {
            let mut line = Vec::new();
            (&mut file)
                .take(64 * 1024)
                .read_until(b'\n', &mut line)
                .map_err(|e| e.to_string())?;
            file.rewind().map_err(|e| e.to_string())?;
            detect_delimiter(&String::from_utf8_lossy(&line)).to_string()
        }
    };
    let mut reader = CsvReader::new(file, delimiter_byte(&delimiter)?)?;
    let mut rows = Vec::new();
    while rows.len() < PREVIEW_ROWS {
        match reader.read()? {
            Some(row) => rows.push(row.into_iter().map(|field| field.text).collect()),
            None => break,
        }
    }
    if rows.is_empty() {
        return Err("The file is empty".to_string());
    }
    Ok(CsvPreview { delimiter, rows })
}

struct Batch {
    rows: Vec<Vec<CellValue>>,
    lines: Vec<u64>,
    bytes: usize,
}

/// Adds the rows of a CSV file to a table in one transaction and returns how many there were.
pub async fn import_csv(
    session: &mut dyn QuerySession,
    driver: &DriverType,
    table: &TableRef,
    options: &ImportOptions,
    progress: Progress<'_>,
    signal: watch::Receiver<bool>,
) -> Result<u64, QueryError> {
    if options.mapping.is_empty() {
        return Err(QueryError::Failed(
            "Map at least one column of the file".to_string(),
        ));
    }
    session.set_autocommit(false).await?;
    let mut rows = 0;
    let result = insert_all(
        session, driver, table, options, progress, &signal, &mut rows,
    )
    .await;
    finish_transaction(session, result, &signal).await?;
    Ok(rows)
}

async fn insert_all(
    session: &mut dyn QuerySession,
    driver: &DriverType,
    table: &TableRef,
    options: &ImportOptions,
    progress: Progress<'_>,
    signal: &watch::Receiver<bool>,
    rows: &mut u64,
) -> Result<(), QueryError> {
    let failed = QueryError::Failed;
    let delimiter = delimiter_byte(&options.delimiter).map_err(failed)?;
    let file = open(&options.path).map_err(failed)?;
    let mut reader = CsvReader::new(file, delimiter).map_err(failed)?;
    let mut width = None;
    if options.header {
        width = reader.read().map_err(failed)?.map(|header| header.len());
    }
    let mut reported = Instant::now();
    let mut batch = Batch {
        rows: Vec::new(),
        lines: Vec::new(),
        bytes: 0,
    };
    loop {
        let record = reader.read().map_err(failed)?;
        let done = record.is_none();
        if let Some(record) = record {
            let expected = *width.get_or_insert(record.len());
            let blank = record.len() == 1 && record[0].text.is_empty() && !record[0].quoted;
            if blank && expected > 1 {
                continue;
            }
            if record.len() != expected {
                return Err(failed(format!(
                    "Line {}: expected {expected} values but found {}",
                    reader.line(),
                    record.len()
                )));
            }
            batch.bytes += record.iter().map(|f| f.text.len()).sum::<usize>();
            batch.lines.push(reader.line());
            batch.rows.push(cells(&record, options).map_err(failed)?);
        }
        let full = batch.rows.len() >= BATCH_ROWS || batch.bytes >= BATCH_BYTES;
        if !batch.rows.is_empty() && (full || done) {
            insert_batch(session, driver, table, &batch, signal).await?;
            *rows += batch.rows.len() as u64;
            batch.rows.clear();
            batch.lines.clear();
            batch.bytes = 0;
            if reported.elapsed() >= PROGRESS_INTERVAL {
                reported = Instant::now();
                progress(*rows);
            }
        }
        if done {
            return Ok(());
        }
    }
}

fn cells(record: &[Field], options: &ImportOptions) -> Result<Vec<CellValue>, String> {
    options
        .mapping
        .iter()
        .map(|mapping| {
            let field = record
                .get(mapping.field)
                .ok_or_else(|| format!("The file has no column {}", mapping.field + 1))?;
            let missing = options.empty_is_null && field.text.is_empty() && !field.quoted;
            Ok(CellValue {
                column: mapping.column.clone(),
                data_type: mapping.data_type.clone(),
                value: (!missing).then(|| field.text.clone()),
            })
        })
        .collect()
}

/// Inserts a batch at once. When that fails, its rows are tried one by one to find the line
/// to report; the caller then rolls everything back.
async fn insert_batch(
    session: &mut dyn QuerySession,
    driver: &DriverType,
    table: &TableRef,
    batch: &Batch,
    signal: &watch::Receiver<bool>,
) -> Result<(), QueryError> {
    session.run(&format!("SAVEPOINT {SAVEPOINT}"), 0).await?;
    let sql = insert_sql(driver, table, &batch.rows);
    let error = match run_cancellable(session, &sql, 0, signal.clone()).await {
        Ok(_) => {
            session
                .run(&format!("RELEASE SAVEPOINT {SAVEPOINT}"), 0)
                .await?;
            return Ok(());
        }
        Err(QueryError::Failed(message)) => message,
        Err(other) => return Err(other),
    };
    let rollback = format!("ROLLBACK TO SAVEPOINT {SAVEPOINT}");
    if session.run(&rollback, 0).await.is_ok() {
        for (row, line) in batch.rows.iter().zip(&batch.lines) {
            let sql = insert_sql(driver, table, std::slice::from_ref(row));
            match run_cancellable(session, &sql, 0, signal.clone()).await {
                Ok(_) => {}
                Err(QueryError::Failed(message)) => {
                    return Err(QueryError::Failed(format!("Line {line}: {message}")))
                }
                Err(other) => return Err(other),
            }
        }
    }
    let first = batch.lines.first().copied().unwrap_or_default();
    Err(QueryError::Failed(format!("After line {first}: {error}")))
}
