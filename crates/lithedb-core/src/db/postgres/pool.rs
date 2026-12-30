use super::*;

use sqlx::Executor;

use crate::config::connection::SslMode;

pub(super) const READ_ONLY_SESSION: &str = "SET SESSION CHARACTERISTICS AS TRANSACTION READ ONLY";

impl PostgresDriver {
    pub(super) fn connect_options(config: &ConnectionConfig) -> Result<PgConnectOptions, String> {
        config.check()?;
        let options = &config.options;
        let mut opts = PgConnectOptions::new()
            .host(&config.host)
            .port(config.port)
            .username(&config.username)
            .ssl_mode(match config.ssl_mode() {
                SslMode::Disable => PgSslMode::Disable,
                SslMode::Require => PgSslMode::Require,
                SslMode::VerifyCa => PgSslMode::VerifyCa,
                SslMode::VerifyFull => PgSslMode::VerifyFull,
            });
        if !options.ssl_ca_file.is_empty() {
            opts = opts.ssl_root_cert(&options.ssl_ca_file);
        }
        if !options.ssl_certificate_file.is_empty() {
            opts = opts
                .ssl_client_cert(&options.ssl_certificate_file)
                .ssl_client_key(&options.ssl_key_file);
        }
        if !config.password.is_empty() {
            opts = opts.password(&config.password);
        }
        if !config.database.is_empty() {
            opts = opts.database(&config.database);
        } else {
            opts = opts.database("postgres");
        }
        Ok(opts)
    }

    pub(super) fn pool_options(config: &ConnectionConfig) -> PgPoolOptions {
        let read_only = config.options.read_only;
        PgPoolOptions::new().after_connect(move |conn, _| {
            Box::pin(async move {
                if read_only {
                    conn.execute(READ_ONLY_SESSION).await?;
                }
                Ok(())
            })
        })
    }

    pub(crate) fn quote_ident(ident: &str) -> String {
        format!("\"{}\"", ident.replace('"', "\"\""))
    }

    pub(super) async fn get_pool(&self) -> Result<PgPool, String> {
        let guard = self.pool.lock().await;
        guard.clone().ok_or_else(|| "not connected".to_string())
    }

    pub(super) async fn pool_for_database(&self, database: &str) -> Result<PgPool, String> {
        let cfg = self
            .config
            .lock()
            .await
            .clone()
            .ok_or_else(|| "not connected".to_string())?;
        let mut opts = Self::connect_options(&cfg)?;
        if !database.is_empty() {
            opts = opts.database(database);
        }
        Self::pool_options(&cfg)
            .max_connections(1)
            .connect_with(opts)
            .await
            .map_err(|e| e.to_string())
    }
}
