use crate::config::{Game, Peer};
use crate::state;
use crate::sync::{self, Ctx};
use anyhow::{anyhow, bail, Context, Result};
use serde_json::json;
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::Arc;
use std::time::Duration;
use tiny_http::{Header, Method, Response, Server};

const UI_HTML: &str = include_str!("../assets/ui.html");

/// 一个与传输层无关的响应，HTTP 之外（如 Android 的 FFI 调用）也能复用。
pub struct ApiResponse {
    pub code: u16,
    pub content_type: &'static str,
    pub body: String,
}

impl ApiResponse {
    fn json(code: u16, v: serde_json::Value) -> Self {
        Self { code, content_type: "application/json", body: v.to_string() }
    }
}

/// 配置页只绑定 127.0.0.1，不需要认证。
pub fn serve_ui(ctx: &Ctx, port: u16) -> Result<()> {
    serve_ui_until(ctx, port, Arc::new(AtomicBool::new(false)))
}

/// 可被 stop 标志中断的配置页循环。
pub fn serve_ui_until(ctx: &Ctx, port: u16, stop: Arc<AtomicBool>) -> Result<()> {
    let addr = format!("127.0.0.1:{port}");
    let server = Server::http(&addr).map_err(|e| anyhow!("配置页监听失败 {addr}: {e}"))?;
    println!("配置页: http://{addr}");
    while !stop.load(Ordering::Relaxed) {
        match server.recv_timeout(Duration::from_millis(500)) {
            Ok(Some(req)) => {
                if let Err(e) = handle(ctx, req) {
                    eprintln!("配置页请求失败: {e:#}");
                }
            }
            Ok(None) => {}
            Err(e) => {
                if stop.load(Ordering::Relaxed) {
                    break;
                }
                eprintln!("配置页接收请求失败: {e}");
                break;
            }
        }
    }
    Ok(())
}

fn handle(ctx: &Ctx, mut req: tiny_http::Request) -> Result<()> {
    let method = req.method().clone();
    let path = req.url().split('?').next().unwrap_or("/").to_string();

    let mut body = String::new();
    if matches!(method, Method::Post) {
        let _ = req.as_reader().read_to_string(&mut body);
    }

    let m = match method {
        Method::Get => "GET",
        Method::Post => "POST",
        _ => "OTHER",
    };
    let res = api(ctx, m, &path, &body);

    let header = Header::from_bytes("Content-Type", res.content_type)
        .map_err(|_| anyhow!("非法响应头"))?;
    let cache = Header::from_bytes("Cache-Control", "no-store")
        .map_err(|_| anyhow!("非法响应头"))?;
    req.respond(
        Response::from_string(res.body)
            .with_status_code(res.code)
            .with_header(header)
            .with_header(cache),
    )?;
    Ok(())
}

/// 配置页的全部接口逻辑；HTTP 与移动端 FFI 共用。
pub fn api(ctx: &Ctx, method: &str, path: &str, body: &str) -> ApiResponse {
    match (method, path) {
        ("GET", "/") => ApiResponse {
            code: 200,
            content_type: "text/html; charset=utf-8",
            body: UI_HTML.to_string(),
        },
        ("GET", "/api/state") => match api_state(ctx) {
            Ok(v) => ApiResponse::json(200, v),
            Err(e) => ApiResponse::json(500, json!({ "error": e.to_string() })),
        },
        ("POST", "/api/game") => result(upsert_game(ctx, body)),
        ("POST", "/api/game/pause") => result(set_game_paused(ctx, body)),
        ("POST", "/api/game/delete") => result(delete_game(ctx, body)),
        ("POST", "/api/peer") => result(add_peer(ctx, body)),
        ("POST", "/api/peer/delete") => result(delete_peer(ctx, body)),
        ("POST", "/api/pick-folder") => match pick_folder() {
            Ok(p) => ApiResponse::json(200, json!({ "path": p })),
            Err(e) => ApiResponse::json(400, json!({ "error": e.to_string() })),
        },
        ("POST", "/api/resolve") => match resolve(ctx, body) {
            Ok(()) => ApiResponse::json(200, json!({ "ok": true })),
            Err(e) => ApiResponse::json(400, json!({ "error": e.to_string() })),
        },
        ("POST", "/api/pause") => result(set_paused(ctx, body)),
        ("POST", "/api/sync") => {
            if ctx.cfg().paused {
                ApiResponse::json(400, json!({ "error": "同步已暂停，请先恢复同步" }))
            } else {
                sync::spawn_sync(ctx);
                ApiResponse::json(200, json!({ "ok": true }))
            }
        }
        _ => ApiResponse::json(404, json!({ "error": "not found" })),
    }
}

fn result(r: Result<()>) -> ApiResponse {
    match r {
        Ok(()) => ApiResponse::json(200, json!({ "ok": true })),
        Err(e) => ApiResponse::json(400, json!({ "error": e.to_string() })),
    }
}

