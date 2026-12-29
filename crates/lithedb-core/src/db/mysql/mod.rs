pub(super) use std::sync::Arc;

pub(super) use async_trait::async_trait;
pub(super) use futures_util::TryStreamExt;
pub(super) use sqlx::mysql::{MySqlConnectOptions, MySqlPoolOptions, MySqlSslMode};
pub(super) use sqlx::{Column, MySqlPool, Row, TypeInfo};
pub(super) use tokio::sync::Mutex;

pub(super) use super::driver::{
    CellValue, ColumnInfo, ConnectionConfig, DatabaseDriver, ForeignKeyInfo, IndexInfo, QueryResult,
};
pub(super) use super::session::{QueryError, QuerySession};
pub(super) use crate::config::settings;

use super::catalog::{CompletionColumn, DbObject, ObjectGroup, TableRef};
use super::ddl::{quote_table, ColumnDefinition, SchemaChange};
use crate::config::connection::DriverType;

mod catalog;
mod pool;
mod session;
mod value;

#[derive(Default)]
pub struct MySqlDriver {
    pool: Arc<Mutex<Option<MySqlPool>>>,
    config: Arc<Mutex<Option<ConnectionConfig>>>,
}

impl MySqlDriver {
    pub fn new() -> Self {
        Self::default()
    }

    fn current_temporal_expression(value: &CellValue) -> Option<&'static str> {
        if !value.uses_now_keyword() {
            return None;
        }
        match value.temporal_kind() {
            Some(super::driver::TemporalKind::Date) => Some("CURRENT_DATE"),
            Some(super::driver::TemporalKind::Time) => Some("CURRENT_TIME"),
            Some(super::driver::TemporalKind::DateTime) => Some("NOW()"),
            None => None,
        }
    }
}

#[async_trait]
impl DatabaseDriver for MySqlDriver {
    async fn test_connection(&self, config: &ConnectionConfig) -> Result<(), String> {
        let pool = MySqlPoolOptions::new()
            .max_connections(1)
            .connect_with(Self::connect_options(config))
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
        let pool = MySqlPoolOptions::new()
            .max_connections(5)
            .connect_with(Self::connect_options(config))
            .await
            .map_err(|e| e.to_string())?;
        *self.pool.lock().await = Some(pool);
        *self.config.lock().await = Some(config.clone());
        Ok(())
    }

    async fn disconnect(&self) {
        if let Some(pool) = self.pool.lock().await.take() {
            pool.close().await;
        }
        *self.config.lock().await = None;
    }

    async fn list_databases(&self) -> Result<Vec<String>, String> {
        let pool = self.get_pool().await?;
        let rows = sqlx::query("SHOW DATABASES")
            .fetch_all(&pool)
            .await
            .map_err(|e| e.to_string())?;
        Ok(rows.iter().filter_map(|r| Self::text(r, 0)).collect())
    }

    async fn list_tables(&self, database: &str) -> Result<Vec<String>, String> {
        let pool = self.get_pool().await?;
        let rows = sqlx::query(
            "SELECT table_name FROM information_schema.tables WHERE table_schema = ? ORDER BY table_name",
        )
        .bind(database)
        .fetch_all(&pool)
        .await
        .map_err(|e| e.to_string())?;

        Ok(rows.iter().filter_map(|r| Self::text(r, 0)).collect())
    }

    async fn list_objects(
        &self,
        database: &str,
        _schema: &str,
        group: ObjectGroup,
    ) -> Result<Vec<DbObject>, String> {
        self.catalog_objects(database, group).await
    }

    async fn object_ddl(&self, object: &DbObject) -> Result<String, String> {
        self.catalog_ddl(object).await
    }

    async fn plan_change(&self, change: &SchemaChange) -> Result<Vec<String>, String> {
        self.plan(change).await
    }

