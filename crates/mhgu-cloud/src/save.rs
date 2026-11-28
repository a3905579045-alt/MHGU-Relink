//! Local `system` save validation and atomic replacement.

use std::fs::{self, File, OpenOptions};
use std::io::Write;
use std::path::{Path, PathBuf};

use crate::{Error, Result, MARKER, SAVE_SIZE};

/// Check the two invariants the PC port relies on: exact size and the MHGU
/// marker at `+0x14`.
pub fn validate(bytes: &[u8]) -> Result<()> {
    if bytes.len() != SAVE_SIZE {
        return Err(Error(format!(
            "MHGU system 大小不符：应为 {SAVE_SIZE} 字节，实际为 {} 字节。",
            bytes.len()
        )));
    }
    if bytes[0x14..0x18] != MARKER {
        return Err(Error("MHGU 存档标识无效。".into()));
    }
    Ok(())
}

/// Read and validate the game's live `system` file without trusting its length.
pub fn read(path: &Path) -> Result<Vec<u8>> {
    let meta = fs::metadata(path).map_err(|e| Error(format!("无法读取本地存档：{e}")))?;
    if !meta.is_file() {
        return Err(Error("本地存档路径不是文件。".into()));
    }
    if meta.len() != SAVE_SIZE as u64 {
        return Err(Error(format!(
            "MHGU system 大小不符：应为 {SAVE_SIZE} 字节，实际为 {} 字节。",
            meta.len()
        )));
    }
    let data = fs::read(path).map_err(|e| Error(format!("无法读取本地存档：{e}")))?;
    validate(&data)?;
    Ok(data)
}

fn part_path(path: &Path) -> PathBuf {
    let mut os = path.as_os_str().to_os_string();
    os.push(".part");
    PathBuf::from(os)
}

/// Replace `path` atomically. The new bytes are written to `<path>.part`,
/// flushed to disk and then renamed over the old file. On any failure the
/// previous file is left untouched (the `.part` file is removed).
pub fn write_atomic(path: &Path, data: &[u8]) -> Result<()> {
    validate(data)?;
    if path.as_os_str().is_empty() {
        return Err(Error("本地存档路径无效。".into()));
    }
    let part = part_path(path);
    let outcome = write_part(&part, path, data);
    if outcome.is_err() {
        let _ = fs::remove_file(&part);
    }
    outcome
}

fn write_part(part: &Path, path: &Path, data: &[u8]) -> Result<()> {
    if part.exists() {
        fs::remove_file(part).map_err(|e| Error(format!("无法清理本地临时存档：{e}")))?;
    }
    let mut file = OpenOptions::new()
        .write(true)
        .create_new(true)
        .open(part)
        .map_err(|e| Error(format!("无法写入本地存档：{e}")))?;
    file.write_all(data)
        .map_err(|e| Error(format!("无法写入本地存档：{e}")))?;
    file.sync_all()
        .map_err(|e| Error(format!("无法写入本地存档：{e}")))?;
    drop(file);

    replace(part, path).map_err(|e| Error(format!("无法替换本地存档：{e}")))?;
    sync_parent(path);
    Ok(())
}

#[cfg(not(windows))]
fn replace(from: &Path, to: &Path) -> std::io::Result<()> {
    fs::rename(from, to)
}

#[cfg(windows)]
fn replace(from: &Path, to: &Path) -> std::io::Result<()> {
    use std::os::windows::ffi::OsStrExt;

    #[link(name = "kernel32")]
    extern "system" {
        fn MoveFileExW(existing: *const u16, new: *const u16, flags: u32) -> i32;
    }

    const MOVEFILE_REPLACE_EXISTING: u32 = 0x1;
    const MOVEFILE_WRITE_THROUGH: u32 = 0x8;

    let wide = |p: &Path| -> Vec<u16> {
        p.as_os_str()
            .encode_wide()
            .chain(std::iter::once(0))
            .collect()
    };
    let from: Vec<u16> = wide(from);
    let to: Vec<u16> = wide(to);
    let ok = unsafe {
        MoveFileExW(
            from.as_ptr(),
            to.as_ptr(),
            MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH,
        )
    };
    if ok == 0 {
        Err(std::io::Error::last_os_error())
    } else {
        Ok(())
    }
}

#[cfg(unix)]
fn sync_parent(path: &Path) {
    if let Some(parent) = path.parent() {
        if let Ok(dir) = File::open(parent) {
            let _ = dir.sync_all();
        }
    }
}

#[cfg(not(unix))]
fn sync_parent(_path: &Path) {}

#[cfg(test)]
mod tests {
    use super::*;
    use std::sync::atomic::{AtomicU64, Ordering};

    static COUNTER: AtomicU64 = AtomicU64::new(0);

    fn fake_save() -> Vec<u8> {
        let mut data = vec![0u8; SAVE_SIZE];
        data[0x14..0x18].copy_from_slice(&MARKER);
        data[SAVE_SIZE - 1] = 0x5a;
        data
    }

    fn temp_dir() -> PathBuf {
        let n = COUNTER.fetch_add(1, Ordering::SeqCst);
        let dir = std::env::temp_dir().join(format!(
            "mhgu-cloud-test-{}-{}-{n}",
            std::process::id(),
            std::time::SystemTime::now()
                .duration_since(std::time::UNIX_EPOCH)
                .unwrap()
                .as_nanos()
        ));
        fs::create_dir_all(&dir).unwrap();
        dir
    }

    #[test]
    fn rejects_bad_size() {
        assert!(validate(&[]).is_err());
        assert!(validate(&vec![0u8; SAVE_SIZE - 1]).is_err());
        assert!(validate(&vec![0u8; SAVE_SIZE + 1]).is_err());
    }

    #[test]
    fn rejects_bad_marker() {
        let mut data = fake_save();
        data[0x14] ^= 0xff;
        assert!(validate(&data).is_err());
    }

    #[test]
    fn accepts_valid_save() {
        assert!(validate(&fake_save()).is_ok());
    }

    #[test]
    fn atomic_write_replaces_file() {
        let dir = temp_dir();
        let path = dir.join("system");
        fs::write(&path, b"old").unwrap();
        let data = fake_save();
        write_atomic(&path, &data).unwrap();
        assert_eq!(fs::read(&path).unwrap(), data);
        assert!(!dir.join("system.part").exists());
        fs::remove_dir_all(&dir).unwrap();
    }

    #[test]
    fn failed_write_leaves_existing_save_untouched() {
        let dir = temp_dir();
        let path = dir.join("system");
        fs::write(&path, b"keep me").unwrap();
        let mut bad = fake_save();
        bad[0x14] = 0;
        assert!(write_atomic(&path, &bad).is_err());
        assert_eq!(fs::read(&path).unwrap(), b"keep me");
        assert!(!dir.join("system.part").exists());
        fs::remove_dir_all(&dir).unwrap();
    }
}
