use serde::Deserialize;

use super::catalog::TableRef;
use super::mysql::MySqlDriver;
use super::postgres::PostgresDriver;
use super::sql_text;
use super::sqlite::SqliteDriver;
use crate::config::connection::DriverType;

#[derive(Debug, Clone, PartialEq, Eq, Deserialize)]
pub struct ColumnSpec {
    pub name: String,
    pub data_type: String,
    #[serde(default = "yes")]
    pub nullable: bool,
    /// A default written as SQL.
    #[serde(default)]
    pub default_value: Option<String>,
    #[serde(default)]
    pub primary_key: bool,
    #[serde(default)]
    pub auto_increment: bool,
}

fn yes() -> bool {
    true
}

/// A change to the schema. Fields of `AlterColumn` that are not set stay as they are.
#[derive(Debug, Clone, PartialEq, Eq, Deserialize)]
#[serde(tag = "action", rename_all = "snake_case")]
pub enum SchemaChange {
    CreateTable {
        table: TableRef,
        columns: Vec<ColumnSpec>,
    },
    RenameTable {
        table: TableRef,
        new_name: String,
    },
    TruncateTable {
        table: TableRef,
    },
    DropTable {
        table: TableRef,
        #[serde(default)]
        cascade: bool,
    },
    AddColumn {
        table: TableRef,
        column: ColumnSpec,
    },
    AlterColumn {
        table: TableRef,
        column: String,
        #[serde(flatten)]
        edit: ColumnEdit,
    },
    DropColumn {
        table: TableRef,
        column: String,
    },
    CreateIndex {
        table: TableRef,
        name: String,
        columns: Vec<String>,
        #[serde(default)]
        unique: bool,
    },
    DropIndex {
        table: TableRef,
        name: String,
        #[serde(default)]
        primary: bool,
        #[serde(default)]
        constraint: bool,
    },
    AddForeignKey {
        table: TableRef,
        #[serde(default)]
        name: String,
        columns: Vec<String>,
        referenced_table: TableRef,
        referenced_columns: Vec<String>,
        #[serde(default)]
        on_delete: String,
        #[serde(default)]
        on_update: String,
    },
    DropForeignKey {
        table: TableRef,
        name: String,
    },
}

#[derive(Debug, Clone, Default, PartialEq, Eq, Deserialize)]
pub struct ColumnEdit {
    #[serde(default)]
    pub new_name: Option<String>,
    #[serde(default)]
    pub data_type: Option<String>,
    #[serde(default)]
    pub nullable: Option<bool>,
    #[serde(default)]
    pub set_default: Option<String>,
    #[serde(default)]
    pub drop_default: bool,
}

impl ColumnEdit {
    fn only_renames(&self) -> bool {
        self.data_type.is_none()
            && self.nullable.is_none()
            && self.set_default.is_none()
            && !self.drop_default
    }
}

pub(crate) fn quote_ident(driver: &DriverType, name: &str) -> String {
    match driver {
        DriverType::PostgreSQL => PostgresDriver::quote_ident(name),
        DriverType::MySQL => MySqlDriver::quote_ident(name),
        DriverType::SQLite => SqliteDriver::quote_ident(name),
    }
}

pub(crate) fn quote_table(driver: &DriverType, table: &TableRef) -> String {
    let name = quote_ident(driver, &table.name);
    match driver {
        DriverType::PostgreSQL => {
            let schema = PostgresDriver::schema_name(&table.schema);
            format!("{}.{name}", quote_ident(driver, schema))
        }
        DriverType::MySQL if !table.schema.is_empty() => {
            format!("{}.{name}", quote_ident(driver, &table.schema))
        }
        _ => name,
    }
}

fn required<'a>(value: &'a str, what: &str) -> Result<&'a str, String> {
    if value.trim().is_empty() {
        return Err(format!("{what} cannot be empty"));
    }
    Ok(value)
}

/// Types and defaults are SQL the user typed. They must not smuggle in another statement.
fn fragment<'a>(driver: &DriverType, sql: &'a str, what: &str) -> Result<&'a str, String> {
    let sql = sql.trim();
    let statements = sql_text::split(driver, sql);
    if sql.contains(';') && statements.first().map(|s| s.text.as_str()) != Some(sql) {
        return Err(format!("{what} must not contain a semicolon"));
    }
    Ok(sql)
}

