use anyhow::{Context, Result};
use gsync_proto::Vv;
use serde::{Deserialize, Serialize};
use std::path::{Path, PathBuf};

#[derive(Debug, Clone, Default, Serialize, Deserialize)]
pub struct Versions {
    #[serde(default)]
    pub vv: Vv,
    #[serde(default)]
    pub versions: Vec<VersionRec>,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct VersionRec {
    pub root: String,
    pub vv: Vv,
    pub ts: u64,
    pub device: String,
}

pub fn dir(state: &Path, game: &str) -> PathBuf {
    state.join("games").join(crate::safe_name(game))
}

fn versions_file(state: &Path, game: &str) -> PathBuf {
    dir(state, game).join("versions.json")
}

pub fn manifest_path(state: &Path, game: &str, root: &str) -> PathBuf {
    let hex = root.strip_prefix("blake3:").unwrap_or(root);
    dir(state, game).join("manifest").join(format!("{hex}.json"))
}

pub fn load(state: &Path, game: &str) -> Result<Versions> {
    let p = versions_file(state, game);
    if !p.exists() {
        return Ok(Versions::default());
    }
    let text = std::fs::read_to_string(&p)
        .with_context(|| format!("读取 {} 失败", p.display()))?;
    let v = serde_json::from_str(&text).with_context(|| format!("解析 {} 失败", p.display()))?;
    Ok(v)
}

pub fn save(state: &Path, game: &str, v: &Versions) -> Result<()> {
    let p = versions_file(state, game);
    if let Some(parent) = p.parent() {
        std::fs::create_dir_all(parent)?;
    }
    std::fs::write(&p, serde_json::to_vec_pretty(v)?)?;
    Ok(())
}

pub fn now() -> u64 {
    std::time::SystemTime::now()
        .duration_since(std::time::UNIX_EPOCH)
        .map(|d| d.as_secs())
        .unwrap_or(0)
}

/// 合并两个版本向量（逐维取最大），用于「内容相同但计数器不同」的收敛。
pub fn merge_vv(a: &Vv, b: &Vv) -> Vv {
    let mut out = a.clone();
    for (k, &v) in b {
        let slot = out.entry(k.clone()).or_insert(0);
        if v > *slot {
            *slot = v;
        }
    }
    out
}

// ---------------------------------------------------------------------------
// 冲突与人工选择
// ---------------------------------------------------------------------------

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct Candidate {
    pub device: String,
    pub label: String,
    #[serde(default)]
    pub addr: String,
    pub root: String,
    pub vv: Vv,
    #[serde(default)]
    pub ts: u64,
    #[serde(default)]
    pub files: usize,
    #[serde(default)]
    pub bytes: u64,
    /// 相对本机版本的差异（仅远端候选有意义）
    #[serde(default)]
    pub added: usize,
    #[serde(default)]
    pub removed: usize,
    #[serde(default)]
    pub changed: usize,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct Conflict {
    pub game: String,
    pub detected_at: u64,
    pub candidates: Vec<Candidate>,
}

/// 用户在配置页做出的选择：以某台设备的某个 root 为准。
#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct Resolution {
    pub game: String,
    pub choose: String,
    pub root: String,
    pub vv: Vv,
    pub decided_at: u64,
}

fn conflict_file(state: &Path, game: &str) -> PathBuf {
    dir(state, game).join("conflicts.json")
}

fn resolution_file(state: &Path, game: &str) -> PathBuf {
    dir(state, game).join("resolution.json")
}

pub fn load_conflict(state: &Path, game: &str) -> Result<Option<Conflict>> {
    let p = conflict_file(state, game);
    if !p.exists() {
        return Ok(None);
    }
    Ok(Some(serde_json::from_str(&std::fs::read_to_string(&p)?)?))
}

pub fn save_conflict(state: &Path, game: &str, c: &Conflict) -> Result<()> {
    let p = conflict_file(state, game);
    if let Some(parent) = p.parent() {
        std::fs::create_dir_all(parent)?;
    }
    std::fs::write(&p, serde_json::to_vec_pretty(c)?)?;
    Ok(())
}

pub fn clear_conflict(state: &Path, game: &str) -> Result<()> {
    let p = conflict_file(state, game);
    if p.exists() {
        std::fs::remove_file(p)?;
    }
    Ok(())
}

pub fn load_resolution(state: &Path, game: &str) -> Result<Option<Resolution>> {
    let p = resolution_file(state, game);
    if !p.exists() {
        return Ok(None);
    }
    Ok(Some(serde_json::from_str(&std::fs::read_to_string(&p)?)?))
}

pub fn save_resolution(state: &Path, game: &str, r: &Resolution) -> Result<()> {
    let p = resolution_file(state, game);
    if let Some(parent) = p.parent() {
        std::fs::create_dir_all(parent)?;
    }
    std::fs::write(&p, serde_json::to_vec_pretty(r)?)?;
    Ok(())
}

pub fn clear_resolution(state: &Path, game: &str) -> Result<()> {
    let p = resolution_file(state, game);
    if p.exists() {
        std::fs::remove_file(p)?;
    }
    Ok(())
}