    async fn list_columns(
        &self,
        database: &str,
        table: &TableRef,
    ) -> Result<Vec<ColumnInfo>, String> {
        let pool = self.get_pool().await?;
        let rows = sqlx::query(
            r#"
            SELECT
                column_name,
                column_type,
                is_nullable='YES' AS nullable,
                column_key='PRI' AS is_primary_key,
                extra LIKE '%auto_increment%' AS auto_increment
            FROM information_schema.columns
            WHERE table_schema = ? AND table_name = ?
            ORDER BY ordinal_position
            "#,
        )
        .bind(database)
        .bind(&table.name)
        .fetch_all(&pool)
        .await
        .map_err(|e| e.to_string())?;

        // information_schema prints defaults without quotes, so 'a' and a look the same there.
        // Views have no such definition and no defaults of their own.
        let create = self.create_table_sql(table).await.unwrap_or_default();
        Ok(rows
            .iter()
            .map(|r| {
                let name = Self::text(r, 0).unwrap_or_default();
                let data_type = Self::text(r, 1).unwrap_or_default();
                ColumnInfo {
                    default_value: ColumnDefinition::find(&create, &name, &data_type)
                        .and_then(|d| d.default_value().map(str::to_string)),
                    name,
                    data_type,
                    nullable: r.try_get::<bool, _>(2).unwrap_or(false),
                    is_primary_key: r.try_get::<bool, _>(3).unwrap_or(false),
                    auto_increment: r.try_get::<bool, _>(4).unwrap_or(false),
                }
            })
            .collect())
    }

    async fn list_all_columns(&self, database: &str) -> Result<Vec<CompletionColumn>, String> {
        self.catalog_completions(database).await
    }

    async fn list_foreign_keys(
        &self,
        database: &str,
        table: &TableRef,
    ) -> Result<Vec<ForeignKeyInfo>, String> {
        let pool = self.get_pool().await?;
        let rows = sqlx::query(
            r#"
            SELECT
                constraint_name,
                column_name,
                IF(referenced_table_schema = table_schema, '', referenced_table_schema),
                referenced_table_name,
                referenced_column_name
            FROM information_schema.key_column_usage
            WHERE table_schema = ?
              AND table_name = ?
              AND referenced_table_name IS NOT NULL
            ORDER BY constraint_name, ordinal_position
            "#,
        )
        .bind(database)
        .bind(&table.name)
        .fetch_all(&pool)
        .await
        .map_err(|e| e.to_string())?;

        Ok(rows
            .iter()
            .map(|r| ForeignKeyInfo {
                name: Self::text(r, 0).unwrap_or_default(),
                column: Self::text(r, 1).unwrap_or_default(),
                referenced_schema: Self::text(r, 2).unwrap_or_default(),
                referenced_table: Self::text(r, 3).unwrap_or_default(),
                referenced_column: Self::text(r, 4).unwrap_or_default(),
            })
            .collect())
    }

    async fn list_indexes(
        &self,
        database: &str,
        table: &TableRef,
    ) -> Result<Vec<IndexInfo>, String> {
        let pool = self.get_pool().await?;
        let rows = sqlx::query(
            r#"
            SELECT
                index_name,
                non_unique,
                column_name,
                seq_in_index
            FROM information_schema.statistics
            WHERE table_schema = ?
              AND table_name = ?
            ORDER BY index_name, seq_in_index
            "#,
        )
        .bind(database)
        .bind(&table.name)
        .fetch_all(&pool)
        .await
        .map_err(|e| e.to_string())?;

        let mut indexes: Vec<IndexInfo> = Vec::new();
        for r in rows.iter() {
            let name = Self::text(r, 0).unwrap_or_default();
            let non_unique = r.try_get::<i64, _>(1).unwrap_or(1);
            let column = Self::text(r, 2).unwrap_or_default();
            match indexes.iter_mut().find(|ix| ix.name == name) {
                Some(ix) => ix.columns.push(column),
                None => indexes.push(IndexInfo {
                    name: name.clone(),
                    columns: vec![column],
                    unique: non_unique == 0,
                    primary: name == "PRIMARY",
                    constraint: false,
                }),
            }
        }
        Ok(indexes)
    }

    async fn execute_query(&self, sql: &str) -> Result<QueryResult, String> {
        let pool = self.get_pool().await?;
        let mut conn = pool.acquire().await.map_err(|e| e.to_string())?;
        session::run_statement(&mut conn, sql, settings::max_query_rows(), None)
            .await
            .map_err(QueryError::into_message)
    }

