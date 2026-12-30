pub(super) use std::sync::Arc;

pub(super) use async_trait::async_trait;
pub(super) use futures_util::TryStreamExt;
pub(super) use sqlx::sqlite::{SqliteConnectOptions, SqlitePoolOptions};
pub(super) use sqlx::{Column, Row, SqlitePool, TypeInfo};
pub(super) use std::str::FromStr;
pub(super) use tokio::sync::Mutex;

pub(super) use super::driver::{
    ColumnInfo, ConnectionConfig, DatabaseDriver, ForeignKeyInfo, IndexInfo, QueryResult,
};
pub(super) use super::session::{QueryError, QuerySession};

use super::catalog::{CompletionColumn, DbObject, ObjectGroup, TableRef};
use super::ddl::{self, quote_table, SchemaChange};
use crate::config::connection::DriverType;

mod catalog;
mod pool;
mod session;
mod value;

#[derive(Default)]
pub struct SqliteDriver {
    pool: Arc<Mutex<Option<SqlitePool>>>,
    options: Arc<Mutex<Option<SqliteConnectOptions>>>,
}

impl SqliteDriver {
    pub fn new() -> Self {
        Self::default()
    }
}

#[async_trait]
impl DatabaseDriver for SqliteDriver {
    fn driver_type(&self) -> DriverType {
        DriverType::SQLite
    }

    async fn test_connection(&self, config: &ConnectionConfig) -> Result<(), String> {
        let pool = SqlitePoolOptions::new()
            .max_connections(1)
            .connect_with(Self::connect_options(config)?)
            .await
            .map_err(|e| e.to_string())?;
        sqlx::query("SELECT 1")
            .execute(&pool)
            .await
            .map_err(|e| e.to_string())?;
        pool.close().await;
        Ok(())
    }

    async fn connect(&self, config: &ConnectionConfig) -> Result<(), String> {
        let options = Self::connect_options(config)?;
        let pool = SqlitePoolOptions::new()
            .max_connections(1)
            .connect_with(options.clone())
            .await
            .map_err(|e| e.to_string())?;
        *self.pool.lock().await = Some(pool);
        *self.options.lock().await = Some(options);
        Ok(())
    }

    async fn disconnect(&self) {
        if let Some(pool) = self.pool.lock().await.take() {
            pool.close().await;
        }
        *self.options.lock().await = None;
    }

    async fn list_databases(&self) -> Result<Vec<String>, String> {
        // SQLite is single-file database per connection.
        Ok(vec!["main".to_string()])
    }

    async fn list_tables(&self, _database: &str) -> Result<Vec<String>, String> {
        let pool = self.get_pool().await?;
        let rows = sqlx::query(
            "SELECT name FROM sqlite_master WHERE type IN ('table','view') AND name NOT LIKE 'sqlite_%' ORDER BY name",
        )
        .fetch_all(&pool)
        .await
        .map_err(|e| e.to_string())?;

        Ok(rows
            .iter()
            .filter_map(|r| r.try_get::<String, _>(0).ok())
            .collect())
    }

    async fn list_objects(
        &self,
        _database: &str,
        _schema: &str,
        group: ObjectGroup,
    ) -> Result<Vec<DbObject>, String> {
        self.catalog_objects(group).await
    }

    async fn object_ddl(&self, object: &DbObject) -> Result<String, String> {
        self.catalog_ddl(object).await
    }

    async fn plan_change(&self, change: &SchemaChange) -> Result<Vec<String>, String> {
        ddl::plan(&DriverType::SQLite, change, None)
    }

    async fn list_columns(
        &self,
        _database: &str,
        table: &TableRef,
    ) -> Result<Vec<ColumnInfo>, String> {
        let pool = self.get_pool().await?;
        let sql = format!(
            "PRAGMA table_xinfo({})",
            quote_table(&DriverType::SQLite, table)
        );
        let rows = sqlx::query(&sql)
            .fetch_all(&pool)
            .await
            .map_err(|e| e.to_string())?;

        // Unlike table_info this also lists generated columns. Hidden columns belong to
        // virtual tables and are not part of SELECT *.
        let hidden = |r: &sqlx::sqlite::SqliteRow| r.try_get::<i64, _>(6).unwrap_or(0);
        Ok(rows
            .iter()
            .filter(|r| hidden(r) != 1)
            .map(|r| {
                let data_type = r.try_get::<String, _>(2).unwrap_or_default();
                let is_primary_key = r.try_get::<i64, _>(5).map(|v| v > 0).unwrap_or(false);
                let auto_increment =
                    is_primary_key && data_type.trim().eq_ignore_ascii_case("integer");
                ColumnInfo {
                    name: r.try_get::<String, _>(1).unwrap_or_default(),
                    data_type,
                    nullable: r.try_get::<i64, _>(3).map(|v| v == 0).unwrap_or(false),
                    is_primary_key,
                    auto_increment,
                    generated: hidden(r) > 1,
                    default_value: r.try_get::<Option<String>, _>(4).unwrap_or_default(),
                }
            })
            .collect())
    }

