use super::*;

use sqlx::mysql::MySqlRow;
use sqlx::Executor;

use crate::config::connection::DriverType;
use crate::db::catalog::{CompletionColumn, DbObject, ObjectGroup, ObjectKind, TableRef};
use crate::db::ddl::{self, quote_table, ColumnDefinition, SchemaChange};

impl MySqlDriver {
    pub(super) async fn catalog_objects(
        &self,
        database: &str,
        group: ObjectGroup,
    ) -> Result<Vec<DbObject>, String> {
        // MariaDB lists its sequences next to the tables.
        let sql = match group {
            ObjectGroup::Tables => {
                "SELECT table_name, 'table', '' FROM information_schema.tables \
                 WHERE table_schema = ? AND table_type NOT IN ('VIEW', 'SYSTEM VIEW', 'SEQUENCE') \
                 ORDER BY table_name"
            }
            ObjectGroup::Views => {
                "SELECT table_name, 'view', '' FROM information_schema.tables \
                 WHERE table_schema = ? AND table_type IN ('VIEW', 'SYSTEM VIEW') \
                 ORDER BY table_name"
            }
            ObjectGroup::Routines => {
                "SELECT routine_name, LOWER(routine_type), '' FROM information_schema.routines \
                 WHERE routine_schema = ? AND routine_type IN ('FUNCTION', 'PROCEDURE') \
                 ORDER BY routine_name"
            }
            ObjectGroup::Triggers => {
                "SELECT trigger_name, 'trigger', event_object_table \
                 FROM information_schema.triggers WHERE trigger_schema = ? ORDER BY trigger_name"
            }
            ObjectGroup::Sequences => return Ok(Vec::new()),
        };
        let pool = self.get_pool().await?;
        let rows = sqlx::query(sql)
            .bind(database)
            .fetch_all(&pool)
            .await
            .map_err(|e| e.to_string())?;
        let unreadable = || "The server returned an unreadable name".to_string();
        rows.iter()
            .map(|row| {
                Ok(DbObject {
                    schema: String::new(),
                    name: Self::text(row, 0).ok_or_else(unreadable)?,
                    kind: match Self::text(row, 1).ok_or_else(unreadable)?.as_str() {
                        "view" => ObjectKind::View,
                        "function" => ObjectKind::Function,
                        "procedure" => ObjectKind::Procedure,
                        "trigger" => ObjectKind::Trigger,
                        _ => ObjectKind::Table,
                    },
                    detail: Self::text(row, 2).unwrap_or_default(),
                })
            })
            .collect()
    }

    pub(super) async fn catalog_completions(
        &self,
        database: &str,
    ) -> Result<Vec<CompletionColumn>, String> {
        let pool = self.get_pool().await?;
        let rows = sqlx::query(
            "SELECT table_name, column_name FROM information_schema.columns \
             WHERE table_schema = ? ORDER BY table_name, ordinal_position LIMIT 50000",
        )
        .bind(database)
        .fetch_all(&pool)
        .await
        .map_err(|e| e.to_string())?;
        Ok(rows
            .iter()
            .filter_map(|r| {
                Some(CompletionColumn {
                    schema: String::new(),
                    table: Self::text(r, 0)?,
                    column: Self::text(r, 1)?,
                    visible: true,
                })
            })
            .collect())
    }

    /// Sent as plain text, because the server cannot prepare every SHOW CREATE statement.
    async fn show_create(&self, sql: &str) -> Result<MySqlRow, String> {
        let pool = self.get_pool().await?;
        (&pool).fetch_one(sql).await.map_err(|e| e.to_string())
    }

    pub(super) async fn catalog_ddl(&self, object: &DbObject) -> Result<String, String> {
        let (keyword, column) = match object.kind {
            ObjectKind::View | ObjectKind::MaterializedView => ("VIEW", 1),
            ObjectKind::Function => ("FUNCTION", 2),
            ObjectKind::Procedure => ("PROCEDURE", 2),
            ObjectKind::Trigger => ("TRIGGER", 2),
            _ => ("TABLE", 1),
        };
        let name = TableRef::new(&object.schema, &object.name);
        let target = quote_table(&DriverType::MySQL, &name);
        let row = self
            .show_create(&format!("SHOW CREATE {keyword} {target}"))
            .await?;
        let ddl = Self::text(&row, column).ok_or_else(|| {
            format!(
                "Your account is not allowed to read the definition of \"{}\"",
                object.name
            )
        })?;
        // The body of a routine contains semicolons, so clients need another delimiter.
        Ok(match object.kind {
            ObjectKind::Function | ObjectKind::Procedure | ObjectKind::Trigger => {
                format!("DELIMITER $$\n{ddl}$$\nDELIMITER ;\n")
            }
            _ => format!("{ddl};\n"),
        })
    }

    pub(super) async fn create_table_sql(&self, table: &TableRef) -> Result<String, String> {
        let target = quote_table(&DriverType::MySQL, table);
        let row = self
            .show_create(&format!("SHOW CREATE TABLE {target}"))
            .await?;
        Self::text(&row, 1).ok_or_else(|| "The table definition is empty".to_string())
    }

    pub(super) async fn plan(&self, change: &SchemaChange) -> Result<Vec<String>, String> {
        let SchemaChange::AlterColumn { table, column, .. } = change else {
            return ddl::plan(&DriverType::MySQL, change, None);
        };
        let pool = self.get_pool().await?;
        let row = sqlx::query(
            "SELECT column_name, column_type FROM information_schema.columns \
             WHERE table_schema = COALESCE(NULLIF(?, ''), DATABASE()) \
               AND table_name = ? AND column_name = ?",
        )
        .bind(&table.schema)
        .bind(&table.name)
        .bind(column)
        .fetch_optional(&pool)
        .await
        .map_err(|e| e.to_string())?;
        let data_type = row
            .and_then(|r| Self::text(&r, 1))
            .ok_or_else(|| format!("Column \"{column}\" was not found"))?;
        let create = self.create_table_sql(table).await?;
        let definition = ColumnDefinition::find(&create, column, &data_type);
        if definition.is_none() {
            return Err(format!(
                "The definition of \"{column}\" could not be read safely. Change it in the SQL \
                 editor instead."
            ));
        }
        ddl::plan(&DriverType::MySQL, change, definition.as_ref())
    }
}
