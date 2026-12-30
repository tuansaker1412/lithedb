use lithedb_core::db::driver::QueryResult;
use lithedb_core::db::rows::TableQuery;

use crate::payloads::QueryResultPayload;
use crate::support::with_connected_state;

pub fn execute_query(
    connection_id: &str,
    database: &str,
    sql: &str,
) -> Result<QueryResult, String> {
    with_connected_state(connection_id, |state, _| async move {
        if !database.is_empty() {
            state.use_database(database).await?;
        }
        state.execute_query(sql).await
    })
}

pub fn fetch_table(
    connection_id: &str,
    database: &str,
    table: &str,
    page: u64,
    page_size: u64,
    order_by: Option<(String, bool)>,
) -> Result<QueryResult, String> {
    with_connected_state(connection_id, |state, _| async move {
        if !database.is_empty() {
            state.use_database(database).await?;
        }
        let mut query = TableQuery::default();
        if let Some((column, ascending)) = order_by {
            query.sort_column = column;
            query.descending = !ascending;
        }
        state
            .driver()?
            .fetch_table_data(&table.into(), &query, page * page_size, page_size)
            .await
    })
}

pub fn query_payload(result: QueryResult) -> QueryResultPayload {
    QueryResultPayload {
        columns: result.columns,
        rows: result.rows,
        rows_affected: result.rows_affected,
        execution_time_ms: result.execution_time_ms,
        truncated: result.truncated,
    }
}
