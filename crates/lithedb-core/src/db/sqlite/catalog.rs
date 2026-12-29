use super::*;

use crate::db::catalog::{CompletionColumn, DbObject, ObjectGroup, ObjectKind};

impl SqliteDriver {
    pub(super) async fn catalog_objects(
        &self,
        group: ObjectGroup,
    ) -> Result<Vec<DbObject>, String> {
        let (kind, object_type) = match group {
            ObjectGroup::Tables => (ObjectKind::Table, "table"),
            ObjectGroup::Views => (ObjectKind::View, "view"),
            ObjectGroup::Triggers => (ObjectKind::Trigger, "trigger"),
            ObjectGroup::Routines | ObjectGroup::Sequences => return Ok(Vec::new()),
        };
        let pool = self.get_pool().await?;
        let rows = sqlx::query(
            "SELECT name, tbl_name FROM sqlite_master \
             WHERE type = ? AND name NOT LIKE 'sqlite\\_%' ESCAPE '\\' ORDER BY name",
        )
        .bind(object_type)
        .fetch_all(&pool)
        .await
        .map_err(|e| e.to_string())?;
        rows.iter()
            .map(|row| {
                let table: String = row.try_get(1).map_err(|e| e.to_string())?;
                Ok(DbObject {
                    schema: String::new(),
                    name: row.try_get(0).map_err(|e| e.to_string())?,
                    kind,
                    detail: if kind == ObjectKind::Trigger {
                        table
                    } else {
                        String::new()
                    },
                })
            })
            .collect()
    }

    pub(super) async fn catalog_completions(&self) -> Result<Vec<CompletionColumn>, String> {
        let pool = self.get_pool().await?;
        let rows = sqlx::query(
            "SELECT m.name, c.name FROM sqlite_master m JOIN pragma_table_info(m.name) c \
             WHERE m.type IN ('table', 'view') AND m.name NOT LIKE 'sqlite_%' \
             ORDER BY m.name, c.cid",
        )
        .fetch_all(&pool)
        .await
        .map_err(|e| e.to_string())?;
        Ok(rows
            .iter()
            .filter_map(|r| {
                Some(CompletionColumn {
                    schema: String::new(),
                    table: r.try_get(0).ok()?,
                    column: r.try_get(1).ok()?,
                    visible: true,
                })
            })
            .collect())
    }

    pub(super) async fn catalog_ddl(&self, object: &DbObject) -> Result<String, String> {
        let pool = self.get_pool().await?;
        let object_type = match object.kind {
            ObjectKind::View => "view",
            ObjectKind::Trigger => "trigger",
            _ => "table",
        };
        let ddl = sqlx::query_scalar::<_, String>(
            "SELECT sql FROM sqlite_master WHERE type = ? AND name = ?",
        )
        .bind(object_type)
        .bind(&object.name)
        .fetch_optional(&pool)
        .await
        .map_err(|e| e.to_string())?
        .ok_or_else(|| format!("\"{}\" was not found", object.name))?;
        let mut ddl = format!("{ddl};\n");
        if object_type == "table" {
            let indexes = sqlx::query_scalar::<_, String>(
                "SELECT sql FROM sqlite_master \
                 WHERE type = 'index' AND tbl_name = ? AND sql IS NOT NULL ORDER BY name",
            )
            .bind(&object.name)
            .fetch_all(&pool)
            .await
            .map_err(|e| e.to_string())?;
            for (index, sql) in indexes.iter().enumerate() {
                let gap = if index == 0 { "\n" } else { "" };
                ddl.push_str(&format!("{gap}{sql};\n"));
            }
        }
        Ok(ddl)
    }
}
