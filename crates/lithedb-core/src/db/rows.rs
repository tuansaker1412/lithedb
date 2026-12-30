use serde::Deserialize;
use tokio::sync::watch;

use super::catalog::TableRef;
use super::ddl::{quote_ident, quote_table};
use super::driver::{CellValue, ColumnInfo};
use super::literal::{base_type, cell_value, equals, is_mysql_binary, quote_string, typed_value};
use super::session::{finish_transaction, run_cancellable, QueryError, QuerySession};
use super::sql_text;
use crate::config::connection::DriverType;

#[derive(Debug, Clone, Copy, PartialEq, Eq, Deserialize)]
#[serde(rename_all = "snake_case")]
pub enum FilterOperator {
    Equals,
    NotEquals,
    Less,
    LessOrEqual,
    Greater,
    GreaterOrEqual,
    Contains,
    StartsWith,
    IsNull,
    IsNotNull,
}

#[derive(Debug, Clone, PartialEq, Eq, Deserialize)]
pub struct ColumnFilter {
    pub column: String,
    pub operator: FilterOperator,
    #[serde(default)]
    pub value: String,
}

/// Which rows of a table to read, and in what order.
#[derive(Debug, Clone, Default, PartialEq, Eq, Deserialize)]
#[serde(default)]
pub struct TableQuery {
    pub filters: Vec<ColumnFilter>,
    /// A condition written by the user, without the word WHERE.
    pub condition: String,
    pub sort_column: String,
    pub descending: bool,
}

