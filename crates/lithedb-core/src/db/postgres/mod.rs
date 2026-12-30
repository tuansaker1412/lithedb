pub(super) use std::sync::Arc;

pub(super) use async_trait::async_trait;
pub(super) use futures_util::TryStreamExt;
pub(super) use sqlx::postgres::{PgConnectOptions, PgPoolOptions, PgSslMode};
pub(super) use sqlx::{Column, PgPool, Row, TypeInfo};
pub(super) use tokio::sync::Mutex;

pub(super) use super::driver::{
    ColumnInfo, ConnectionConfig, DatabaseDriver, ForeignKeyInfo, IndexInfo, QueryResult,
};
pub(super) use super::session::{QueryError, QuerySession};

use super::catalog::{CompletionColumn, DbObject, ObjectGroup, SchemaInfo, TableRef};
use super::ddl::{self, SchemaChange};
use crate::config::connection::DriverType;

mod catalog;
mod pool;
mod session;
mod value;

#[derive(Default)]
pub struct PostgresDriver {
    pool: Arc<Mutex<Option<PgPool>>>,
    config: Arc<Mutex<Option<ConnectionConfig>>>,
}

impl PostgresDriver {
    pub fn new() -> Self {
        Self::default()
    }
}

#[async_trait]
impl DatabaseDriver for PostgresDriver {
    fn driver_type(&self) -> DriverType {
        DriverType::PostgreSQL
    }

    async fn test_connection(&self, config: &ConnectionConfig) -> Result<(), String> {
        let pool = Self::pool_options(config)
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
        let pool = Self::pool_options(config)
            .max_connections(5)
            .connect_with(Self::connect_options(config)?)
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
        let rows = sqlx::query(
            "SELECT datname FROM pg_database WHERE datistemplate = false ORDER BY datname",
        )
        .fetch_all(&pool)
        .await
        .map_err(|e| e.to_string())?;
        Ok(rows
            .iter()
            .filter_map(|r| r.try_get::<String, _>(0).ok())
            .collect())
    }

    async fn list_tables(&self, database: &str) -> Result<Vec<String>, String> {
        let pool = self.pool_for_database(database).await?;
        let rows = sqlx::query(
            "SELECT table_name FROM information_schema.tables WHERE table_schema='public' ORDER BY table_name",
        )
        .fetch_all(&pool)
        .await
        .map_err(|e| e.to_string())?;
        pool.close().await;

        Ok(rows
            .iter()
            .filter_map(|r| r.try_get::<String, _>(0).ok())
            .collect())
    }

    async fn list_schemas(&self) -> Result<Vec<SchemaInfo>, String> {
        self.catalog_schemas().await
    }

    async fn list_objects(
        &self,
        _database: &str,
        schema: &str,
        group: ObjectGroup,
    ) -> Result<Vec<DbObject>, String> {
        self.catalog_objects(schema, group).await
    }

    async fn object_ddl(&self, object: &DbObject) -> Result<String, String> {
        self.catalog_ddl(object).await
    }

    async fn plan_change(&self, change: &SchemaChange) -> Result<Vec<String>, String> {
        ddl::plan(&DriverType::PostgreSQL, change, None)
    }

    async fn list_columns(
        &self,
        _database: &str,
        table: &TableRef,
    ) -> Result<Vec<ColumnInfo>, String> {
        self.catalog_columns(table).await
    }

    async fn list_all_columns(&self, _database: &str) -> Result<Vec<CompletionColumn>, String> {
        self.catalog_completions().await
    }