fn api_state(ctx: &Ctx) -> Result<serde_json::Value> {
    let cfg = ctx.cfg();
    let mut games = Vec::new();
    for (id, g) in &cfg.games {
        let v = state::load(&ctx.state, id)?;
        let last = v.versions.last();
        let man = match last {
            Some(r) => sync::load_manifest(ctx, id, &r.root).ok(),
            None => None,
        };
        let conflict = state::load_conflict(&ctx.state, id)?;
        // 卡片右上角状态：绿=正常、黄=同步异常（冲突待选择）、红=配置或目录错误。
        let (status, hint) = if let Err(e) = cfg.validate_game_path(id, g) {
            ("error", format!("配置错误：{e}"))
        } else if !std::path::Path::new(&g.path).is_dir() {
            ("error", "存档目录不存在或不可访问".to_string())
        } else if conflict.is_some() {
            ("warn", "存在并发版本，需要选择以哪一份为准".to_string())
        } else {
            ("ok", "同步正常".to_string())
        };
        games.push(json!({
            "id": id,
            "name": g.name.clone().unwrap_or_else(|| id.clone()),
            "path": g.path,
            "enabled": g.enabled,
            "root": last.map(|r| r.root.clone()).unwrap_or_default(),
            "ts": last.map(|r| r.ts).unwrap_or(0),
            "files": man.as_ref().map(|m| m.entries.len()).unwrap_or(0),
            "bytes": man.as_ref().map(|m| m.entries.iter().map(|e| e.s).sum::<u64>()).unwrap_or(0),
            "status": status,
            "status_hint": hint,
            "conflict": conflict,
        }));
    }

    Ok(json!({
        "device": {
            "id": cfg.device.id.clone(),
            "label": cfg.device.label.clone(),
            "platform": cfg.platform(),
            "listen": cfg.network.listen.clone().unwrap_or_default(),
        },
        "remote_games": sync::remote_games(ctx).unwrap_or_default(),
        "peers": cfg.peers.iter()
            .map(|p| json!({
                "id": p.id.clone(),
                "label": p.label.clone(),
                "platform": p.platform.clone(),
                "addr": p.addr.clone(),
                "auto": p.auto,
            }))
            .collect::<Vec<_>>(),
        "config_path": ctx.config_path().to_string_lossy(),
        "state_dir": ctx.state.to_string_lossy(),
        "syncing": ctx.syncing(),
        "paused": cfg.paused,
        "games": games,
    }))
}

fn upsert_game(ctx: &Ctx, body: &str) -> Result<()> {
    let v: serde_json::Value = serde_json::from_str(body).context("请求体不是合法 JSON")?;
    let id = v.get("id").and_then(|x| x.as_str()).context("缺少 id")?.trim().to_string();
    if id.is_empty() || id.len() > 64 {
        bail!("游戏 id 长度必须在 1-64 之间");
    }
    if !id.chars().all(|c| c.is_ascii_alphanumeric() || c == '-' || c == '_') {
        bail!("游戏 id 只能包含字母、数字、- 和 _");
    }
    let path = v.get("path").and_then(|x| x.as_str()).context("缺少 path")?.trim().to_string();
    let name = match v.get("name").and_then(|x| x.as_str()) {
        Some(s) => {
            let t = s.trim();
            if t.is_empty() {
                None
            } else {
                Some(t.to_string())
            }
        }
        None => ctx.cfg().games.get(&id).and_then(|g| g.name.clone()),
    };

    let cfg = ctx.cfg();
    let game = Game {
        name,
        path,
        kind: cfg.games.get(&id).and_then(|g| g.kind.clone()),
        retain: cfg.games.get(&id).and_then(|g| g.retain),
        while_running: cfg.games.get(&id).and_then(|g| g.while_running.clone()),
        enabled: cfg.games.get(&id).map(|g| g.enabled).unwrap_or(true),
    };
    if let Err(e) = cfg.validate_game_path(&id, &game) {
        bail!("{e}");
    }
    ctx.update(|c| {
        c.games.insert(id.clone(), game.clone());
    })?;
    Ok(())
}

/// 单个游戏的暂停开关：暂停后该游戏不提交、不拉取，也不参与冲突收敛。
fn set_game_paused(ctx: &Ctx, body: &str) -> Result<()> {
    let v: serde_json::Value = serde_json::from_str(body).context("请求体不是合法 JSON")?;
    let id = v.get("id").and_then(|x| x.as_str()).context("缺少 id")?.to_string();
    let paused = v.get("paused").and_then(|x| x.as_bool()).context("缺少 paused")?;
    if !ctx.cfg().games.contains_key(&id) {
        bail!("未知游戏: {id}");
    }
    ctx.update(|c| {
        if let Some(g) = c.games.get_mut(&id) {
            g.enabled = !paused;
        }
    })?;
    if !paused {
        sync::spawn_sync(ctx);
    }
    Ok(())
}

fn delete_game(ctx: &Ctx, body: &str) -> Result<()> {
    let v: serde_json::Value = serde_json::from_str(body).context("请求体不是合法 JSON")?;
    let id = v.get("id").and_then(|x| x.as_str()).context("缺少 id")?.to_string();
    ctx.update(|c| {
        c.games.remove(&id);
    })?;
    Ok(())
}

