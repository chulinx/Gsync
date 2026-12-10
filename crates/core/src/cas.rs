use std::io;
use std::path::PathBuf;

/// 内容寻址存储：`objects/ab/cdef…`，键形如 `blake3:<hex>`。
#[derive(Clone, Debug)]
pub struct Cas {
    root: PathBuf,
}

impl Cas {
    pub fn new(root: PathBuf) -> Self {
        Self { root }
    }

    fn path_for(&self, key: &str) -> io::Result<PathBuf> {
        let hex = key.strip_prefix("blake3:").unwrap_or(key);
        if hex.len() < 3 || !hex.bytes().all(|b| b.is_ascii_hexdigit()) {
            return Err(io::Error::new(io::ErrorKind::InvalidInput, "bad chunk key"));
        }
        Ok(self.root.join(&hex[0..2]).join(hex))
    }

    pub fn has(&self, key: &str) -> bool {
        self.path_for(key).map(|p| p.exists()).unwrap_or(false)
    }

    pub fn put(&self, data: &[u8]) -> io::Result<String> {
        let key = format!("blake3:{}", blake3::hash(data).to_hex());
        self.put_raw(&key, data)?;
        Ok(key)
    }

    pub fn put_raw(&self, key: &str, data: &[u8]) -> io::Result<()> {
        let path = self.path_for(key)?;
        if path.exists() {
            return Ok(());
        }
        if let Some(parent) = path.parent() {
            std::fs::create_dir_all(parent)?;
        }
        let tmp = path.with_extension("tmp");
        std::fs::write(&tmp, data)?;
        std::fs::rename(&tmp, &path)?;
        Ok(())
    }

    pub fn get(&self, key: &str) -> io::Result<Vec<u8>> {
        let path = self.path_for(key)?;
        let data = std::fs::read(&path)?;
        let want = format!("blake3:{}", blake3::hash(&data).to_hex());
        let given = if key.starts_with("blake3:") { key.to_string() } else { format!("blake3:{key}") };
        if want != given {
            return Err(io::Error::new(io::ErrorKind::InvalidData, "chunk hash mismatch"));
        }
        Ok(data)
    }
}
