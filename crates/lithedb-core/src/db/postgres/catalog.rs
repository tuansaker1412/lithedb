use super::*;

use sqlx::postgres::PgRow;

use crate::config::connection::DriverType;
use crate::db::catalog::{
    CompletionColumn, DbObject, ObjectGroup, ObjectKind, SchemaInfo, TableRef,
};
use crate::db::ddl::quote_table;

/// Columns that newer servers added to the catalog are read through `to_jsonb`, so the
/// queries also work on servers without them.
const COLUMNS: &str = r#"
    SELECT
        att.attname::text,
        format_type(att.atttypid, att.atttypmod),
        NOT att.attnotnull,
        EXISTS (
            SELECT 1 FROM pg_constraint con
            WHERE con.contype = 'p' AND con.conrelid = rel.oid AND att.attnum = ANY(con.conkey)
        ),
        COALESCE(to_jsonb(att) ->> 'attidentity', ''),
        COALESCE(to_jsonb(att) ->> 'attgenerated', ''),
        pg_get_expr(def.adbin, def.adrelid),
        (SELECT quote_ident(cn.nspname) || '.' || quote_ident(co.collname)
         FROM pg_collation co JOIN pg_namespace cn ON cn.oid = co.collnamespace
         JOIN pg_type typ ON typ.oid = att.atttypid
         WHERE co.oid = att.attcollation AND att.attcollation <> typ.typcollation),
        att.attislocal,
        quote_literal(col_description(rel.oid, att.attnum))
    FROM pg_attribute att
    JOIN pg_class rel ON rel.oid = att.attrelid
    JOIN pg_namespace nsp ON nsp.oid = rel.relnamespace
    LEFT JOIN pg_attrdef def ON def.adrelid = rel.oid AND def.adnum = att.attnum
    WHERE nsp.nspname = $1 AND rel.relname = $2 AND att.attnum > 0 AND NOT att.attisdropped
      AND rel.relkind IN ('r', 'p', 'v', 'm', 'f')
    ORDER BY att.attnum
"#;

struct CatalogColumn {
    name: String,
    data_type: String,
    nullable: bool,
    primary_key: bool,
    identity: String,
    generated: String,
    default: Option<String>,
    collation: Option<String>,
    local: bool,
    comment: Option<String>,
}

fn text(row: &PgRow, index: usize) -> Result<String, String> {
    row.try_get(index).map_err(|e| e.to_string())
}

fn optional(row: &PgRow, index: usize) -> Result<Option<String>, String> {
    row.try_get(index).map_err(|e| e.to_string())
}

fn flag(row: &PgRow, index: usize) -> Result<bool, String> {
    row.try_get(index).map_err(|e| e.to_string())
}

impl PostgresDriver {
    pub(crate) fn schema_name(schema: &str) -> &str {
        if schema.is_empty() {
            "public"
        } else {
            schema
        }
    }

    async fn rows(&self, sql: &str, args: &[&str]) -> Result<Vec<PgRow>, String> {
        let pool = self.get_pool().await?;
        let mut query = sqlx::query(sql);
        for arg in args {
            query = query.bind(arg.to_string());
        }
        query.fetch_all(&pool).await.map_err(|e| e.to_string())
    }

    async fn read_columns(&self, table: &TableRef) -> Result<Vec<CatalogColumn>, String> {
        let schema = Self::schema_name(&table.schema);
        self.rows(COLUMNS, &[schema, &table.name])
            .await?
            .iter()
            .map(|row| {
                Ok(CatalogColumn {
                    name: text(row, 0)?,
                    data_type: text(row, 1)?,
                    nullable: flag(row, 2)?,
                    primary_key: flag(row, 3)?,
                    identity: text(row, 4)?,
                    generated: text(row, 5)?,
                    default: optional(row, 6)?,
                    collation: optional(row, 7)?,
                    local: flag(row, 8)?,
                    comment: optional(row, 9)?,
                })
            })
            .collect()
    }

