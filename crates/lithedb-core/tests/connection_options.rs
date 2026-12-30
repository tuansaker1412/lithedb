//! SSL modes and read-only connections. Apart from SQLite, the tests need the servers of
//! `lithedb-docs/tools/test-servers/up.sh`.

mod common;

use common::{connect, run, scalar, server_config};
use lithedb_core::config::connection::{ConnectionConfig, DriverType, SslMode};
use lithedb_core::db::registry::DriverRegistry;

fn config(driver: DriverType) -> ConnectionConfig {
    match driver {
        DriverType::MySQL => server_config(driver, "TEST_MYSQL", 3306),
        _ => server_config(driver, "TEST_PG", 5432),
    }
}

fn tls_file(name: &str) -> String {
    format!(
        "{}/{name}",
        std::env::var("TEST_TLS_DIR").expect("TEST_TLS_DIR")
    )
}

async fn test(config: &ConnectionConfig) -> Result<(), String> {
    DriverRegistry::create(&config.driver)
        .test_connection(config)
        .await
}

async fn ssl_modes(driver: DriverType) {
    let mut config = config(driver);
    config.options.ssl_mode = Some(SslMode::Require);
    assert_eq!(test(&config).await, Ok(()));

    // The authority is not known to the system.
    config.options.ssl_mode = Some(SslMode::VerifyCa);
    assert!(test(&config).await.is_err());
    config.options.ssl_ca_file = tls_file("other-ca.crt");
    assert!(test(&config).await.is_err());
    config.options.ssl_ca_file = tls_file("ca.crt");
    assert_eq!(test(&config).await, Ok(()));

    config.options.ssl_mode = Some(SslMode::VerifyFull);
    config.host = "127.0.0.1".to_string();
    assert!(test(&config).await.is_err());
    config.host = "localhost".to_string();
    assert_eq!(test(&config).await, Ok(()));
}

#[tokio::test]
#[ignore]
async fn postgres_ssl_test() {
    ssl_modes(DriverType::PostgreSQL).await;
    let mut config = config(DriverType::PostgreSQL);
    config.username = "certuser".to_string();
    config.options.ssl_mode = Some(SslMode::Require);
    assert!(test(&config).await.is_err());
    config.options.ssl_certificate_file = tls_file("client.crt");
    config.options.ssl_key_file = tls_file("client-pkcs1.key");
    let error = test(&config).await.expect_err("wrong key format");
    assert!(error.contains("openssl pkcs8"), "{error}");
    config.options.ssl_key_file = tls_file("client.key");
    assert_eq!(test(&config).await, Ok(()));
}

#[tokio::test]
#[ignore]
async fn mysql_ssl_test() {
    ssl_modes(DriverType::MySQL).await;
}

/// Tries `writes` on a read-only connection; none of them may work.
async fn refuses_writes(config: ConnectionConfig, writes: &[&str]) {
    let mut open = config.clone();
    open.options.read_only = false;
    let owner = connect(&open).await;
    let mut session = owner.open_session("").await.expect("session");
    let owner = session.as_mut();
    run(owner, "DROP TABLE IF EXISTS lithe_ro")
        .await
        .expect("drop");
    run(owner, "CREATE TABLE lithe_ro (id INT)")
        .await
        .expect("create");
    run(owner, "INSERT INTO lithe_ro VALUES (1)")
        .await
        .expect("insert");

    let driver = connect(&config).await;
    let mut session = driver.open_session("").await.expect("session");
    let s = session.as_mut();
    assert_eq!(scalar(s, "SELECT count(*) FROM lithe_ro").await, "1");
    for sql in writes {
        assert!(run(s, sql).await.is_err(), "{sql}");
        assert!(driver.execute_query(sql).await.is_err(), "pool: {sql}");
    }
    s.set_autocommit(false).await.expect("manual");
    for sql in writes {
        assert!(run(s, sql).await.is_err(), "manual: {sql}");
        let _ = run(s, "ROLLBACK").await;
    }
    assert_eq!(scalar(owner, "SELECT count(*) FROM lithe_ro").await, "1");
}

const WRITES: &[&str] = &[
    "INSERT INTO lithe_ro VALUES (2)",
    "UPDATE lithe_ro SET id = 3",
    "DELETE FROM lithe_ro",
    "DROP TABLE lithe_ro",
    "ALTER TABLE lithe_ro ADD COLUMN x INT",
    "CREATE TABLE lithe_ro_new (id INT)",
];

#[tokio::test]
#[ignore]
async fn postgres_read_only_test() {
    let mut config = config(DriverType::PostgreSQL);
    config.options.read_only = true;
    refuses_writes(config, &[WRITES, &["TRUNCATE lithe_ro"]].concat()).await;
}

#[tokio::test]
#[ignore]
async fn mysql_read_only_test() {
    let mut config = config(DriverType::MySQL);
    config.options.read_only = true;
    let more = [
        "TRUNCATE TABLE lithe_ro",
        "RENAME TABLE lithe_ro TO lithe_x",
    ];
    refuses_writes(config, &[WRITES, &more].concat()).await;
}

#[tokio::test]
async fn sqlite_read_only_test() {
    let path = std::env::temp_dir().join(format!("lithedb-ro-{}.db", std::process::id()));
    std::fs::File::create(&path).expect("file");
    let mut config = ConnectionConfig {
        id: "ro".to_string(),
        name: "ro".to_string(),
        driver: DriverType::SQLite,
        host: String::new(),
        port: 0,
        username: String::new(),
        password: String::new(),
        database: path.to_string_lossy().into_owned(),
        ssl: false,
        options: Default::default(),
    };
    config.options.read_only = true;
    refuses_writes(config, WRITES).await;
    let _ = std::fs::remove_file(path);
}