    async fn list_all_columns(&self, _database: &str) -> Result<Vec<CompletionColumn>, String> {
        self.catalog_completions().await
    }

    async fn list_foreign_keys(
        &self,
        _database: &str,
        table: &TableRef,
    ) -> Result<Vec<ForeignKeyInfo>, String> {
        let pool = self.get_pool().await?;
        let sql = format!(
            "PRAGMA foreign_key_list({})",
            quote_table(&DriverType::SQLite, table)
        );
        let rows = sqlx::query(&sql)
            .fetch_all(&pool)
            .await
            .map_err(|e| e.to_string())?;

        Ok(rows
            .iter()
            .map(|r| {
                let id = r.try_get::<i64, _>(0).unwrap_or_default();
                let column = r.try_get::<String, _>(3).unwrap_or_default();
                let referenced_table = r.try_get::<String, _>(2).unwrap_or_default();
                let referenced_column = r.try_get::<String, _>(4).unwrap_or_default();
                ForeignKeyInfo {
                    name: format!("fk_{}_{}", table.name, id),
                    column,
                    referenced_schema: String::new(),
                    referenced_table,
                    referenced_column,
                }
            })
            .collect())
    }

    async fn list_indexes(
        &self,
        _database: &str,
        table: &TableRef,
    ) -> Result<Vec<IndexInfo>, String> {
        let pool = self.get_pool().await?;
        let list_sql = format!(
            "PRAGMA index_list({})",
            quote_table(&DriverType::SQLite, table)
        );
        let index_rows = sqlx::query(&list_sql)
            .fetch_all(&pool)
            .await
            .map_err(|e| e.to_string())?;

        let mut indexes: Vec<IndexInfo> = Vec::new();
        for r in index_rows.iter() {
            let name = r.try_get::<String, _>(1).unwrap_or_default();
            let unique = r.try_get::<i64, _>(2).map(|v| v != 0).unwrap_or(false);
            let origin = r.try_get::<String, _>(3).unwrap_or_default();

            let info_sql = format!("PRAGMA index_info({})", Self::quote_ident(&name));
            let col_rows = sqlx::query(&info_sql)
                .fetch_all(&pool)
                .await
                .map_err(|e| e.to_string())?;
            let columns = col_rows
                .iter()
                .filter_map(|c| c.try_get::<String, _>(2).ok())
                .collect();

            indexes.push(IndexInfo {
                name,
                columns,
                unique,
                primary: origin == "pk",
                constraint: origin != "c",
            });
        }
        Ok(indexes)
    }

    async fn execute_limited(&self, sql: &str, max_rows: u64) -> Result<QueryResult, String> {
        let pool = self.get_pool().await?;
        let mut conn = pool.acquire().await.map_err(|e| e.to_string())?;
        session::run_statement(&mut conn, sql, max_rows)
            .await
            .map_err(QueryError::into_message)
    }

    async fn open_session(&self, _database: &str) -> Result<Box<dyn QuerySession>, String> {
        let options = self
            .options
            .lock()
            .await
            .clone()
            .ok_or_else(|| "not connected".to_string())?;
        let session = session::SqliteSession::open(options).await?;
        Ok(Box::new(session))
    }

    async fn use_database(&self, _database: &str) -> Result<(), String> {
        Ok(())
    }
    async fn create_database(&self, _name: &str) -> Result<(), String> {
        Err(
            "SQLite databases are file-based. Use 'Add Connection' to create a new database file."
                .to_string(),
        )
    }
    async fn drop_database(&self, _name: &str) -> Result<(), String> {
        Err(
            "SQLite databases are file-based. Use 'Delete Connection' to remove a database file."
                .to_string(),
        )
    }
}

#[cfg(test)]
mod tests {
    use super::SqliteDriver;

    #[test]
    fn quote_ident_escapes_double_quote() {
        assert_eq!(SqliteDriver::quote_ident("a\"b"), "\"a\"\"b\"");
    }
}