    pub(super) async fn catalog_columns(
        &self,
        table: &TableRef,
    ) -> Result<Vec<ColumnInfo>, String> {
        let columns = self.read_columns(table).await?;
        Ok(columns
            .into_iter()
            .map(|c| ColumnInfo {
                auto_increment: !c.identity.is_empty()
                    || c.default
                        .as_deref()
                        .is_some_and(|d| d.starts_with("nextval(")),
                default_value: c.default.filter(|_| c.generated.is_empty()),
                generated: !c.generated.is_empty(),
                name: c.name,
                data_type: c.data_type,
                nullable: c.nullable,
                is_primary_key: c.primary_key,
            })
            .collect())
    }

    pub(super) async fn catalog_schemas(&self) -> Result<Vec<SchemaInfo>, String> {
        let sql = "SELECT nspname::text, nspname ~ '^pg_' OR nspname = 'information_schema' \
             FROM pg_namespace WHERE nspname !~ '^pg_(toast|temp_|toast_temp_)' ORDER BY 2, 1";
        self.rows(sql, &[])
            .await?
            .iter()
            .map(|row| {
                Ok(SchemaInfo {
                    name: text(row, 0)?,
                    system: flag(row, 1)?,
                })
            })
            .collect()
    }

    pub(super) async fn catalog_objects(
        &self,
        schema: &str,
        group: ObjectGroup,
    ) -> Result<Vec<DbObject>, String> {
        let relations = |kinds: &str| {
            format!(
                "SELECT c.relname::text, c.relkind::text, '' FROM pg_class c \
                 JOIN pg_namespace n ON n.oid = c.relnamespace \
                 WHERE n.nspname = $1 AND c.relkind IN ({kinds}) ORDER BY 1"
            )
        };
        let sql = match group {
            ObjectGroup::Tables => relations("'r', 'p', 'f'"),
            ObjectGroup::Views => relations("'v', 'm'"),
            ObjectGroup::Sequences => relations("'S'"),
            // Aggregates are left out because the server cannot print their definition.
            ObjectGroup::Routines => "SELECT p.proname::text, \
                 CASE WHEN to_jsonb(p) ->> 'prokind' = 'p' THEN 'procedure' ELSE 'function' END, \
                 pg_get_function_identity_arguments(p.oid) \
                 FROM pg_proc p JOIN pg_namespace n ON n.oid = p.pronamespace \
                 WHERE n.nspname = $1 \
                 AND NOT EXISTS (SELECT 1 FROM pg_aggregate a WHERE a.aggfnoid = p.oid) \
                 ORDER BY 1, 3"
                .to_string(),
            ObjectGroup::Triggers => "SELECT t.tgname::text, 'trigger', c.relname::text \
                 FROM pg_trigger t JOIN pg_class c ON c.oid = t.tgrelid \
                 JOIN pg_namespace n ON n.oid = c.relnamespace \
                 WHERE n.nspname = $1 AND NOT t.tgisinternal ORDER BY 1, 3"
                .to_string(),
        };
        let schema = Self::schema_name(schema);
        self.rows(&sql, &[schema])
            .await?
            .iter()
            .map(|row| {
                Ok(DbObject {
                    schema: schema.to_string(),
                    name: text(row, 0)?,
                    kind: match text(row, 1)?.as_str() {
                        "f" => ObjectKind::ForeignTable,
                        "v" => ObjectKind::View,
                        "m" => ObjectKind::MaterializedView,
                        "S" => ObjectKind::Sequence,
                        "function" => ObjectKind::Function,
                        "procedure" => ObjectKind::Procedure,
                        "trigger" => ObjectKind::Trigger,
                        _ => ObjectKind::Table,
                    },
                    detail: text(row, 2)?,
                })
            })
            .collect()
    }