fn column_list(driver: &DriverType, columns: &[String]) -> Result<String, String> {
    if columns.is_empty() {
        return Err("Pick at least one column".to_string());
    }
    let mut quoted = Vec::with_capacity(columns.len());
    for column in columns {
        quoted.push(quote_ident(driver, required(column, "Column name")?));
    }
    Ok(quoted.join(", "))
}

fn column_sql(
    driver: &DriverType,
    column: &ColumnSpec,
    inline_key: bool,
) -> Result<String, String> {
    let name = quote_ident(driver, required(&column.name, "Column name")?);
    let data_type = fragment(driver, &column.data_type, "The column type")?;
    if *driver != DriverType::SQLite {
        required(data_type, &format!("The type of column {name}"))?;
    }
    let mut sql = format!("{name} {data_type}").trim_end().to_string();
    if inline_key {
        sql.push_str(" PRIMARY KEY");
    }
    if column.auto_increment {
        match driver {
            DriverType::PostgreSQL => sql.push_str(" GENERATED BY DEFAULT AS IDENTITY"),
            DriverType::MySQL => sql.push_str(" AUTO_INCREMENT"),
            DriverType::SQLite if inline_key && data_type.eq_ignore_ascii_case("integer") => {
                sql.push_str(" AUTOINCREMENT")
            }
            DriverType::SQLite => {
                return Err(
                    "SQLite allows auto increment only on a single primary key column of type \
                     INTEGER"
                        .to_string(),
                )
            }
        }
    }
    if !column.nullable && !inline_key {
        sql.push_str(" NOT NULL");
    }
    if let Some(default) = &column.default_value {
        let default = fragment(driver, default, "The default")?;
        if !default.is_empty() {
            sql.push_str(&format!(" DEFAULT {default}"));
        }
    }
    Ok(sql)
}

fn create_table(
    driver: &DriverType,
    table: &TableRef,
    columns: &[ColumnSpec],
) -> Result<String, String> {
    if columns.is_empty() {
        return Err("Add at least one column".to_string());
    }
    let keys: Vec<String> = columns
        .iter()
        .filter(|c| c.primary_key)
        .map(|c| c.name.clone())
        .collect();
    let inline = *driver == DriverType::SQLite && keys.len() == 1;
    let mut lines = Vec::with_capacity(columns.len() + 1);
    for column in columns {
        lines.push(column_sql(driver, column, inline && column.primary_key)?);
    }
    if !keys.is_empty() && !inline {
        lines.push(format!("PRIMARY KEY ({})", column_list(driver, &keys)?));
    }
    Ok(format!(
        "CREATE TABLE {} (\n    {}\n)",
        quote_table(driver, table),
        lines.join(",\n    ")
    ))
}

fn referential_action(event: &str, action: &str) -> Result<String, String> {
    match action {
        "" => Ok(String::new()),
        "NO ACTION" | "RESTRICT" | "CASCADE" | "SET NULL" | "SET DEFAULT" => {
            Ok(format!(" ON {event} {action}"))
        }
        other => Err(format!("unknown foreign key action: {other}")),
    }
}

fn alter_postgres_column(
    target: &str,
    column: &str,
    edit: &ColumnEdit,
) -> Result<Vec<String>, String> {
    let driver = &DriverType::PostgreSQL;
    let name = quote_ident(driver, column);
    let alter = format!("ALTER TABLE {target} ALTER COLUMN {name}");
    let mut sql = Vec::new();
    // The old default may not convert to the new type, so it goes first.
    if edit.drop_default || (edit.data_type.is_some() && edit.set_default.is_some()) {
        sql.push(format!("{alter} DROP DEFAULT"));
    }
    if let Some(data_type) = &edit.data_type {
        let data_type = required(
            fragment(driver, data_type, "The column type")?,
            "The column type",
        )?;
        // No USING clause: an explicit cast would silently cut values that are too long.
        sql.push(format!("{alter} TYPE {data_type}"));
    }
    if let Some(default) = &edit.set_default {
        let default = required(fragment(driver, default, "The default")?, "The default")?;
        sql.push(format!("{alter} SET DEFAULT {default}"));
    }
    if let Some(nullable) = edit.nullable {
        let action = if nullable { "DROP" } else { "SET" };
        sql.push(format!("{alter} {action} NOT NULL"));
    }
    if let Some(new_name) = &edit.new_name {
        let new_name = quote_ident(driver, required(new_name, "Column name")?);
        sql.push(format!(
            "ALTER TABLE {target} RENAME COLUMN {name} TO {new_name}"
        ));
    }
    Ok(sql)
}

