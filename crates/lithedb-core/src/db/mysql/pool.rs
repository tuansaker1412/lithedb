use super::*;

use sqlx::Executor;

use crate::config::connection::SslMode;

pub(super) const READ_ONLY_SESSION: &str = "SET SESSION TRANSACTION READ ONLY";

impl MySqlDriver {
    pub(super) fn connect_options(
        config: &ConnectionConfig,
    ) -> Result<MySqlConnectOptions, String> {
        config.check()?;
        let options = &config.options;
        let mut opts = MySqlConnectOptions::new()
            .host(&config.host)
            .port(config.port)
            .username(&config.username)
            .ssl_mode(match config.ssl_mode() {
                SslMode::Disable => MySqlSslMode::Disabled,
                SslMode::Require => MySqlSslMode::Required,
                SslMode::VerifyCa => MySqlSslMode::VerifyCa,
                SslMode::VerifyFull => MySqlSslMode::VerifyIdentity,
            });
        if !options.ssl_ca_file.is_empty() {
            opts = opts.ssl_ca(&options.ssl_ca_file);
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
        }
        Ok(opts)
    }

    pub(super) fn pool_options(config: &ConnectionConfig) -> MySqlPoolOptions {
        let read_only = config.options.read_only;
        MySqlPoolOptions::new().after_connect(move |conn, _| {
            Box::pin(async move {
                if read_only {
                    conn.execute(READ_ONLY_SESSION).await?;
                }
                Ok(())
            })
        })
    }

    pub(crate) fn quote_ident(ident: &str) -> String {
        format!("`{}`", ident.replace('`', "``"))
    }

    pub(super) async fn get_pool(&self) -> Result<MySqlPool, String> {
        let guard = self.pool.lock().await;
        guard.clone().ok_or_else(|| "not connected".to_string())
    }
}