    pub(super) async fn catalog_completions(&self) -> Result<Vec<CompletionColumn>, String> {
        let sql = "SELECT n.nspname::text, c.relname::text, a.attname::text, \
                 pg_table_is_visible(c.oid) \
             FROM pg_class c JOIN pg_namespace n ON n.oid = c.relnamespace \
             JOIN pg_attribute a ON a.attrelid = c.oid AND a.attnum > 0 AND NOT a.attisdropped \
             WHERE c.relkind IN ('r', 'p', 'v', 'm', 'f') \
               AND n.nspname !~ '^pg_' AND n.nspname <> 'information_schema' \
             ORDER BY pg_table_is_visible(c.oid) DESC, 1, 2, a.attnum LIMIT 50000";
        self.rows(sql, &[])
            .await?
            .iter()
            .map(|row| {
                Ok(CompletionColumn {
                    schema: text(row, 0)?,
                    table: text(row, 1)?,
                    column: text(row, 2)?,
                    visible: flag(row, 3)?,
                })
            })
            .collect()
    }

    pub(super) async fn catalog_ddl(&self, object: &DbObject) -> Result<String, String> {
        let schema = Self::schema_name(&object.schema);
        let table = TableRef::new(schema, &object.name);
        let missing = || format!("\"{}\" was not found", object.name);
        let single = |rows: Vec<PgRow>| -> Result<String, String> {
            text(rows.first().ok_or_else(missing)?, 0)
        };
        match object.kind {
            ObjectKind::Table | ObjectKind::ForeignTable => self.table_ddl(&table).await,
            ObjectKind::View | ObjectKind::MaterializedView => self.view_ddl(&table).await,
            ObjectKind::Function | ObjectKind::Procedure => {
                let sql = "SELECT pg_get_functiondef(p.oid) FROM pg_proc p \
                     JOIN pg_namespace n ON n.oid = p.pronamespace \
                     WHERE n.nspname = $1 AND p.proname = $2 \
                       AND pg_get_function_identity_arguments(p.oid) = $3";
                let rows = self
                    .rows(sql, &[schema, &object.name, &object.detail])
                    .await?;
                Ok(format!("{};\n", single(rows)?.trim_end()))
            }
            ObjectKind::Trigger => {
                let sql = "SELECT pg_get_triggerdef(t.oid) FROM pg_trigger t \
                     JOIN pg_class c ON c.oid = t.tgrelid \
                     JOIN pg_namespace n ON n.oid = c.relnamespace \
                     WHERE n.nspname = $1 AND t.tgname = $2 AND c.relname = $3 \
                       AND NOT t.tgisinternal";
                let rows = self
                    .rows(sql, &[schema, &object.name, &object.detail])
                    .await?;
                Ok(format!("{};\n", single(rows)?))
            }
            ObjectKind::Sequence => {
                let sql = "SELECT format(E'CREATE SEQUENCE %I.%I\\n    AS %s\\n    \
                     INCREMENT BY %s\\n    MINVALUE %s\\n    MAXVALUE %s\\n    START WITH %s\\n    \
                     CACHE %s%s', n.nspname, c.relname, format_type(s.seqtypid, NULL), \
                     s.seqincrement, s.seqmin, s.seqmax, s.seqstart, s.seqcache, \
                     CASE WHEN s.seqcycle THEN E'\\n    CYCLE' ELSE '' END) \
                     FROM pg_sequence s JOIN pg_class c ON c.oid = s.seqrelid \
                     JOIN pg_namespace n ON n.oid = c.relnamespace \
                     WHERE n.nspname = $1 AND c.relname = $2";
                let rows = self.rows(sql, &[schema, &object.name]).await?;
                Ok(format!("{};\n", single(rows)?))
            }
        }
    }