const SQLITE_ALTER: &str = "SQLite cannot change the type, default or NOT NULL of an existing \
    column. It can only rename it. To change more, create a new table and copy the rows in the \
    SQL editor.";
const SQLITE_FOREIGN_KEY: &str = "SQLite cannot add or remove a foreign key on an existing \
    table. Create a new table with the foreign key and copy the rows in the SQL editor.";
const SQLITE_CONSTRAINT_INDEX: &str = "SQLite cannot drop an index that belongs to a PRIMARY KEY \
    or UNIQUE constraint. Create a new table without it and copy the rows in the SQL editor.";

/// Builds the statements for a change. `definition` is the current MySQL definition of the
/// column being altered, as printed by SHOW CREATE TABLE and without the column name.
pub(crate) fn plan(
    driver: &DriverType,
    change: &SchemaChange,
    definition: Option<&ColumnDefinition>,
) -> Result<Vec<String>, String> {
    let quote = |name: &str| quote_ident(driver, name);
    let one = |sql: String| Ok(vec![sql]);
    match change {
        SchemaChange::CreateTable { table, columns } => {
            required(&table.name, "Table name")?;
            one(create_table(driver, table, columns)?)
        }
        SchemaChange::RenameTable { table, new_name } => {
            let new_name = required(new_name, "Table name")?;
            let target = quote_table(driver, table);
            one(match driver {
                DriverType::MySQL => {
                    let renamed = TableRef::new(&table.schema, new_name);
                    format!("RENAME TABLE {target} TO {}", quote_table(driver, &renamed))
                }
                _ => format!("ALTER TABLE {target} RENAME TO {}", quote(new_name)),
            })
        }
        SchemaChange::TruncateTable { table } => {
            let target = quote_table(driver, table);
            one(match driver {
                DriverType::SQLite => format!("DELETE FROM {target}"),
                _ => format!("TRUNCATE TABLE {target}"),
            })
        }
        SchemaChange::DropTable { table, cascade } => {
            let cascade = if *cascade && *driver == DriverType::PostgreSQL {
                " CASCADE"
            } else {
                ""
            };
            one(format!(
                "DROP TABLE {}{cascade}",
                quote_table(driver, table)
            ))
        }
        SchemaChange::AddColumn { table, column } => {
            let target = quote_table(driver, table);
            if column.primary_key && *driver == DriverType::SQLite {
                return Err("SQLite cannot add a primary key column to a table".to_string());
            }
            let mut sql = format!(
                "ALTER TABLE {target} ADD COLUMN {}",
                column_sql(driver, column, false)?
            );
            if column.primary_key {
                sql.push_str(" PRIMARY KEY");
            }
            one(sql)
        }
        SchemaChange::AlterColumn {
            table,
            column,
            edit,
        } => {
            if *edit == ColumnEdit::default() {
                return Err("Nothing was changed".to_string());
            }
            let target = quote_table(driver, table);
            match driver {
                DriverType::PostgreSQL => alter_postgres_column(&target, column, edit),
                DriverType::MySQL => {
                    let definition = definition
                        .ok_or("The definition of the column could not be read".to_string())?
                        .edited(edit)?;
                    let new_name = edit.new_name.as_deref().unwrap_or(column);
                    let new_name = quote(required(new_name, "Column name")?);
                    one(format!(
                        "ALTER TABLE {target} CHANGE COLUMN {} {new_name} {definition}",
                        quote(column)
                    ))
                }
                DriverType::SQLite => match &edit.new_name {
                    Some(new_name) if edit.only_renames() => one(format!(
                        "ALTER TABLE {target} RENAME COLUMN {} TO {}",
                        quote(column),
                        quote(required(new_name, "Column name")?)
                    )),
                    _ => Err(SQLITE_ALTER.to_string()),
                },
            }
        }
        SchemaChange::DropColumn { table, column } => one(format!(
            "ALTER TABLE {} DROP COLUMN {}",
            quote_table(driver, table),
            quote(column)
        )),
        SchemaChange::CreateIndex {
            table,
            name,
            columns,
            unique,
        } => {
            let unique = if *unique { "UNIQUE " } else { "" };
            one(format!(
                "CREATE {unique}INDEX {} ON {} ({})",
                quote(required(name, "Index name")?),
                quote_table(driver, table),
                column_list(driver, columns)?
            ))
        }
        SchemaChange::DropIndex {
            table,
            name,
            primary,
            constraint,
        } => {
            let target = quote_table(driver, table);
            match driver {
                DriverType::PostgreSQL if *constraint => one(format!(
                    "ALTER TABLE {target} DROP CONSTRAINT {}",
                    quote(name)
                )),
                DriverType::PostgreSQL => {
                    let index = TableRef::new(&table.schema, name);
                    one(format!("DROP INDEX {}", quote_table(driver, &index)))
                }
                DriverType::MySQL if *primary => {
                    one(format!("ALTER TABLE {target} DROP PRIMARY KEY"))
                }
                DriverType::MySQL => one(format!("DROP INDEX {} ON {target}", quote(name))),
                DriverType::SQLite if *constraint => Err(SQLITE_CONSTRAINT_INDEX.to_string()),
                DriverType::SQLite => one(format!("DROP INDEX {}", quote(name))),
            }
        }
        SchemaChange::AddForeignKey {
            table,
            name,
            columns,
            referenced_table,
            referenced_columns,
            on_delete,
            on_update,
        } => {
            if *driver == DriverType::SQLite {
                return Err(SQLITE_FOREIGN_KEY.to_string());
            }
            required(&referenced_table.name, "Referenced table")?;
            if columns.len() != referenced_columns.len() {
                return Err("Every column needs a referenced column".to_string());
            }
            let constraint = if name.trim().is_empty() {
                String::new()
            } else {
                format!("CONSTRAINT {} ", quote(name))
            };
            one(format!(
                "ALTER TABLE {} ADD {constraint}FOREIGN KEY ({}) REFERENCES {} ({}){}{}",
                quote_table(driver, table),
                column_list(driver, columns)?,
                quote_table(driver, referenced_table),
                column_list(driver, referenced_columns)?,
                referential_action("DELETE", on_delete)?,
                referential_action("UPDATE", on_update)?
            ))
        }
        SchemaChange::DropForeignKey { table, name } => {
            let kind = match driver {
                DriverType::PostgreSQL => "CONSTRAINT",
                DriverType::MySQL => "FOREIGN KEY",
                DriverType::SQLite => return Err(SQLITE_FOREIGN_KEY.to_string()),
            };
            one(format!(
                "ALTER TABLE {} DROP {kind} {}",
                quote_table(driver, table),
                quote(name)
            ))
        }
    }
}

