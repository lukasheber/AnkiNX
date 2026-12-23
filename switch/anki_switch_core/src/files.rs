//! Small files (settings, the login) replaced whole. The console can lose
//! power or close the app at any moment, and a file truncated then written
//! again would be left empty: the new text goes to a file beside it, which
//! then takes its place.

use std::io::Write;
use std::path::Path;
use std::path::PathBuf;

use serde::de::DeserializeOwned;

fn beside(path: &Path) -> PathBuf {
    let mut name = path.file_name().unwrap_or_default().to_os_string();
    name.push(".new");
    path.with_file_name(name)
}

pub fn write(path: &Path, data: &[u8]) -> std::io::Result<()> {
    let new = beside(path);
    let mut file = std::fs::File::create(&new)?;
    let written = file.write_all(data).and_then(|()| file.sync_all());
    drop(file);
    if let Err(e) = written {
        let _ = std::fs::remove_file(&new); // (a full card)
        return Err(e);
    }
    std::fs::rename(&new, path)
}

/// The file's contents. On Horizon a rename doesn't replace: the old file goes
/// first (shim/horizon_fixes.h), and if that was as far as it got, the new
/// one is there, complete.
pub fn read_json<T: DeserializeOwned>(path: &Path) -> Option<T> {
    let read = |path: &Path| serde_json::from_slice(&std::fs::read(path).ok()?).ok();
    read(path).or_else(|| read(&beside(path)))
}

pub fn remove(path: &Path) -> std::io::Result<()> {
    for file in [beside(path), path.to_path_buf()] {
        match std::fs::remove_file(&file) {
            Err(e) if e.kind() != std::io::ErrorKind::NotFound => return Err(e),
            _ => {}
        }
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;
    use serde_json::json;
    use serde_json::Value;

    #[test]
    fn a_file_survives_a_cut_write() {
        let dir = tempfile::tempdir().unwrap();
        let path = dir.path().join("sync.json");
        assert_eq!(read_json::<Value>(&path), None);
        write(&path, b"{\"a\": 1}").unwrap();
        write(&path, b"{\"a\": 2}").unwrap();
        assert_eq!(std::fs::read_dir(dir.path()).unwrap().count(), 1, "nothing is left beside it");
        // Cut while writing the new one: the old one counts.
        std::fs::write(dir.path().join("sync.json.new"), "{\"a\"").unwrap();
        assert_eq!(read_json::<Value>(&path), Some(json!({ "a": 2 })));
        // Cut between the old one's removal and the new one's rename.
        std::fs::remove_file(&path).unwrap();
        std::fs::write(dir.path().join("sync.json.new"), "{\"a\": 3}").unwrap();
        assert_eq!(read_json::<Value>(&path), Some(json!({ "a": 3 })));
        // Removed, it doesn't come back from there.
        remove(&path).unwrap();
        assert_eq!(read_json::<Value>(&path), None);
        remove(&path).unwrap();
    }
}