    async fn open_session(&self, database: &str) -> Result<Box<dyn QuerySession>, String> {
        let mut config = self
            .config
            .lock()
            .await
            .clone()
            .ok_or_else(|| "not connected".to_string())?;
        if !database.is_empty() {
            config.database = database.to_string();
        }
        let session = session::MySqlSession::open(Self::connect_options(&config)).await?;
        Ok(Box::new(session))
    }

    async fn fetch_table_data(
        &self,
        table: &TableRef,
        offset: u64,
        limit: u64,
        order_by: Option<(&str, bool)>,
    ) -> Result<QueryResult, String> {
        let order_clause = order_by
            .map(|(col, asc)| {
                format!(
                    " ORDER BY {} {}",
                    Self::quote_ident(col),
                    if asc { "ASC" } else { "DESC" }
                )
            })
            .unwrap_or_default();

        let pool = self.get_pool().await?;
        let meta = sqlx::query(
            "SELECT column_name, data_type FROM information_schema.columns \
             WHERE table_schema = COALESCE(NULLIF(?, ''), DATABASE()) AND table_name = ? \
             ORDER BY ordinal_position",
        )
        .bind(&table.schema)
        .bind(&table.name)
        .fetch_all(&pool)
        .await
        .map_err(|e| e.to_string())?;

        let cols: Vec<(String, String)> = meta
            .iter()
            .filter_map(|r| {
                let name = Self::text(r, 0)?;
                let dtype = Self::text(r, 1).unwrap_or_default();
                Some((name, dtype))
            })
            .collect();

        let select_list = if cols.is_empty() {
            "*".to_string()
        } else {
            cols.iter()
                .map(|(name, dtype)| {
                    let ident = Self::quote_ident(name);
                    let lower = dtype.to_ascii_lowercase();
                    let is_binary = matches!(
                        lower.as_str(),
                        "blob"
                            | "tinyblob"
                            | "mediumblob"
                            | "longblob"
                            | "binary"
                            | "varbinary"
                            | "bit"
                    );
                    if is_binary {
                        format!("CONCAT('0x', HEX({ident})) AS {ident}")
                    } else {
                        format!("CAST({ident} AS CHAR) AS {ident}")
                    }
                })
                .collect::<Vec<_>>()
                .join(", ")
        };

        let sql = format!(
            "SELECT {} FROM {}{} LIMIT {} OFFSET {}",
            select_list,
            quote_table(&DriverType::MySQL, table),
            order_clause,
            limit,
            offset
        );

        self.execute_query(&sql).await
    }

    async fn insert_row(&self, table: &TableRef, values: &[CellValue]) -> Result<u64, String> {
        if values.is_empty() {
            return Err("no values to insert".to_string());
        }
        let pool = self.get_pool().await?;
        let cols = values
            .iter()
            .map(|v| Self::quote_ident(&v.column))
            .collect::<Vec<_>>()
            .join(", ");
        let placeholders = values
            .iter()
            .map(|value| {
                Self::current_temporal_expression(value)
                    .map(str::to_string)
                    .unwrap_or_else(|| "?".to_string())
            })
            .collect::<Vec<_>>()
            .join(", ");
        let sql = format!(
            "INSERT INTO {} ({}) VALUES ({})",
            quote_table(&DriverType::MySQL, table),
            cols,
            placeholders
        );
        let mut query = sqlx::query(&sql);
        for v in values {
            if Self::current_temporal_expression(v).is_none() {
                query = query.bind(v.value.clone());
            }
        }
        let done = query.execute(&pool).await.map_err(|e| e.to_string())?;
        Ok(done.rows_affected())
    }