/// A MySQL column definition split into its type and attributes.
///
/// MySQL can only change a column by restating all of it, and anything left out is lost.
/// Editing the text the server printed keeps comments, collations, ON UPDATE and the rest.
#[derive(Debug, Clone, PartialEq, Eq)]
pub(crate) struct ColumnDefinition {
    data_type: String,
    attributes: Vec<String>,
}

/// Splits at spaces outside of quotes and parentheses.
fn words(sql: &str) -> Vec<String> {
    let mut words = Vec::new();
    let mut word = String::new();
    let mut quote = None;
    let mut depth = 0u32;
    let mut chars = sql.chars();
    while let Some(c) = chars.next() {
        match quote {
            Some(open) => {
                word.push(c);
                if c == '\\' && open != '`' {
                    word.extend(chars.next());
                } else if c == open {
                    quote = None;
                }
                continue;
            }
            None if matches!(c, '\'' | '"' | '`') => quote = Some(c),
            None if c == '(' => depth += 1,
            None if c == ')' => depth = depth.saturating_sub(1),
            None if c.is_whitespace() && depth == 0 => {
                if !word.is_empty() {
                    words.push(std::mem::take(&mut word));
                }
                continue;
            }
            None => {}
        }
        word.push(c);
    }
    if !word.is_empty() {
        words.push(word);
    }
    words
}

fn is_text_type(data_type: &str) -> bool {
    let data_type = data_type.trim().to_ascii_lowercase();
    [
        "char",
        "varchar",
        "tinytext",
        "text",
        "mediumtext",
        "longtext",
        "enum",
        "set",
    ]
    .contains(&data_type.split(['(', ' ']).next().unwrap_or_default())
}

