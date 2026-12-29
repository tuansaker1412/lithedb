use serde::{Deserialize, Serialize};

/// A table or view. The parts are kept apart so each one is quoted on its own.
///
/// `schema` is a PostgreSQL schema or a MySQL database. When it is empty, PostgreSQL uses
/// `public` and MySQL uses the database of the connection. SQLite ignores it.
#[derive(Debug, Clone, Default, PartialEq, Eq, Serialize, Deserialize)]
pub struct TableRef {
    #[serde(default)]
    pub schema: String,
    pub name: String,
}

impl TableRef {
    pub fn new(schema: &str, name: &str) -> Self {
        Self {
            schema: schema.to_string(),
            name: name.to_string(),
        }
    }
}

impl From<&str> for TableRef {
    fn from(name: &str) -> Self {
        Self::new("", name)
    }
}

#[derive(Debug, Clone, PartialEq, Eq, Serialize)]
pub struct SchemaInfo {
    pub name: String,
    pub system: bool,
}

/// One branch of the schema tree.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "snake_case")]
pub enum ObjectGroup {
    Tables,
    Views,
    Routines,
    Triggers,
    Sequences,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "snake_case")]
pub enum ObjectKind {
    Table,
    ForeignTable,
    View,
    MaterializedView,
    Function,
    Procedure,
    Trigger,
    Sequence,
}

#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
pub struct DbObject {
    #[serde(default)]
    pub schema: String,
    pub name: String,
    pub kind: ObjectKind,
    /// Argument types of a PostgreSQL routine, or the table of a trigger. PostgreSQL needs
    /// it to tell apart objects that share a name.
    #[serde(default)]
    pub detail: String,
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct CompletionColumn {
    pub schema: String,
    pub table: String,
    pub column: String,
    /// The table can be used without naming its schema.
    pub visible: bool,
}