    async fn update_row(
        &self,
        table: &TableRef,
        changes: &[CellValue],
        keys: &[CellValue],
    ) -> Result<u64, String> {
        if changes.is_empty() {
            return Err("no changes to apply".to_string());
        }
        if keys.is_empty() {
            return Err("no key to identify the row".to_string());
        }
        let pool = self.get_pool().await?;
        let set_clause = changes
            .iter()
            .map(|c| {
                if let Some(expr) = Self::current_temporal_expression(c) {
                    format!("{} = {}", Self::quote_ident(&c.column), expr)
                } else {
                    format!("{} = ?", Self::quote_ident(&c.column))
                }
            })
            .collect::<Vec<_>>()
            .join(", ");
        let where_clause = keys
            .iter()
            .map(|k| {
                if k.value.is_none() {
                    format!("{} IS NULL", Self::quote_ident(&k.column))
                } else if let Some(expr) = Self::current_temporal_expression(k) {
                    format!("{} = {}", Self::quote_ident(&k.column), expr)
                } else {
                    format!("{} = ?", Self::quote_ident(&k.column))
                }
            })
            .collect::<Vec<_>>()
            .join(" AND ");
        let sql = format!(
            "UPDATE {} SET {} WHERE {}",
            quote_table(&DriverType::MySQL, table),
            set_clause,
            where_clause
        );
        let mut query = sqlx::query(&sql);
        for c in changes {
            if Self::current_temporal_expression(c).is_none() {
                query = query.bind(c.value.clone());
            }
        }
        for k in keys {
            if k.value.is_some() && Self::current_temporal_expression(k).is_none() {
                query = query.bind(k.value.clone());
            }
        }
        let done = query.execute(&pool).await.map_err(|e| e.to_string())?;
        Ok(done.rows_affected())
    }

    async fn delete_row(&self, table: &TableRef, keys: &[CellValue]) -> Result<u64, String> {
        if keys.is_empty() {
            return Err("no key to identify the row".to_string());
        }
        let pool = self.get_pool().await?;
        let where_clause = keys
            .iter()
            .map(|k| {
                if k.value.is_none() {
                    format!("{} IS NULL", Self::quote_ident(&k.column))
                } else if let Some(expr) = Self::current_temporal_expression(k) {
                    format!("{} = {}", Self::quote_ident(&k.column), expr)
                } else {
                    format!("{} = ?", Self::quote_ident(&k.column))
                }
            })
            .collect::<Vec<_>>()
            .join(" AND ");
        let sql = format!(
            "DELETE FROM {} WHERE {}",
            quote_table(&DriverType::MySQL, table),
            where_clause
        );
        let mut query = sqlx::query(&sql);
        for k in keys {
            if k.value.is_some() && Self::current_temporal_expression(k).is_none() {
                query = query.bind(k.value.clone());
            }
        }
        let done = query.execute(&pool).await.map_err(|e| e.to_string())?;
        Ok(done.rows_affected())
    }

    async fn use_database(&self, database: &str) -> Result<(), String> {
        let cfg = {
            let guard = self.config.lock().await;
            guard.clone().ok_or_else(|| "not connected".to_string())?
        };
        let mut new_cfg = cfg;
        new_cfg.database = database.to_string();
        let new_pool = MySqlPoolOptions::new()
            .max_connections(5)
            .connect_with(Self::connect_options(&new_cfg))
            .await
            .map_err(|e| e.to_string())?;
        let old = {
            let mut pool_guard = self.pool.lock().await;
            let old = pool_guard.take();
            *pool_guard = Some(new_pool);
            old
        };
        if let Some(p) = old {
            p.close().await;
        }
        *self.config.lock().await = Some(new_cfg);
        Ok(())
    }
    async fn create_database(&self, name: &str) -> Result<(), String> {
        if name.trim().is_empty() {
            return Err("database name cannot be empty".to_string());
        }
        let pool = self.get_pool().await?;
        let quoted = Self::quote_ident(name.trim());
        let sql = format!("CREATE DATABASE {}", quoted);
        sqlx::query(&sql)
            .execute(&pool)
            .await
            .map_err(|e| e.to_string())?;
        Ok(())
    }
    async fn drop_database(&self, name: &str) -> Result<(), String> {
        if name.trim().is_empty() {
            return Err("database name cannot be empty".to_string());
        }
        let pool = self.get_pool().await?;
        let quoted = Self::quote_ident(name.trim());
        let sql = format!("DROP DATABASE {}", quoted);
        sqlx::query(&sql)
            .execute(&pool)
            .await
            .map_err(|e| e.to_string())?;
        Ok(())
    }
}

#[cfg(test)]
mod tests {
    use super::MySqlDriver;

    #[test]
    fn quote_ident_escapes_backtick() {
        assert_eq!(MySqlDriver::quote_ident("a`b"), "`a``b`");
    }
}