impl ColumnDefinition {
    /// Finds a column in the output of SHOW CREATE TABLE, which puts each on its own line.
    pub(crate) fn find(create_table: &str, column: &str, data_type: &str) -> Option<Self> {
        let name = MySqlDriver::quote_ident(column);
        let line = create_table.lines().skip(1).find_map(|line| {
            line.trim_start()
                .strip_prefix(name.as_str())?
                .strip_prefix(' ')
        })?;
        let line = line.strip_suffix(',').unwrap_or(line);
        let rest = line.strip_prefix(data_type)?;
        if !rest.is_empty() && !rest.starts_with(' ') {
            return None;
        }
        Some(Self {
            data_type: data_type.to_string(),
            attributes: words(rest),
        })
    }

    fn position(&self, word: &str) -> Option<usize> {
        self.attributes
            .iter()
            .position(|a| a.eq_ignore_ascii_case(word))
    }

    pub(crate) fn default_value(&self) -> Option<&str> {
        let value = self.attributes.get(self.position("DEFAULT")? + 1)?;
        (!value.eq_ignore_ascii_case("NULL")).then_some(value)
    }

    fn remove_default(&mut self) {
        if let Some(index) = self.position("DEFAULT") {
            let end = (index + 2).min(self.attributes.len());
            self.attributes.drain(index..end);
        }
    }

