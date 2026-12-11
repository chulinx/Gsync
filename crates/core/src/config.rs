use anyhow::{bail, Context, Result};
use rand::RngCore;
use serde::{Deserialize, Serialize};
use std::collections::BTreeMap;
use std::path::{Path, PathBuf};

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct Config {
    pub device: Device,
    #[serde(default)]
    pub network: Network,
    #[serde(default)]
    pub peers: Vec<Peer>,
    #[serde(default)]
    pub security: Security,
    #[serde(default)]
    pub games: BTreeMap<String, Game>,
    /// 暂停同步：只停止自动/手动同步，设备发现与配置页不受影响。
    #[serde(default)]
    pub paused: bool,
    /// 被用户移除过、不再自动发现的设备 id。
    #[serde(default, skip_serializing_if = "Vec::is_empty")]
    pub ignored: Vec<String>,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub state: Option<String>,
    #[serde(skip)]
    pub base_dir: PathBuf,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct Device {
    pub id: String,
    #[serde(default)]
    pub label: String,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub platform: Option<String>,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct Network {
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub listen: Option<String>,
    #[serde(default = "default_true")]
    pub discovery: bool,
}

impl Default for Network {
    fn default() -> Self {
        Self { listen: None, discovery: true }
    }
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct Peer {
    /// 首次连上之前可以为空，对端会在握手时报告真实 id。
    #[serde(default)]
    pub id: String,
    #[serde(default)]
    pub label: String,
    /// 对端平台（android / macos / windows ...），由发现报文带回。
    #[serde(default, skip_serializing_if = "String::is_empty")]
    pub platform: String,
    pub addr: String,
    /// true 表示由局域网自动发现加入。
    #[serde(default)]
    pub auto: bool,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct Security {
    #[serde(default = "default_mode")]
    pub mode: String,
}

impl Default for Security {
    fn default() -> Self {
        Self { mode: default_mode() }
    }
}

fn default_mode() -> String {
    "off".to_string()
}

fn default_true() -> bool {
    true
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct Game {
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub name: Option<String>,
    pub path: String,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub kind: Option<String>,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub retain: Option<usize>,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub while_running: Option<String>,
    #[serde(default = "default_true")]
    pub enabled: bool,
}

impl Game {
    pub fn retain(&self) -> usize {
        self.retain.unwrap_or(5)
    }

    pub fn while_running(&self) -> &str {
        self.while_running.as_deref().unwrap_or("skip")
    }
}

impl Config {
    pub fn load(path: &Path) -> Result<Config> {
        let text = std::fs::read_to_string(path)
            .with_context(|| format!("读取配置失败: {}", path.display()))?;
        let mut cfg: Config = toml::from_str(&text).context("解析 TOML 失败")?;
        cfg.base_dir = path.parent().unwrap_or(Path::new(".")).to_path_buf();
        if cfg.device.id.len() != 16 {
            bail!("device.id 必须是 16 位 base32，当前为 {:?}", cfg.device.id);
        }
        Ok(cfg)
    }

    /// 首次运行时生成一份最小配置，之后正常加载。
    pub fn load_or_init(path: &Path) -> Result<Config> {
        if path.exists() {
            let mut cfg = Config::load(path)?;
            if let Some(next) = upgraded_label(&cfg.device.label) {
                cfg.device.label = next;
                cfg.save(path)?;
            }
            return Ok(cfg);
        }
        if let Some(parent) = path.parent() {
            std::fs::create_dir_all(parent)
                .with_context(|| format!("创建配置目录失败: {}", parent.display()))?;
        }
        let cfg = Config {
            device: Device { id: gen_device_id(), label: default_label(), platform: None },
            network: Network { listen: Some("0.0.0.0:47110".to_string()), discovery: true },
            peers: Vec::new(),
            security: Security::default(),
            games: BTreeMap::new(),
            paused: false,
            ignored: Vec::new(),
            state: None,
            base_dir: path.parent().unwrap_or(Path::new(".")).to_path_buf(),
        };
        cfg.save(path)?;
        Ok(cfg)
    }

    pub fn save(&self, path: &Path) -> Result<()> {
        let text = toml::to_string_pretty(self).context("序列化配置失败")?;
        if let Some(parent) = path.parent() {
            std::fs::create_dir_all(parent)?;
        }
        std::fs::write(path, text)?;
        Ok(())
    }

    pub fn state_dir(&self) -> PathBuf {
        match &self.state {
            Some(s) => {
                let p = PathBuf::from(s);
                if p.is_absolute() {
                    p
                } else {
                    self.base_dir.join(p)
                }
            }
            None => default_state_dir(),
        }
    }

    pub fn platform(&self) -> String {
        self.device
            .platform
            .clone()
            .unwrap_or_else(|| std::env::consts::OS.to_string())
    }

    pub fn validate_game_path(&self, id: &str, game: &Game) -> Result<()> {
        let raw = game.path.trim();
        if raw.is_empty() {
            bail!("games.{id}.path 为空");
        }
        let normalized = raw.replace('\\', "/");
        let is_abs = normalized.starts_with('/') || raw.contains(':');
        if !is_abs {
            bail!("games.{id}.path 必须是绝对路径: {raw}");
        }
        let trimmed = normalized.trim_end_matches('/');
        // Android 的游戏存档本来就位于 /sdcard 下，不能像桌面那样整体禁用。
        const DENIED_DESKTOP: &[&str] = &[
            "",
            "/proc",
            "/sys",
            "/dev",
            "/system",
            "/sdcard",
            "/storage/emulated",
            "C:/Windows",
            "C:/Program Files",
            "C:/Program Files (x86)",
        ];
        const DENIED_ANDROID: &[&str] = &["", "/proc", "/sys", "/dev", "/system"];
        let denied: &[&str] =
            if cfg!(target_os = "android") { DENIED_ANDROID } else { DENIED_DESKTOP };
        for d in denied.iter().copied() {
            if trimmed == d || (d.len() > 1 && trimmed.starts_with(&format!("{d}/"))) {
                bail!("games.{id}.path 指向系统目录，拒绝: {raw}");
            }
        }
        let state = self.state_dir();
        let state_s = state.to_string_lossy().replace('\\', "/");
        if !state_s.is_empty() && (trimmed == state_s || trimmed.starts_with(&format!("{state_s}/"))) {
            bail!("games.{id}.path 位于状态目录内，拒绝: {raw}");
        }
        Ok(())
    }
}

pub fn default_config_path() -> PathBuf {
    let home = home_dir();
    #[cfg(target_os = "macos")]
    {
        home.join("Library/Application Support/gsync/gsync.toml")
    }
    #[cfg(target_os = "windows")]
    {
        std::env::var("APPDATA")
            .map(PathBuf::from)
            .unwrap_or_else(|_| home.join("AppData/Roaming"))
            .join("gsync/gsync.toml")
    }
    #[cfg(not(any(target_os = "macos", target_os = "windows")))]
    {
        std::env::var("XDG_CONFIG_HOME")
            .map(PathBuf::from)
            .unwrap_or_else(|_| home.join(".config"))
            .join("gsync/gsync.toml")
    }
}

fn default_state_dir() -> PathBuf {
    let home = home_dir();
    #[cfg(target_os = "macos")]
    {
        home.join("Library/Application Support/gsync/state")
    }
    #[cfg(target_os = "windows")]
    {
        home.join("AppData/Local/gsync")
    }
    #[cfg(not(any(target_os = "macos", target_os = "windows")))]
    {
        home.join(".local/share/gsync")
    }
}

fn home_dir() -> PathBuf {
    std::env::var("HOME")
        .or_else(|_| std::env::var("USERPROFILE"))
        .map(PathBuf::from)
        .unwrap_or_else(|_| PathBuf::from("."))
}

fn default_label() -> String {
    // macOS 优先用「设置 → 通用 → 关于本机」里的电脑名称，比 HOSTNAME 更直观。
    #[cfg(target_os = "macos")]
    {
        if let Ok(out) = std::process::Command::new("scutil")
            .args(["--get", "ComputerName"])
            .output()
        {
            if out.status.success() {
                let s = String::from_utf8_lossy(&out.stdout).trim().to_string();
                if !s.is_empty() {
                    return s;
                }
            }
        }
    }
    if let Ok(h) = std::env::var("HOSTNAME") {
        if !h.trim().is_empty() {
            return h.trim().to_string();
        }
    }
    if let Ok(u) = std::env::var("USER") {
        if !u.trim().is_empty() {
            return format!("{} 的设备", u.trim());
        }
    }
    "Gsync Device".to_string()
}

/// 当前系统里更具体的设备名（macOS 取电脑名称，Windows 取 COMPUTERNAME，Linux 取 HOSTNAME）。
pub fn os_label() -> Option<String> {
    #[cfg(target_os = "macos")]
    {
        if let Ok(out) = std::process::Command::new("scutil")
            .args(["--get", "ComputerName"])
            .output()
        {
            if out.status.success() {
                let s = String::from_utf8_lossy(&out.stdout).trim().to_string();
                if !s.is_empty() {
                    return Some(s);
                }
            }
        }
    }
    for key in ["COMPUTERNAME", "HOSTNAME"] {
        if let Ok(v) = std::env::var(key) {
            let v = v.trim();
            if !v.is_empty() {
                return Some(v.to_string());
            }
        }
    }
    None
}

/// 老版本自动生成的占位名（空、Gsync Device、<用户> 的设备）升级成更具体的设备名。
fn upgraded_label(current: &str) -> Option<String> {
    let cur = current.trim();
    let legacy = cur.is_empty() || cur == "Gsync Device" || cur.ends_with(" 的设备");
    if !legacy {
        return None;
    }
    let next = default_label();
    if next.trim().is_empty() || next == cur {
        None
    } else {
        Some(next)
    }
}

fn gen_device_id() -> String {
    let mut buf = [0u8; 10];
    rand::thread_rng().fill_bytes(&mut buf);
    base32_16(&buf)
}

fn base32_16(bytes: &[u8; 10]) -> String {
    const ALPH: &[u8; 32] = b"abcdefghijklmnopqrstuvwxyz234567";
    let mut out = String::with_capacity(16);
    let mut buf: u32 = 0;
    let mut bits: u32 = 0;
    for &b in bytes {
        buf = (buf << 8) | b as u32;
        bits += 8;
        while bits >= 5 {
            bits -= 5;
            out.push(ALPH[((buf >> bits) & 31) as usize] as char);
        }
    }
    if bits > 0 {
        out.push(ALPH[((buf << (5 - bits)) & 31) as usize] as char);
    }
    out
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn device_id_is_16_base32() {
        let id = gen_device_id();
        assert_eq!(id.len(), 16);
        assert!(id.chars().all(|c| c.is_ascii_lowercase() || ('2'..='7').contains(&c)));
    }

    #[test]
    fn config_roundtrip() {
        let dir = std::env::temp_dir().join("gsync-cfg-test");
        let _ = std::fs::create_dir_all(&dir);
        let path = dir.join("gsync.toml");
        let cfg = Config::load_or_init(&path).unwrap();
        let saved = Config::load(&path).unwrap();
        assert_eq!(cfg.device.id, saved.device.id);
        assert_eq!(cfg.network.listen, saved.network.listen);
        let _ = std::fs::remove_file(&path);
    }
}
