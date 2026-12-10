//! Gsync 移动端桥接层：用 UniFFI 把 Rust 核心暴露给 Kotlin。
//!
//! 设计：Kotlin 侧只需 `start` 一次，随后用 WebView 访问 `http://127.0.0.1:47120`。
//! `api` 与 HTTP 配置页共用同一套逻辑，供不便于走 HTTP 的场景调用。

use gsync_core::config::Config;
use gsync_core::sync::{self, Ctx};
use std::path::PathBuf;
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Arc, Mutex, OnceLock};
use std::time::Duration;

uniffi::setup_scaffolding!();

/// 移动端桥接错误。
#[derive(Debug, uniffi::Error)]
pub enum MobileError {
    Failed { msg: String },
}

impl std::fmt::Display for MobileError {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        match self {
            MobileError::Failed { msg } => write!(f, "{msg}"),
        }
    }
}

impl std::error::Error for MobileError {}

fn failed(e: anyhow::Error) -> MobileError {
    MobileError::Failed { msg: format!("{e:#}") }
}

struct Inner {
    ctx: Ctx,
    stop: Arc<AtomicBool>,
}

static INSTANCE: OnceLock<Mutex<Option<Inner>>> = OnceLock::new();

fn instance() -> &'static Mutex<Option<Inner>> {
    INSTANCE.get_or_init(|| Mutex::new(None))
}

/// 启动核心：监听、设备发现、周期同步与本地配置页。
///
/// `config_dir` 由 App 传入（通常是 `filesDir/gsync`），配置与状态都放在这里。
/// `label` 是设备显示名（一般是手机型号），首次启动时写入配置。
#[uniffi::export]
pub fn start(config_dir: String, label: String) -> Result<(), MobileError> {
    do_start(config_dir, label).map_err(failed)
}

fn do_start(config_dir: String, label: String) -> anyhow::Result<()> {
    {
        let mut guard = instance().lock().unwrap();
        if let Some(old) = guard.take() {
            old.stop.store(true, Ordering::Relaxed);
        }
    }

    let dir = PathBuf::from(&config_dir);
    std::fs::create_dir_all(&dir)?;
    let cfg_path = dir.join("gsync.toml");
    let mut cfg = Config::load_or_init(&cfg_path)?;

    let mut dirty = false;
    if cfg.state.is_none() {
        let state = dir.join("state");
        std::fs::create_dir_all(&state)?;
        cfg.state = Some(state.to_string_lossy().to_string());
        dirty = true;
    }
    if cfg.device.platform.is_none() {
        cfg.device.platform = Some("android".to_string());
        dirty = true;
    }
    // 系统「我的设备」里的名称优先，其次是 App 传入的型号兜底。
    if !label.trim().is_empty() && cfg.device.label != label.trim() {
        cfg.device.label = label.trim().to_string();
        dirty = true;
    }
    if dirty {
        cfg.save(&cfg_path)?;
    }

    let ctx = Ctx::new(cfg_path, cfg)?;
    let stop = Arc::new(AtomicBool::new(false));

    {
        let c = ctx.clone();
        let s = stop.clone();
        std::thread::spawn(move || {
            if let Err(e) = sync::serve_until(&c, s) {
                eprintln!("监听线程退出: {e:#}");
            }
        });
    }
    {
        let c = ctx.clone();
        let s = stop.clone();
        std::thread::spawn(move || {
            if let Err(e) = gsync_core::ui::serve_ui_until(&c, sync::UI_PORT, s) {
                eprintln!("配置页退出: {e:#}");
            }
        });
    }
    gsync_core::discover::spawn_until(&ctx, stop.clone());

    {
        let c = ctx.clone();
        let s = stop.clone();
        std::thread::spawn(move || {
            // 让监听与配置页先就绪，再做第一轮同步。
            std::thread::sleep(Duration::from_millis(800));
            while !s.load(Ordering::Relaxed) {
                if let Err(e) = sync::run_once(&c) {
                    eprintln!("同步轮次失败: {e:#}");
                }
                for _ in 0..30 {
                    if s.load(Ordering::Relaxed) {
                        return;
                    }
                    std::thread::sleep(Duration::from_secs(1));
                }
            }
        });
    }

    *instance().lock().unwrap() = Some(Inner { ctx, stop });
    println!("Gsync 核心已启动，配置目录 {}", dir.display());
    Ok(())
}

/// 停止后台线程。服务被关闭时调用；再次 `start` 可重新启动。
#[uniffi::export]
pub fn stop() {
    if let Some(old) = instance().lock().unwrap().take() {
        old.stop.store(true, Ordering::Relaxed);
    }
}

#[uniffi::export]
pub fn is_running() -> bool {
    instance().lock().unwrap().is_some()
}

/// 配置页地址，Kotlin 侧用 WebView 直接加载。
#[uniffi::export]
pub fn ui_url() -> String {
    format!("http://127.0.0.1:{}", sync::UI_PORT)
}

/// 与 HTTP 配置页等价的接口调用。
///
/// 返回 JSON：`{"code":200,"content_type":"...","body":"..."}`。
#[uniffi::export]
pub fn api(method: String, path: String, body: String) -> String {
    let guard = instance().lock().unwrap();
    match guard.as_ref() {
        Some(inner) => {
            let res = gsync_core::ui::api(&inner.ctx, &method, &path, &body);
            serde_json::json!({
                "code": res.code,
                "content_type": res.content_type,
                "body": res.body,
            })
            .to_string()
        }
        None => serde_json::json!({
            "code": 503,
            "content_type": "application/json",
            "body": "{\"error\":\"核心未启动\"}",
        })
        .to_string(),
    }
}

/// 立即触发一轮同步（与配置页的「立即同步」一致）。
#[uniffi::export]
pub fn sync_now() {
    if let Some(inner) = instance().lock().unwrap().as_ref() {
        sync::spawn_sync(&inner.ctx);
    }
}
