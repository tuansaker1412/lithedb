use std::fs::{self, File, OpenOptions};
use std::io::{self, Write};
use std::path::Path;

/// Files with the user's SQL and connections must not be readable by other accounts.
fn options() -> OpenOptions {
    #[allow(unused_mut)]
    let mut options = OpenOptions::new();
    #[cfg(unix)]
    {
        use std::os::unix::fs::OpenOptionsExt;
        options.mode(0o600);
    }
    options
}

pub fn open_append(path: &Path) -> io::Result<File> {
    options().create(true).append(true).open(path)
}

/// Replaces the file in one step, so a crash never leaves it half written.
pub fn replace(path: &Path, content: &[u8]) -> io::Result<()> {
    let temporary = path.with_extension("tmp");
    let _ = fs::remove_file(&temporary);
    let mut file = options().create_new(true).write(true).open(&temporary)?;
    file.write_all(content)?;
    file.sync_all()?;
    fs::rename(&temporary, path)
}