    fn edited(&self, edit: &ColumnEdit) -> Result<String, String> {
        let driver = &DriverType::MySQL;
        let mut new = self.clone();
        if let Some(data_type) = &edit.data_type {
            let data_type = fragment(driver, data_type, "The column type")?;
            new.data_type = required(data_type, "The column type")?.to_string();
            if !is_text_type(data_type) {
                if let Some(index) = new.position("CHARACTER") {
                    new.attributes
                        .drain(index..(index + 3).min(new.attributes.len()));
                }
                if let Some(index) = new.position("COLLATE") {
                    new.attributes
                        .drain(index..(index + 2).min(new.attributes.len()));
                }
            }
        }
        if edit.drop_default || edit.set_default.is_some() {
            new.remove_default();
        }
        if let Some(nullable) = edit.nullable {
            // DEFAULT NULL would contradict NOT NULL, and it is implied otherwise.
            if new.position("DEFAULT").is_some() && new.default_value().is_none() {
                new.remove_default();
            }
            if let Some(index) = new.position("NULL") {
                let start = match index.checked_sub(1) {
                    Some(not) if new.attributes[not].eq_ignore_ascii_case("NOT") => not,
                    _ => index,
                };
                new.attributes.drain(start..=index);
            }
            let words: &[&str] = if nullable {
                &["NULL"]
            } else {
                &["NOT", "NULL"]
            };
            new.attributes.extend(words.iter().map(|w| w.to_string()));
        }
        if let Some(default) = &edit.set_default {
            let default = required(fragment(driver, default, "The default")?, "The default")?;
            new.attributes.push(format!("DEFAULT {default}"));
        }
        let mut sql = new.data_type;
        for attribute in &new.attributes {
            sql.push(' ');
            sql.push_str(attribute);
        }
        Ok(sql)
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use serde_json::json;

    fn sql(driver: DriverType, change: serde_json::Value) -> Result<Vec<String>, String> {
        plan(
            &driver,
            &serde_json::from_value(change).expect("change"),
            None,
        )
    }

    fn edited(definition: &str, data_type: &str, edit: serde_json::Value) -> String {
        let table = format!("CREATE TABLE `t` (\n  `a` {definition},\n  PRIMARY KEY (`a`)\n)");
        let definition = ColumnDefinition::find(&table, "a", data_type).expect("definition");
        definition
            .edited(&serde_json::from_value(edit).expect("edit"))
            .expect("edited")
    }

    #[test]
    fn schema_and_table_are_quoted_separately_test() {
        let table = TableRef::new("a.b", "c\"d");
        assert_eq!(
            quote_table(&DriverType::PostgreSQL, &table),
            "\"a.b\".\"c\"\"d\""
        );
        assert_eq!(
            quote_table(&DriverType::PostgreSQL, &"t".into()),
            "\"public\".\"t\""
        );
        assert_eq!(quote_table(&DriverType::MySQL, &"t".into()), "`t`");
        assert_eq!(quote_table(&DriverType::SQLite, &table), "\"c\"\"d\"");
    }

    #[test]
    fn create_table_follows_the_engine_test() {
        let change = json!({"action": "create_table", "table": {"schema": "s", "name": "t"},
        "columns": [
            {"name": "id", "data_type": "INTEGER", "nullable": false, "primary_key": true,
             "auto_increment": true},
            {"name": "name", "data_type": "text", "nullable": false, "default_value": "'x;y'"},
        ]});
        assert_eq!(
            sql(DriverType::PostgreSQL, change.clone()).expect("sql"),
            [
                "CREATE TABLE \"s\".\"t\" (\n    \"id\" INTEGER GENERATED BY DEFAULT AS IDENTITY \
              NOT NULL,\n    \"name\" text NOT NULL DEFAULT 'x;y',\n    PRIMARY KEY (\"id\")\n)"
            ]
        );
        assert_eq!(
            sql(DriverType::SQLite, change).expect("sql"),
            [
                "CREATE TABLE \"t\" (\n    \"id\" INTEGER PRIMARY KEY AUTOINCREMENT,\n    \
              \"name\" text NOT NULL DEFAULT 'x;y'\n)"
            ]
        );
    }

    #[test]
    fn extra_statements_are_rejected_test() {
        for data_type in ["int; DROP TABLE x", "int;"] {
            let change = json!({"action": "add_column", "table": {"name": "t"},
                "column": {"name": "a", "data_type": data_type}});
            assert!(sql(DriverType::SQLite, change).is_err());
        }
    }

    #[test]
    fn sqlite_explains_unsupported_changes_test() {
        let alter = json!({"action": "alter_column", "table": {"name": "t"}, "column": "a",
            "new_name": "b", "nullable": false});
        assert_eq!(
            sql(DriverType::SQLite, alter),
            Err(SQLITE_ALTER.to_string())
        );
        let rename = json!({"action": "alter_column", "table": {"name": "t"}, "column": "a",
            "new_name": "b"});
        assert_eq!(
            sql(DriverType::SQLite, rename).expect("sql"),
            ["ALTER TABLE \"t\" RENAME COLUMN \"a\" TO \"b\""]
        );
        let key = json!({"action": "drop_foreign_key", "table": {"name": "t"}, "name": "k"});
        assert!(sql(DriverType::SQLite, key).is_err());
    }

    #[test]
    fn mysql_column_edits_keep_other_attributes_test() {
        let text = "varchar(20) COLLATE utf8mb4_bin NOT NULL DEFAULT 'a b' COMMENT 'it''s, \\'x'";
        assert_eq!(
            edited(text, "varchar(20)", json!({"data_type": "varchar(50)"})),
            text.replace("20", "50")
        );
        assert_eq!(
            edited(
                text,
                "varchar(20)",
                json!({"nullable": true, "drop_default": true})
            ),
            "varchar(20) COLLATE utf8mb4_bin COMMENT 'it''s, \\'x' NULL"
        );
        assert_eq!(
            edited(
                text,
                "varchar(20)",
                json!({"data_type": "int", "set_default": "0"})
            ),
            "int NOT NULL COMMENT 'it''s, \\'x' DEFAULT 0"
        );
        let time = "timestamp NULL DEFAULT NULL ON UPDATE CURRENT_TIMESTAMP";
        assert_eq!(
            edited(time, "timestamp", json!({"nullable": false})),
            "timestamp ON UPDATE CURRENT_TIMESTAMP NOT NULL"
        );
    }

    #[test]
    fn mysql_default_is_read_as_sql_test() {
        let find = |line: &str, data_type: &str| {
            let table = format!("CREATE TABLE `t` (\n  `a` {line}\n)");
            ColumnDefinition::find(&table, "a", data_type)
                .and_then(|d| d.default_value().map(str::to_string))
        };
        assert_eq!(find("int DEFAULT NULL", "int"), None);
        assert_eq!(
            find("int NOT NULL DEFAULT '5',", "int").as_deref(),
            Some("'5'")
        );
        assert_eq!(
            find("json DEFAULT (json_array(1, 2))", "json").as_deref(),
            Some("(json_array(1, 2))")
        );
    }
}