impl TableQuery {
    pub fn sorted_by(column: &str) -> Self {
        Self {
            sort_column: column.to_string(),
            ..Self::default()
        }
    }
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Select {
    Page {
        offset: u64,
        limit: u64,
    },
    Count,
    /// Every row, as text.
    All,
    /// Every row, with SQLite values already written as SQL literals.
    Literals,
}

fn filter_sql(
    driver: &DriverType,
    filter: &ColumnFilter,
    columns: &[ColumnInfo],
) -> Result<String, String> {
    let info = columns
        .iter()
        .find(|c| c.name == filter.column)
        .ok_or_else(|| format!("Column \"{}\" was not found", filter.column))?;
    let column = quote_ident(driver, &info.name);
    let compare = |operator: &str| {
        let value = typed_value(driver, &info.data_type, &filter.value);
        format!("{column} {operator} {value}")
    };
    let like = |prefix: &str| {
        let mut pattern = String::from(prefix);
        for c in filter.value.chars() {
            if matches!(c, '!' | '%' | '_') {
                pattern.push('!');
            }
            pattern.push(c);
        }
        pattern.push('%');
        let pattern = quote_string(driver, &pattern);
        let (text, operator) = match driver {
            DriverType::PostgreSQL => (format!("{column}::text"), "ILIKE"),
            DriverType::MySQL => (format!("CAST({column} AS CHAR)"), "LIKE"),
            DriverType::SQLite => (column.clone(), "LIKE"),
        };
        format!("{text} {operator} {pattern} ESCAPE '!'")
    };
    let equal = || equals(driver, &column, &info.data_type, &filter.value);
    Ok(match filter.operator {
        FilterOperator::Equals => equal(),
        // Rows without a value are different too.
        FilterOperator::NotEquals => format!("(NOT ({}) OR {column} IS NULL)", equal()),
        FilterOperator::Less => compare("<"),
        FilterOperator::LessOrEqual => compare("<="),
        FilterOperator::Greater => compare(">"),
        FilterOperator::GreaterOrEqual => compare(">="),
        FilterOperator::Contains => like("%"),
        FilterOperator::StartsWith => like(""),
        FilterOperator::IsNull => format!("{column} IS NULL"),
        FilterOperator::IsNotNull => format!("{column} IS NOT NULL"),
    })
}

fn where_sql(
    driver: &DriverType,
    query: &TableQuery,
    columns: &[ColumnInfo],
) -> Result<String, String> {
    let mut parts = Vec::new();
    for filter in &query.filters {
        parts.push(filter_sql(driver, filter, columns)?);
    }
    let condition = query.condition.trim();
    if !condition.is_empty() {
        let statements = sql_text::split(driver, condition);
        // The splitter drops comments around a statement, so only look for more delimiters.
        let around = statements
            .first()
            .and_then(|s| condition.split_once(s.text.as_str()));
        let single = around.is_some_and(|(a, b)| !a.contains(';') && !b.contains(';'));
        if statements.len() != 1 || !single {
            return Err(
                "The condition must be a single expression without a semicolon".to_string(),
            );
        }
        // The line break keeps a trailing comment from hiding the parenthesis.
        parts.push(format!("({condition}\n)"));
    }
    if parts.is_empty() {
        return Ok(String::new());
    }
    Ok(format!(" WHERE {}", parts.join(" AND ")))
}

/// The key makes the order complete, so no row is repeated or skipped between pages.
fn order_sql(
    driver: &DriverType,
    table: &str,
    query: &TableQuery,
    columns: &[ColumnInfo],
) -> Result<String, String> {
    let direction = if query.descending { "DESC" } else { "ASC" };
    let mut names: Vec<&str> = Vec::new();
    if !query.sort_column.is_empty() {
        if !columns.iter().any(|c| c.name == query.sort_column) {
            return Err(format!("Column \"{}\" was not found", query.sort_column));
        }
        names.push(&query.sort_column);
    }
    for column in columns.iter().filter(|c| c.is_primary_key) {
        if !names.contains(&column.name.as_str()) {
            names.push(&column.name);
        }
    }
    if names.is_empty() {
        return Ok(String::new());
    }
    // Without the table name this would sort by the text shown for the column.
    let parts: Vec<String> = names
        .iter()
        .map(|name| format!("{table}.{} {direction}", quote_ident(driver, name)))
        .collect();
    Ok(format!(" ORDER BY {}", parts.join(", ")))
}

fn shown_column(driver: &DriverType, column: &ColumnInfo, select: Select) -> String {
    let name = quote_ident(driver, &column.name);
    match driver {
        DriverType::PostgreSQL => format!("{name}::text AS {name}"),
        DriverType::MySQL => {
            let geometry = matches!(
                base_type(&column.data_type).as_str(),
                "geometry"
                    | "point"
                    | "linestring"
                    | "polygon"
                    | "multipoint"
                    | "multilinestring"
                    | "multipolygon"
                    | "geomcollection"
                    | "geometrycollection"
            );
            if geometry || is_mysql_binary(&column.data_type) {
                format!("CONCAT('0x', HEX({name})) AS {name}")
            } else {
                format!("CAST({name} AS CHAR) AS {name}")
            }
        }
        DriverType::SQLite if select == Select::Literals => format!("quote({name}) AS {name}"),
        DriverType::SQLite => name,
    }
}

/// `columns` are all columns of the table, which filters and sorting may use. Only `shown`
/// ones are read.
pub(crate) fn select_sql(
    driver: &DriverType,
    table: &TableRef,
    columns: &[ColumnInfo],
    shown: &[ColumnInfo],
    query: &TableQuery,
    select: Select,
) -> Result<String, String> {
    let target = quote_table(driver, table);
    let filter = where_sql(driver, query, columns)?;
    if select == Select::Count {
        return Ok(format!("SELECT count(*) FROM {target}{filter}"));
    }
    let list = if shown.is_empty() {
        "*".to_string()
    } else {
        let shown: Vec<String> = shown
            .iter()
            .map(|c| shown_column(driver, c, select))
            .collect();
        shown.join(", ")
    };
    let order = order_sql(driver, &target, query, columns)?;
    let range = match select {
        Select::Page { offset, limit } => format!(" LIMIT {limit} OFFSET {offset}"),
        _ => String::new(),
    };
    Ok(format!("SELECT {list} FROM {target}{filter}{order}{range}"))
}

#[derive(Debug, Clone, PartialEq, Eq, Deserialize)]
#[serde(tag = "op", rename_all = "snake_case")]
pub enum RowChange {
    Insert {
        values: Vec<CellValue>,
    },
    Update {
        values: Vec<CellValue>,
        keys: Vec<CellValue>,
    },
    Delete {
        keys: Vec<CellValue>,
    },
}

pub(crate) fn insert_sql(driver: &DriverType, table: &TableRef, rows: &[Vec<CellValue>]) -> String {
    let target = quote_table(driver, table);
    let columns: Vec<String> = rows
        .first()
        .into_iter()
        .flatten()
        .map(|cell| quote_ident(driver, &cell.column))
        .collect();
    if columns.is_empty() {
        return match driver {
            DriverType::MySQL => format!("INSERT INTO {target} () VALUES ()"),
            _ => format!("INSERT INTO {target} DEFAULT VALUES"),
        };
    }
    let rows: Vec<String> = rows
        .iter()
        .map(|row| {
            let values: Vec<String> = row.iter().map(|cell| cell_value(driver, cell)).collect();
            format!("({})", values.join(", "))
        })
        .collect();
    format!(
        "INSERT INTO {target} ({}) VALUES {}",
        columns.join(", "),
        rows.join(", ")
    )
}

fn keys_sql(driver: &DriverType, keys: &[CellValue]) -> Result<String, String> {
    if keys.is_empty() {
        return Err("no key to identify the row".to_string());
    }
    let parts: Vec<String> = keys
        .iter()
        .map(|key| {
            let column = quote_ident(driver, &key.column);
            match &key.value {
                Some(value) => equals(driver, &column, &key.data_type, value),
                None => format!("{column} IS NULL"),
            }
        })
        .collect();
    Ok(parts.join(" AND "))
}

fn change_sql(driver: &DriverType, table: &TableRef, change: &RowChange) -> Result<String, String> {
    let target = quote_table(driver, table);
    match change {
        RowChange::Insert { values } => Ok(insert_sql(driver, table, std::slice::from_ref(values))),
        RowChange::Update { values, .. } if values.is_empty() => {
            Err("no changes to apply".to_string())
        }
        RowChange::Update { values, keys } => {
            let values: Vec<String> = values
                .iter()
                .map(|cell| {
                    let column = quote_ident(driver, &cell.column);
                    format!("{column} = {}", cell_value(driver, cell))
                })
                .collect();
            Ok(format!(
                "UPDATE {target} SET {} WHERE {}",
                values.join(", "),
                keys_sql(driver, keys)?
            ))
        }
        RowChange::Delete { keys } => Ok(format!(
            "DELETE FROM {target} WHERE {}",
            keys_sql(driver, keys)?
        )),
    }
}

/// A failed save, with the position of the change that caused it when it is known.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct SaveError {
    pub change: Option<usize>,
    pub error: QueryError,
}

