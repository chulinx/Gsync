use crate::cas::Cas;
use anyhow::{bail, Context, Result};
use gsync_proto::{Entry, Manifest};
use std::io::Write;
use std::path::Path;

/// 扫描路径并生成条目（已按 `p` 的 UTF-8 字节序排序），分块写入 CAS。
pub fn build(path: &Path, cas: &Cas) -> Result<Vec<Entry>> {
    let meta = std::fs::symlink_metadata(path)
        .with_context(|| format!("读取 {} 失败", path.display()))?;
    if meta.file_type().is_symlink() {
        bail!("顶层路径是符号链接，v1 不支持: {}", path.display());
    }
    let mut entries = Vec::new();
    if meta.is_file() {
        let name = path
            .file_name()
            .map(|s| s.to_string_lossy().to_string())
            .unwrap_or_else(|| "data".to_string());
        entries.push(file_entry(&name, path, cas)?);
    } else if meta.is_dir() {
        walk(path, path, &mut entries, cas)?;
    } else {
        bail!("既不是普通文件也不是目录: {}", path.display());
    }
    entries.sort_by(|a, b| a.p.as_bytes().cmp(b.p.as_bytes()));
    Ok(entries)
}

fn walk(base: &Path, dir: &Path, out: &mut Vec<Entry>, cas: &Cas) -> Result<()> {
    for item in std::fs::read_dir(dir)? {
        let item = item?;
        let ft = item.file_type()?;
        let path = item.path();
        if ft.is_symlink() {
            eprintln!("跳过符号链接: {}", path.display());
            continue;
        }
        if ft.is_dir() {
            walk(base, &path, out, cas)?;
        } else if ft.is_file() {
            let rel = path
                .strip_prefix(base)?
                .to_string_lossy()
                .replace('\\', "/");
            out.push(file_entry(&rel, &path, cas)?);
        }
    }
    Ok(())
}

fn file_entry(rel: &str, path: &Path, cas: &Cas) -> Result<Entry> {
    let data = std::fs::read(path)?;
    let mut hashes = Vec::new();
    for chunk in crate::chunker::chunks(&data) {
        hashes.push(cas.put(chunk)?);
    }
    Ok(Entry { p: rel.to_string(), s: data.len() as u64, c: hashes })
}

/// 规范化 root：entry 顺序 + 字段拼接方式必须与协议一致。
pub fn root_of(entries: &[Entry]) -> Result<String> {
    let mut h = blake3::Hasher::new();
    for e in entries {
        h.update(e.p.as_bytes());
        h.update(&[0u8]);
        h.update(&e.s.to_le_bytes());
        for c in &e.c {
            let raw = hex::decode(c.strip_prefix("blake3:").unwrap_or(c))
                .with_context(|| format!("非法哈希: {c}"))?;
            if raw.len() != 32 {
                bail!("哈希长度必须是 32 字节: {c}");
            }
            h.update(&raw);
        }
        h.update(&[0x0Au8]);
    }
    Ok(format!("blake3:{}", h.finalize().to_hex()))
}

/// 把 manifest 落盘到目标路径：先写同级 staging，再原子替换。
pub fn apply(m: &Manifest, cas: &Cas, dest: &Path, game: &str) -> Result<()> {
    let parent = dest
        .parent()
        .context("目标路径没有父目录")?;
    let tag = crate::safe_name(game);
    let staging = parent.join(format!(".gsync-staging-{tag}"));
    let prev = parent.join(format!(".gsync-prev-{tag}"));

    if staging.exists() {
        std::fs::remove_dir_all(&staging).ok();
    }
    std::fs::create_dir_all(&staging)?;

    for e in &m.entries {
        let out = staging.join(&e.p);
        if let Some(p) = out.parent() {
            std::fs::create_dir_all(p)?;
        }
        let mut f = std::fs::File::create(&out)?;
        for c in &e.c {
            let data = cas.get(c)?;
            f.write_all(&data)?;
        }
        f.flush()?;
    }

    if dest.exists() {
        if prev.exists() {
            if prev.is_dir() {
                std::fs::remove_dir_all(&prev).ok();
            } else {
                std::fs::remove_file(&prev).ok();
            }
        }
        std::fs::rename(dest, &prev)?;
    }

    if let Err(e) = std::fs::rename(&staging, dest) {
        if prev.exists() {
            std::fs::rename(&prev, dest).ok();
        }
        return Err(e.into());
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn root_is_stable_and_order_independent() {
        let a = vec![
            Entry { p: "a.txt".into(), s: 1, c: vec![] },
            Entry { p: "b.txt".into(), s: 2, c: vec![] },
        ];
        let mut b = a.clone();
        b.sort_by(|x, y| x.p.as_bytes().cmp(y.p.as_bytes()));
        assert_eq!(root_of(&a).unwrap(), root_of(&b).unwrap());
    }

    #[test]
    fn root_changes_with_size() {
        let a = vec![Entry { p: "a.txt".into(), s: 1, c: vec![] }];
        let b = vec![Entry { p: "a.txt".into(), s: 2, c: vec![] }];
        assert_ne!(root_of(&a).unwrap(), root_of(&b).unwrap());
    }
}