    async fn view_ddl(&self, view: &TableRef) -> Result<String, String> {
        let sql = "SELECT pg_get_viewdef(c.oid, true), c.relkind = 'm', \
                 array_to_string(c.reloptions, ', ') \
             FROM pg_class c JOIN pg_namespace n ON n.oid = c.relnamespace \
             WHERE n.nspname = $1 AND c.relname = $2 AND c.relkind IN ('v', 'm')";
        let rows = self.rows(sql, &[&view.schema, &view.name]).await?;
        let row = rows
            .first()
            .ok_or_else(|| format!("\"{}\" was not found", view.name))?;
        let kind = if flag(row, 1)? {
            "CREATE MATERIALIZED VIEW"
        } else {
            "CREATE OR REPLACE VIEW"
        };
        let options = optional(row, 2)?.map_or(String::new(), |o| format!(" WITH ({o})"));
        let query = text(row, 0)?;
        let mut ddl = format!(
            "{kind} {}{options} AS\n{};\n",
            quote_table(&DriverType::PostgreSQL, view),
            query.trim_end().trim_end_matches(';')
        );
        self.append_indexes(view, &mut ddl).await?;
        self.append_comments(view, &mut ddl).await?;
        Ok(ddl)
    }

    async fn table_ddl(&self, table: &TableRef) -> Result<String, String> {
        let names: &[&str] = &[&table.schema, &table.name];
        let target = quote_table(&DriverType::PostgreSQL, table);
        let sql = r#"
            SELECT
                c.relpersistence = 'u',
                CASE WHEN c.relkind = 'p' THEN pg_get_partkeydef(c.oid) END,
                CASE WHEN to_jsonb(c) ->> 'relispartition' = 'true'
                     THEN pg_get_expr(c.relpartbound, c.oid) END,
                (SELECT string_agg(i.inhparent::regclass::text, ', ' ORDER BY i.inhseqno)
                 FROM pg_inherits i WHERE i.inhrelid = c.oid),
                array_to_string(c.reloptions, ', '),
                (SELECT quote_ident(s.srvname) || COALESCE(' OPTIONS (' || (
                     SELECT string_agg(format('%I %L', option_name, option_value), ', ')
                     FROM pg_options_to_table(ft.ftoptions)) || ')', '')
                 FROM pg_foreign_table ft JOIN pg_foreign_server s ON s.oid = ft.ftserver
                 WHERE ft.ftrelid = c.oid)
            FROM pg_class c JOIN pg_namespace n ON n.oid = c.relnamespace
            WHERE n.nspname = $1 AND c.relname = $2 AND c.relkind IN ('r', 'p', 'f')
        "#;
        let rows = self.rows(sql, names).await?;
        let row = rows
            .first()
            .ok_or_else(|| format!("\"{}\" was not found", table.name))?;
        let bound = optional(row, 2)?;
        let parents = optional(row, 3)?;
        let server = optional(row, 5)?;

        let mut lines = Vec::new();
        for column in self.read_columns(table).await? {
            if bound.is_some() || !column.local {
                continue;
            }
            lines.push(Self::column_ddl(&column));
        }
        let constraints = "SELECT quote_ident(con.conname), pg_get_constraintdef(con.oid) \
             FROM pg_constraint con JOIN pg_class c ON c.oid = con.conrelid \
             JOIN pg_namespace n ON n.oid = c.relnamespace \
             WHERE n.nspname = $1 AND c.relname = $2 AND con.conislocal \
               AND con.contype IN ('p', 'u', 'c', 'f', 'x') \
             ORDER BY position(con.contype::text IN 'pucxf'), con.conname";
        for row in self.rows(constraints, names).await? {
            lines.push(format!("CONSTRAINT {} {}", text(&row, 0)?, text(&row, 1)?));
        }

        let kind = match (&server, flag(row, 0)?) {
            (Some(_), _) => "FOREIGN TABLE",
            (None, true) => "UNLOGGED TABLE",
            (None, false) => "TABLE",
        };
        let body = if lines.is_empty() {
            String::new()
        } else {
            format!("\n    {}\n", lines.join(",\n    "))
        };
        let mut ddl = format!("CREATE {kind} {target}");
        match (&bound, &parents) {
            (Some(bound), Some(parent)) => {
                ddl.push_str(&format!(" PARTITION OF {parent}"));
                if !body.is_empty() {
                    ddl.push_str(&format!(" ({body})"));
                }
                ddl.push_str(&format!(" {bound}"));
            }
            (_, parents) => {
                ddl.push_str(&format!(" ({body})"));
                if let Some(parents) = parents {
                    ddl.push_str(&format!(" INHERITS ({parents})"));
                }
            }
        }
        if let Some(key) = optional(row, 1)? {
            ddl.push_str(&format!(" PARTITION BY {key}"));
        }
        if let Some(server) = server {
            ddl.push_str(&format!(" SERVER {server}"));
        }
        if let Some(options) = optional(row, 4)? {
            ddl.push_str(&format!(" WITH ({options})"));
        }
        ddl.push_str(";\n");
        self.append_indexes(table, &mut ddl).await?;
        self.append_comments(table, &mut ddl).await?;
        Ok(ddl)
    }

