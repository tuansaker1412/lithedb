use async_trait::async_trait;
use serde::Deserialize;
use tokio::sync::watch;

pub use crate::config::connection::{ConnectionConfig, DriverType};
use crate::config::settings;
use crate::db::catalog::{CompletionColumn, DbObject, ObjectGroup, SchemaInfo, TableRef};
use crate::db::ddl::SchemaChange;
use crate::db::rows::{save_rows, select_sql, RowChange, Select, TableQuery};
use crate::db::session::QuerySession;

#[derive(Debug, Clone)]
pub struct ColumnInfo {
    pub name: String,
    pub data_type: String,
    pub nullable: bool,
    pub is_primary_key: bool,
    pub auto_increment: bool,
    /// Computed by the database, so it cannot be written.
    pub generated: bool,
    /// The default as SQL, for example `'new'` or `now()`.
    pub default_value: Option<String>,
}

#[derive(Debug, Clone)]
pub struct ForeignKeyInfo {
    pub name: String,
    pub column: String,
    /// Empty when the engine does not report it or it is the schema of the table itself.
    pub referenced_schema: String,
    pub referenced_table: String,
    pub referenced_column: String,
}

#[derive(Debug, Clone)]
pub struct IndexInfo {
    pub name: String,
    pub columns: Vec<String>,
    pub unique: bool,
    pub primary: bool,
    /// The index belongs to a constraint and cannot be dropped on its own.
    pub constraint: bool,
}

#[derive(Debug, Clone)]
pub struct QueryResult {
    pub columns: Vec<String>,
    pub rows: Vec<Vec<Option<String>>>,
    pub rows_affected: u64,
    pub execution_time_ms: u128,
    pub truncated: bool,
}

#[derive(Debug, Clone, PartialEq, Eq, Deserialize)]
pub struct CellValue {
    pub column: String,
    #[serde(default)]
    pub data_type: String,
    #[serde(default)]
    pub value: Option<String>,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum TemporalKind {
    Date,
    Time,
    DateTime,
}

impl TemporalKind {
    pub fn from_data_type(data_type: &str) -> Option<Self> {
        let normalized = data_type.trim().to_ascii_lowercase();
        if normalized.contains("timestamp") || normalized.contains("datetime") {
            Some(Self::DateTime)
        } else if normalized.contains("date") {
            Some(Self::Date)
        } else if normalized.contains("time") {
            Some(Self::Time)
        } else {
            None
        }
    }

    pub fn placeholder_text(self) -> &'static str {
        match self {
            Self::Date => "YYYY-MM-DD",
            Self::Time => "HH:MM:SS",
            Self::DateTime => "YYYY-MM-DD HH:MM:SS",
        }
    }
}

impl CellValue {
    pub fn temporal_kind(&self) -> Option<TemporalKind> {
        TemporalKind::from_data_type(&self.data_type)
    }

    pub fn uses_now_keyword(&self) -> bool {
        self.value
            .as_deref()
            .map(str::trim)
            .map(|value| value.eq_ignore_ascii_case("NOW()"))
            .unwrap_or(false)
    }
}

pub fn is_uuid_data_type(data_type: &str) -> bool {
    data_type.trim().eq_ignore_ascii_case("uuid")
}

#[async_trait]
pub trait DatabaseDriver: Send + Sync {
    async fn test_connection(&self, config: &ConnectionConfig) -> Result<(), String>;
    async fn connect(&self, config: &ConnectionConfig) -> Result<(), String>;
    async fn disconnect(&self);
    async fn list_databases(&self) -> Result<Vec<String>, String>;
    /// Tables and views of the default schema. The schema tree uses `list_objects`.
    async fn list_tables(&self, database: &str) -> Result<Vec<String>, String>;
    /// Empty for engines without schemas inside a database.
    async fn list_schemas(&self) -> Result<Vec<SchemaInfo>, String> {
        Ok(Vec::new())
    }
    async fn list_objects(
        &self,
        database: &str,
        schema: &str,
        group: ObjectGroup,
    ) -> Result<Vec<DbObject>, String>;
    /// The statements that create an object.
    async fn object_ddl(&self, object: &DbObject) -> Result<String, String>;
    /// Turns a change into SQL without running it.
    async fn plan_change(&self, change: &SchemaChange) -> Result<Vec<String>, String>;
    async fn list_columns(
        &self,
        database: &str,
        table: &TableRef,
    ) -> Result<Vec<ColumnInfo>, String>;
    /// Table and column names for SQL completion, in table and column order.
    async fn list_all_columns(&self, database: &str) -> Result<Vec<CompletionColumn>, String>;
    async fn list_foreign_keys(
        &self,
        database: &str,
        table: &TableRef,
    ) -> Result<Vec<ForeignKeyInfo>, String>;
    async fn list_indexes(
        &self,
        database: &str,
        table: &TableRef,
    ) -> Result<Vec<IndexInfo>, String>;
    fn driver_type(&self) -> DriverType;
    /// Runs a statement and keeps at most `max_rows` rows.
    async fn execute_limited(&self, sql: &str, max_rows: u64) -> Result<QueryResult, String>;
    async fn execute_query(&self, sql: &str) -> Result<QueryResult, String> {
        self.execute_limited(sql, settings::max_query_rows()).await
    }
    /// Opens a dedicated connection to `database`, or to the configured one when empty.
    async fn open_session(&self, database: &str) -> Result<Box<dyn QuerySession>, String>;
    /// The SQL that reads the rows of a table, counts them or exports them.
    async fn table_sql(
        &self,
        table: &TableRef,
        query: &TableQuery,
        select: Select,
    ) -> Result<String, String> {
        let columns = self.list_columns("", table).await?;
        select_sql(
            &self.driver_type(),
            table,
            &columns,
            &columns,
            query,
            select,
        )
    }
    async fn fetch_table_data(
        &self,
        table: &TableRef,
        query: &TableQuery,
        offset: u64,
        limit: u64,
    ) -> Result<QueryResult, String> {
        let select = Select::Page { offset, limit };
        let sql = self.table_sql(table, query, select).await?;
        self.execute_limited(&sql, limit).await
    }
    /// Saves all changes in one transaction, or none of them.
    async fn save_rows(&self, table: &TableRef, changes: &[RowChange]) -> Result<u64, String> {
        let mut session = self.open_session("").await?;
        let (_sender, signal) = watch::channel(false);
        let driver = self.driver_type();
        let result = save_rows(session.as_mut(), &driver, table, changes, signal).await;
        session.close().await;
        result.map_err(|failure| failure.error.into_message())
    }
    async fn use_database(&self, database: &str) -> Result<(), String>;
    async fn create_database(&self, name: &str) -> Result<(), String>;
    async fn drop_database(&self, name: &str) -> Result<(), String>;
}