/// Saves all changes or none. An update or delete must match exactly one row, so an outdated
/// or ambiguous key never touches other data.
pub async fn save_rows(
    session: &mut dyn QuerySession,
    driver: &DriverType,
    table: &TableRef,
    changes: &[RowChange],
    signal: watch::Receiver<bool>,
) -> Result<u64, SaveError> {
    let mut failed = None;
    let mut result = session.set_autocommit(false).await;
    for (index, change) in changes.iter().enumerate() {
        if result.is_err() {
            break;
        }
        result = save_row(session, driver, table, change, signal.clone()).await;
        failed = result.is_err().then_some(index);
    }
    finish_transaction(session, result, &signal)
        .await
        .map(|()| changes.len() as u64)
        .map_err(|error| SaveError {
            change: failed,
            error,
        })
}

async fn save_row(
    session: &mut dyn QuerySession,
    driver: &DriverType,
    table: &TableRef,
    change: &RowChange,
    signal: watch::Receiver<bool>,
) -> Result<(), QueryError> {
    let sql = change_sql(driver, table, change).map_err(QueryError::Failed)?;
    let affected = run_cancellable(session, &sql, 0, signal)
        .await?
        .rows_affected;
    if matches!(change, RowChange::Insert { .. }) {
        return Ok(());
    }
    match affected {
        1 => Ok(()),
        0 => Err(QueryError::Failed(
            "The row was not found. It may have been changed or deleted since it was loaded."
                .to_string(),
        )),
        count => Err(QueryError::Failed(format!(
            "{count} rows look exactly like this one, and the table has no primary key to tell \
             them apart."
        ))),
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn columns() -> Vec<ColumnInfo> {
        [("id", "integer", true), ("na\"me", "text", false)]
            .map(|(name, data_type, key)| ColumnInfo {
                name: name.to_string(),
                data_type: data_type.to_string(),
                nullable: !key,
                is_primary_key: key,
                auto_increment: false,
                generated: false,
                default_value: None,
            })
            .to_vec()
    }

    #[test]
    fn page_filters_sorts_by_value_and_breaks_ties_test() {
        let query = TableQuery {
            filters: vec![ColumnFilter {
                column: "na\"me".to_string(),
                operator: FilterOperator::Contains,
                value: "5%'".to_string(),
            }],
            condition: "id > 1 -- note".to_string(),
            sort_column: "na\"me".to_string(),
            descending: true,
        };
        let page = Select::Page {
            offset: 20,
            limit: 10,
        };
        let sql = select_sql(
            &DriverType::PostgreSQL,
            &"t".into(),
            &columns(),
            &columns(),
            &query,
            page,
        );
        assert_eq!(
            sql.expect("sql"),
            "SELECT \"id\"::text AS \"id\", \"na\"\"me\"::text AS \"na\"\"me\" \
             FROM \"public\".\"t\" WHERE \"na\"\"me\"::text ILIKE '%5!%''%' ESCAPE '!' \
             AND (id > 1 -- note\n) \
             ORDER BY \"public\".\"t\".\"na\"\"me\" DESC, \"public\".\"t\".\"id\" DESC \
             LIMIT 10 OFFSET 20"
        );
    }

    #[test]
    fn unknown_columns_and_extra_statements_are_rejected_test() {
        let count = |query: &TableQuery| {
            select_sql(
                &DriverType::SQLite,
                &"t".into(),
                &columns(),
                &columns(),
                query,
                Select::Count,
            )
        };
        assert!(count(&TableQuery::default()).is_ok());
        let sort = TableQuery::sorted_by("missing");
        let page = Select::Page {
            offset: 0,
            limit: 1,
        };
        let sorted = select_sql(
            &DriverType::SQLite,
            &"t".into(),
            &columns(),
            &columns(),
            &sort,
            page,
        );
        assert!(sorted.is_err());
        for condition in ["1 = 1; DELETE FROM t", "1 = 1;"] {
            let query = TableQuery {
                condition: condition.to_string(),
                ..TableQuery::default()
            };
            assert!(count(&query).is_err(), "{condition}");
        }
    }
}