    fn column_ddl(column: &CatalogColumn) -> String {
        let mut sql = format!("{} {}", Self::quote_ident(&column.name), column.data_type);
        if let Some(collation) = &column.collation {
            sql.push_str(&format!(" COLLATE {collation}"));
        }
        let expression = column.default.as_deref().unwrap_or_default();
        match (column.identity.as_str(), column.generated.as_str()) {
            ("a", _) => sql.push_str(" GENERATED ALWAYS AS IDENTITY"),
            ("d", _) => sql.push_str(" GENERATED BY DEFAULT AS IDENTITY"),
            (_, "s") => sql.push_str(&format!(" GENERATED ALWAYS AS ({expression}) STORED")),
            (_, "v") => sql.push_str(&format!(" GENERATED ALWAYS AS ({expression}) VIRTUAL")),
            _ if !expression.is_empty() => sql.push_str(&format!(" DEFAULT {expression}")),
            _ => {}
        }
        if !column.nullable {
            sql.push_str(" NOT NULL");
        }
        sql
    }

    /// Indexes that belong to a constraint are already part of the table definition.
    async fn append_indexes(&self, table: &TableRef, ddl: &mut String) -> Result<(), String> {
        let sql = "SELECT pg_get_indexdef(i.indexrelid) FROM pg_index i \
             JOIN pg_class c ON c.oid = i.indrelid JOIN pg_class ic ON ic.oid = i.indexrelid \
             JOIN pg_namespace n ON n.oid = c.relnamespace \
             WHERE n.nspname = $1 AND c.relname = $2 AND NOT EXISTS \
                 (SELECT 1 FROM pg_constraint con WHERE con.conindid = i.indexrelid \
                  AND con.contype IN ('p', 'u', 'x')) \
             ORDER BY ic.relname";
        for (index, row) in self
            .rows(sql, &[&table.schema, &table.name])
            .await?
            .iter()
            .enumerate()
        {
            let gap = if index == 0 { "\n" } else { "" };
            ddl.push_str(&format!("{gap}{};\n", text(row, 0)?));
        }
        Ok(())
    }

    async fn append_comments(&self, table: &TableRef, ddl: &mut String) -> Result<(), String> {
        let sql = "SELECT quote_literal(obj_description(c.oid, 'pg_class')), \
                 CASE c.relkind WHEN 'v' THEN 'VIEW' WHEN 'm' THEN 'MATERIALIZED VIEW' \
                 WHEN 'f' THEN 'FOREIGN TABLE' ELSE 'TABLE' END \
             FROM pg_class c JOIN pg_namespace n ON n.oid = c.relnamespace \
             WHERE n.nspname = $1 AND c.relname = $2";
        let target = quote_table(&DriverType::PostgreSQL, table);
        let mut comments = Vec::new();
        for row in self.rows(sql, &[&table.schema, &table.name]).await? {
            if let Some(comment) = optional(&row, 0)? {
                let kind = text(&row, 1)?;
                comments.push(format!("COMMENT ON {kind} {target} IS {comment};\n"));
            }
        }
        for column in self.read_columns(table).await? {
            if let Some(comment) = column.comment {
                let name = Self::quote_ident(&column.name);
                comments.push(format!("COMMENT ON COLUMN {target}.{name} IS {comment};\n"));
            }
        }
        if !comments.is_empty() {
            ddl.push('\n');
            ddl.push_str(&comments.concat());
        }
        Ok(())
    }
}