    async fn list_foreign_keys(
        &self,
        database: &str,
        table: &TableRef,
    ) -> Result<Vec<ForeignKeyInfo>, String> {
        let _ = database;
        let pool = self.get_pool().await?;
        let rows = sqlx::query(
            r#"
            SELECT
                con.conname AS name,
                att.attname AS column_name,
                ref_nsp.nspname AS referenced_schema,
                ref_rel.relname AS referenced_table,
                ref_att.attname AS referenced_column
            FROM pg_constraint con
            JOIN pg_class rel ON rel.oid = con.conrelid
            JOIN pg_namespace nsp ON nsp.oid = rel.relnamespace
            JOIN unnest(con.conkey) WITH ORDINALITY AS k(attnum, ord) ON TRUE
            JOIN pg_attribute att ON att.attrelid = rel.oid AND att.attnum = k.attnum
            JOIN pg_class ref_rel ON ref_rel.oid = con.confrelid
            JOIN pg_namespace ref_nsp ON ref_nsp.oid = ref_rel.relnamespace
            JOIN unnest(con.confkey) WITH ORDINALITY AS fk(attnum, ord) ON fk.ord = k.ord
            JOIN pg_attribute ref_att ON ref_att.attrelid = ref_rel.oid AND ref_att.attnum = fk.attnum
            WHERE con.contype = 'f'
              AND nsp.nspname = $1
              AND rel.relname = $2
            ORDER BY con.conname, k.ord
            "#,
        )
        .bind(Self::schema_name(&table.schema))
        .bind(&table.name)
        .fetch_all(&pool)
        .await
        .map_err(|e| e.to_string())?;

        Ok(rows
            .iter()
            .map(|r| ForeignKeyInfo {
                name: r.try_get::<String, _>(0).unwrap_or_default(),
                column: r.try_get::<String, _>(1).unwrap_or_default(),
                referenced_schema: r.try_get::<String, _>(2).unwrap_or_default(),
                referenced_table: r.try_get::<String, _>(3).unwrap_or_default(),
                referenced_column: r.try_get::<String, _>(4).unwrap_or_default(),
            })
            .collect())
    }

    async fn list_indexes(
        &self,
        database: &str,
        table: &TableRef,
    ) -> Result<Vec<IndexInfo>, String> {
        let _ = database;
        let pool = self.get_pool().await?;
        let rows = sqlx::query(
            r#"
            SELECT
                ic.relname AS name,
                bool_or(ix.indisunique) AS is_unique,
                bool_or(ix.indisprimary) AS is_primary,
                array_agg(att.attname ORDER BY k.ord) AS columns,
                EXISTS (SELECT 1 FROM pg_constraint con WHERE con.conindid = ic.oid
                        AND con.contype IN ('p', 'u', 'x')) AS is_constraint
            FROM pg_index ix
            JOIN pg_class ic ON ic.oid = ix.indexrelid
            JOIN pg_class tc ON tc.oid = ix.indrelid
            JOIN pg_namespace nsp ON nsp.oid = tc.relnamespace
            JOIN unnest(ix.indkey) WITH ORDINALITY AS k(attnum, ord) ON TRUE
            JOIN pg_attribute att ON att.attrelid = tc.oid AND att.attnum = k.attnum
            WHERE nsp.nspname = $1
              AND tc.relname = $2
            GROUP BY ic.relname, ic.oid
            ORDER BY ic.relname
            "#,
        )
        .bind(Self::schema_name(&table.schema))
        .bind(&table.name)
        .fetch_all(&pool)
        .await
        .map_err(|e| e.to_string())?;

        Ok(rows
            .iter()
            .map(|r| IndexInfo {
                name: r.try_get::<String, _>(0).unwrap_or_default(),
                unique: r.try_get::<bool, _>(1).unwrap_or(false),
                primary: r.try_get::<bool, _>(2).unwrap_or(false),
                columns: r.try_get::<Vec<String>, _>(3).unwrap_or_default(),
                constraint: r.try_get::<bool, _>(4).unwrap_or(false),
            })
            .collect())
    }

    async fn execute_limited(&self, sql: &str, max_rows: u64) -> Result<QueryResult, String> {
        let pool = self.get_pool().await?;
        let mut conn = pool.acquire().await.map_err(|e| e.to_string())?;
        session::run_statement(&mut conn, sql, max_rows, None)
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
        let session =
            session::PgSession::open(Self::connect_options(&config)?, config.options.read_only)
                .await?;
        Ok(Box::new(session))
    }

    async fn use_database(&self, database: &str) -> Result<(), String> {
        let cfg = {
            let guard = self.config.lock().await;
            guard.clone().ok_or_else(|| "not connected".to_string())?
        };
        let mut new_cfg = cfg;
        new_cfg.database = database.to_string();
        let new_pool = Self::pool_options(&new_cfg)
            .max_connections(5)
            .connect_with(Self::connect_options(&new_cfg)?)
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
    use super::PostgresDriver;

    #[test]
    fn quote_ident_escapes_double_quote() {
        assert_eq!(PostgresDriver::quote_ident("a\"b"), "\"a\"\"b\"");
    }
}