fn add_peer(ctx: &Ctx, body: &str) -> Result<()> {
    let v: serde_json::Value = serde_json::from_str(body).context("请求体不是合法 JSON")?;
    let addr = v.get("addr").and_then(|x| x.as_str()).context("缺少 addr")?.trim().to_string();
    addr.parse::<std::net::SocketAddr>()
        .map_err(|_| anyhow!("地址格式应为 ip:port，例如 192.168.1.20:47110"))?;
    let label = v
        .get("label")
        .and_then(|x| x.as_str())
        .map(|s| s.trim().to_string())
        .unwrap_or_default();

    ctx.update(|c| {
        if !c.peers.iter().any(|p| p.addr == addr) {
            c.peers.push(Peer {
                id: String::new(),
                label: label.clone(),
                platform: String::new(),
                addr: addr.clone(),
                auto: false,
            });
        }
    })?;
    Ok(())
}

fn delete_peer(ctx: &Ctx, body: &str) -> Result<()> {
    let v: serde_json::Value = serde_json::from_str(body).context("请求体不是合法 JSON")?;
    let addr = v.get("addr").and_then(|x| x.as_str()).context("缺少 addr")?.to_string();
    ctx.update(|c| {
        if let Some(pos) = c.peers.iter().position(|p| p.addr == addr) {
            let removed = c.peers.remove(pos);
            if removed.auto && !removed.id.is_empty() && !c.ignored.contains(&removed.id) {
                c.ignored.push(removed.id);
            }
        }
    })?;
    Ok(())
}

/// 用系统原生目录选择器拿到绝对路径，避免用户手打。
fn pick_folder() -> Result<String> {
    #[cfg(target_os = "macos")]
    {
        let out = std::process::Command::new("osascript")
            .args(["-e", "POSIX path of (choose folder with prompt \"选择存档目录\")"])
            .output()
            .context("调用系统目录选择器失败")?;
        if !out.status.success() {
            bail!("已取消");
        }
        let path = String::from_utf8_lossy(&out.stdout).trim().to_string();
        if path.is_empty() {
            bail!("已取消");
        }
        Ok(path)
    }
    #[cfg(target_os = "windows")]
    {
        // Windows 没有 osascript，用 PowerShell 调 .NET 的 FolderBrowserDialog；
        // 独立进程能保证 STA 线程，且不会和 WebView2 的 UI 线程互相阻塞。
        use std::os::windows::process::CommandExt;
        const CREATE_NO_WINDOW: u32 = 0x0800_0000;
        let script = r#"
Add-Type -AssemblyName System.Windows.Forms | Out-Null
$d = New-Object System.Windows.Forms.FolderBrowserDialog
$d.Description = '选择存档目录'
$d.ShowNewFolderButton = $true
if ($d.ShowDialog() -eq [System.Windows.Forms.DialogResult]::OK) {
  [Console]::Out.Write($d.SelectedPath)
} else {
  exit 2
}
"#;
        let out = std::process::Command::new("powershell.exe")
            .args(["-NoProfile", "-STA", "-Command", script])
            .creation_flags(CREATE_NO_WINDOW)
            .output()
            .context("调用系统目录选择器失败")?;
        if !out.status.success() {
            bail!("已取消");
        }
        let path = String::from_utf8_lossy(&out.stdout).trim().to_string();
        if path.is_empty() {
            bail!("已取消");
        }
        Ok(path)
    }
    #[cfg(not(any(target_os = "macos", target_os = "windows")))]
    {
        bail!("当前平台请直接填写路径")
    }
}

/// 暂停/恢复同步；恢复时立即补一次同步，避免用户等下一个周期。
fn set_paused(ctx: &Ctx, body: &str) -> Result<()> {
    let v: serde_json::Value = serde_json::from_str(body).context("请求体不是合法 JSON")?;
    let paused = v.get("paused").and_then(|x| x.as_bool()).context("缺少 paused")?;
    ctx.update(|c| c.paused = paused)?;
    if !paused {
        sync::spawn_sync(ctx);
    }
    Ok(())
}

fn resolve(ctx: &Ctx, body: &str) -> Result<()> {
    let v: serde_json::Value = serde_json::from_str(body).context("请求体不是合法 JSON")?;
    let game = v.get("game").and_then(|x| x.as_str()).context("缺少 game")?.to_string();
    let choose = v.get("choose").and_then(|x| x.as_str()).context("缺少 choose")?.to_string();

    let cfg = ctx.cfg();
    if !cfg.games.contains_key(&game) {
        bail!("未知游戏: {game}");
    }
    let conflict = state::load_conflict(&ctx.state, &game)?
        .ok_or_else(|| anyhow!("该游戏当前没有冲突"))?;
    let cand = conflict
        .candidates
        .iter()
        .find(|c| c.device == choose)
        .ok_or_else(|| anyhow!("候选设备不存在"))?;

    let res = state::Resolution {
        game: game.clone(),
        choose,
        root: cand.root.clone(),
        vv: cand.vv.clone(),
        decided_at: state::now(),
    };
    state::save_resolution(&ctx.state, &game, &res)?;
    sync::spawn_sync(ctx);
    Ok(())
}
