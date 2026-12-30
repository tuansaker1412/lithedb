mod cli;
mod commands;
mod daemon;
mod payloads;
mod pool;
mod sessions;
mod support;
mod tunnel;

use std::env;
use std::process::ExitCode;

use cli::{parse_command, Command};
use support::print_json;

fn main() -> ExitCode {
    if let Some(code) = lithedb_core::ssh::run_helper() {
        return code;
    }
    let args: Vec<String> = env::args().collect();

    if args.iter().any(|a| a == "--daemon") {
        match daemon::run_daemon() {
            Ok(()) => ExitCode::SUCCESS,
            Err(err) => {
                eprintln!("{err}");
                ExitCode::FAILURE
            }
        }
    } else {
        match run_legacy(args) {
            Ok(()) => ExitCode::SUCCESS,
            Err(err) => {
                eprintln!("{err}");
                ExitCode::FAILURE
            }
        }
    }
}

fn run_legacy(args: Vec<String>) -> Result<(), String> {
    match parse_command(&args)? {
        Command::ListConnections => print_json(&commands::connections::list_connections()?),
        Command::TestConnection { payload } => {
            print_json(&commands::connections::test_connection(payload)?)
        }
        Command::SaveConnection { payload } => {
            print_json(&commands::connections::save_connection(payload)?)
        }
        Command::DeleteConnection { connection_id } => {
            print_json(&commands::connections::delete_connection(connection_id)?)
        }
        Command::ListSchema { connection_id } => {
            print_json(&commands::schema::list_schema(connection_id)?)
        }
        Command::ExecuteQuery {
            connection_id,
            database,
            sql,
        } => print_json(&commands::query::query_payload(
            commands::query::execute_query(connection_id, database, sql)?,
        )),
        Command::FetchTable {
            connection_id,
            database,
            table,
            page,
            page_size,
            order_by,
        } => print_json(&commands::query::query_payload(
            commands::query::fetch_table(
                connection_id,
                database,
                table,
                page,
                page_size,
                order_by,
            )?,
        )),
        Command::TableStructure {
            connection_id,
            database,
            table,
        } => print_json(&commands::schema::table_structure(
            connection_id,
            database,
            table,
        )?),
        Command::InsertRow {
            connection_id,
            database,
            table,
            values_json,
        } => print_json(&commands::crud::insert_row(
            connection_id,
            database,
            table,
            values_json,
        )?),
        Command::UpdateRow {
            connection_id,
            database,
            table,
            changes_json,
            keys_json,
        } => print_json(&commands::crud::update_row(
            connection_id,
            database,
            table,
            changes_json,
            keys_json,
        )?),
        Command::DeleteRow {
            connection_id,
            database,
            table,
            keys_json,
        } => print_json(&commands::crud::delete_row(
            connection_id,
            database,
            table,
            keys_json,
        )?),
        Command::DropDatabase {
            connection_id,
            database_name,
        } => print_json(&commands::database::drop_database(
            connection_id,
            database_name,
        )?),
        Command::CreateDatabase {
            connection_id,
            database_name,
        } => print_json(&commands::database::create_database(
            connection_id,
            database_name,
        )?),
    }
}
