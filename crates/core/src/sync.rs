use crate::cas::Cas;
use crate::config::{Config, Game, Peer};
use crate::manifest;
use crate::state::{self, Candidate, Conflict, Resolution, VersionRec};
use anyhow::{anyhow, bail, Context, Result};
use gsync_proto::{
    msg, ChunkEnd, ErrorMsg, GameState, GetManifest, Hello, Manifest, NeedChunks, Rel, SyncState,
    PROTO,
};
use serde::{Deserialize, Serialize};
use std::collections::{BTreeMap, HashSet};
use std::io::ErrorKind;
use std::net::{SocketAddr, TcpListener, TcpStream};
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Arc, Mutex, RwLock};
use std::time::Duration;

/// 配置页端口（仅绑定 127.0.0.1）。
pub const UI_PORT: u16 = 47120;

#[derive(Clone)]
pub struct Ctx {
    pub state: PathBuf,
    pub cas: Cas,
    config_path: PathBuf,
    inner: Arc<RwLock<Config>>,
    gate: Arc<Mutex<()>>,
}

impl Ctx {
    pub fn new(config_path: PathBuf, cfg: Config) -> Result<Self> {
        let state = cfg.state_dir();
        std::fs::create_dir_all(&state)
            .with_context(|| format!("创建状态目录失败: {}", state.display()))?;
        let cas = Cas::new(state.join("objects"));
        Ok(Self {
            state,
            cas,
            config_path,
            inner: Arc::new(RwLock::new(cfg)),
            gate: Arc::new(Mutex::new(())),
        })
    }

    pub fn cfg(&self) -> Config {
        self.inner.read().unwrap().clone()
    }

    /// 当前是否有一轮同步正在进行。
    pub fn syncing(&self) -> bool {
        self.gate.try_lock().is_err()
    }

    pub fn config_path(&self) -> &Path {
        &self.config_path
    }

    /// 读改写配置并落盘，随后立即对同步线程生效。
    pub fn update<F: FnOnce(&mut Config)>(&self, f: F) -> Result<()> {
        let mut guard = self.inner.write().unwrap();
        let mut next = guard.clone();
        f(&mut next);
        next.save(&self.config_path)?;
        *guard = next;
        Ok(())
    }

    fn hello(&self) -> Hello {
        let cfg = self.cfg();
        Hello {
            proto: PROTO,
            device: cfg.device.id.clone(),
            pubkey: String::new(),
            platform: cfg.platform(),
            caps: vec!["b3".into(), "fastcdc-v1".into(), "dial".into(), "listen".into()],
        }
    }
}

fn short(root: &str) -> &str {
    let t = root.strip_prefix("blake3:").unwrap_or(root);
    if t.len() > 12 {
        &t[..12]
    } else {
        t
    }
}

fn display_label(label: &str, fallback: &str) -> String {
    if label.trim().is_empty() {
        fallback.to_string()
    } else {
        label.to_string()
    }
}

// ---------------------------------------------------------------------------
// Local state
// ---------------------------------------------------------------------------

pub fn local_states(ctx: &Ctx) -> Result<Vec<GameState>> {
    let cfg = ctx.cfg();
    let mut out = Vec::new();
    for (id, game) in &cfg.games {
        if !game.enabled {
            continue;
        }
        out.push(game_state(ctx, id)?);
    }
    Ok(out)
}

fn game_state(ctx: &Ctx, id: &str) -> Result<GameState> {
    let v = state::load(&ctx.state, id)?;
    let last = v.versions.last();
    Ok(GameState {
        id: id.to_string(),
        name: ctx.cfg().games.get(id).and_then(|g| g.name.clone()),
        vv: v.vv.clone(),
        root: last.map(|x| x.root.clone()).unwrap_or_default(),
        ts: last.map(|x| x.ts).unwrap_or(0),
    })
}

fn save_manifest(ctx: &Ctx, m: &Manifest) -> Result<()> {
    let p = state::manifest_path(&ctx.state, &m.game, &m.root);
    if let Some(parent) = p.parent() {
        std::fs::create_dir_all(parent)?;
    }
    std::fs::write(&p, serde_json::to_vec_pretty(m)?)?;
    Ok(())
}

pub fn load_manifest(ctx: &Ctx, game: &str, root: &str) -> Result<Manifest> {
    let p = state::manifest_path(&ctx.state, game, root);
    let text = std::fs::read_to_string(&p)
        .with_context(|| format!("manifest 不存在: {}", p.display()))?;
    Ok(serde_json::from_str(&text)?)
}

fn bytes_of(m: &Manifest) -> u64 {
    m.entries.iter().map(|e| e.s).sum()
}

// ---------------------------------------------------------------------------
// Commit
// ---------------------------------------------------------------------------

pub fn commit_local(ctx: &Ctx, id: &str, game: &Game) -> Result<()> {
    if state::load_resolution(&ctx.state, id)?.is_some() {
        return Ok(());
    }
    let cfg = ctx.cfg();
    if let Err(e) = cfg.validate_game_path(id, game) {
        eprintln!("[{id}] 配置无效，跳过: {e}");
        return Ok(());
    }
    let path = Path::new(&game.path);
    if !path.exists() {
        eprintln!("[{id}] 路径不存在，跳过: {}", game.path);
        return Ok(());
    }

    let entries = manifest::build(path, &ctx.cas)?;
    let root = manifest::root_of(&entries)?;
    let mut v = state::load(&ctx.state, id)?;

    if entries.is_empty() && v.versions.is_empty() {
        return Ok(());
    }
    if let Some(last) = v.versions.last() {
        if last.root == root {
            return Ok(());
        }
    }

    let counter: u64 = {
        let slot = v.vv.entry(cfg.device.id.clone()).or_insert(0);
        *slot += 1;
        *slot
    };

    let man = Manifest { game: id.to_string(), root: root.clone(), vv: v.vv.clone(), entries };
    save_manifest(ctx, &man)?;

    v.versions.push(VersionRec {
        root: root.clone(),
        vv: v.vv.clone(),
        ts: state::now(),
        device: cfg.device.id.clone(),
    });
    trim(&mut v, game.retain());
    state::save(&ctx.state, id, &v)?;

    println!(
        "[{id}] 提交新版本 v{} root={} ({} 个文件)",
        counter,
        short(&root),
        man.entries.len()
    );
    Ok(())
}

fn trim(v: &mut state::Versions, retain: usize) {
    if v.versions.len() > retain {
        let drop_n = v.versions.len() - retain;
        v.versions.drain(0..drop_n);
    }
}

// ---------------------------------------------------------------------------
// Server
// ---------------------------------------------------------------------------

pub fn serve(ctx: &Ctx) -> Result<()> {
    serve_until(ctx, Arc::new(AtomicBool::new(false)))
}

/// 可被 stop 标志中断的监听循环（移动端停止服务时使用）。
pub fn serve_until(ctx: &Ctx, stop: Arc<AtomicBool>) -> Result<()> {
    let listen = match ctx.cfg().network.listen {
        Some(s) if !s.trim().is_empty() => s,
        _ => {
            println!("未配置 network.listen，仅作为客户端运行");
            return Ok(());
        }
    };
    let listener = TcpListener::bind(&listen).with_context(|| format!("监听失败: {listen}"))?;
    listener.set_nonblocking(true)?;
    println!("监听 {listen}");

    let shared = Arc::new(ctx.clone());
    while !stop.load(Ordering::Relaxed) {
        match listener.accept() {
            Ok((stream, _)) => {
                stream.set_nonblocking(false)?;
                let c = shared.clone();
                std::thread::spawn(move || {
                    if let Err(e) = handle_conn(&c, stream) {
                        eprintln!("连接处理失败: {e:#}");
                    }
                });
            }
            Err(e) if e.kind() == ErrorKind::WouldBlock => {
                std::thread::sleep(Duration::from_millis(200));
            }
            Err(e) => eprintln!("accept 失败: {e}"),
        }
    }
    Ok(())
}

fn handle_conn(ctx: &Ctx, mut s: TcpStream) -> Result<()> {
    s.set_read_timeout(Some(Duration::from_secs(60)))?;
    s.set_write_timeout(Some(Duration::from_secs(60)))?;

    let f = gsync_proto::read_frame(&mut s)?;
    if f.kind != msg::HELLO {
        bail!("首帧不是 HELLO");
    }
    let hello: Hello = f.json()?;
    if hello.proto != PROTO {
        gsync_proto::write_json(
            &mut s,
            msg::ERROR,
            f.req_id,
            &ErrorMsg::new("incompatible_proto", format!("对端 proto={}", hello.proto)),
        )?;
        return Ok(());
    }
    gsync_proto::write_json(&mut s, msg::HELLO_ACK, 0, &ctx.hello())?;

    loop {
        let f = match gsync_proto::read_frame(&mut s) {
            Ok(f) => f,
            Err(e) if e.kind() == ErrorKind::UnexpectedEof => return Ok(()),
            Err(e) if e.kind() == ErrorKind::WouldBlock || e.kind() == ErrorKind::TimedOut => {
                return Ok(())
            }
            Err(e) => return Err(e.into()),
        };

        match f.kind {
            msg::SYNC_STATE => {
                let st = SyncState { games: local_states(ctx)? };
                gsync_proto::write_json(&mut s, msg::SYNC_STATE, f.req_id, &st)?;
            }
            msg::GET_MANIFEST => {
                let q: GetManifest = match f.json() {
                    Ok(q) => q,
                    Err(e) => {
                        gsync_proto::write_json(
                            &mut s,
                            msg::ERROR,
                            f.req_id,
                            &ErrorMsg::new("internal", e.to_string()),
                        )?;
                        continue;
                    }
                };
                match load_manifest(ctx, &q.game, &q.root) {
                    Ok(m) => gsync_proto::write_json(&mut s, msg::MANIFEST, f.req_id, &m)?,
                    Err(e) => gsync_proto::write_json(
                        &mut s,
                        msg::ERROR,
                        f.req_id,
                        &ErrorMsg::new("unknown_game", e.to_string()),
                    )?,
                }
            }
            msg::NEED_CHUNKS => {
                let q: NeedChunks = match f.json() {
                    Ok(q) => q,
                    Err(e) => {
                        gsync_proto::write_json(
                            &mut s,
                            msg::ERROR,
                            f.req_id,
                            &ErrorMsg::new("internal", e.to_string()),
                        )?;
                        continue;
                    }
                };
                let mut failed = None;
                for h in &q.hashes {
                    match ctx.cas.get(h) {
                        Ok(data) => {
                            let raw = hex::decode(h.strip_prefix("blake3:").unwrap_or(h))?;
                            let mut body = Vec::with_capacity(32 + data.len());
                            body.extend_from_slice(&raw);
                            body.extend_from_slice(&data);
                            gsync_proto::write_frame(&mut s, msg::CHUNK, 0, &body)?;
                        }
                        Err(e) => {
                            failed = Some(e.to_string());
                            break;
                        }
                    }
                }
                if let Some(text) = failed {
                    gsync_proto::write_json(
                        &mut s,
                        msg::ERROR,
                        f.req_id,
                        &ErrorMsg::new("internal", text),
                    )?;
                } else {
                    gsync_proto::write_json(&mut s, msg::CHUNK_END, 0, &ChunkEnd { game: q.game })?;
                }
            }
            msg::PING => gsync_proto::write_frame(&mut s, msg::PONG, 0, b"")?,
            _ => gsync_proto::write_json(
                &mut s,
                msg::ERROR,
                f.req_id,
                &ErrorMsg::new("unsupported", format!("未知消息类型 {}", f.kind)),
            )?,
        }
    }
}

fn fetch_manifest(s: &mut TcpStream, game: &str, root: &str) -> Result<Manifest> {
    gsync_proto::write_json(
        s,
        msg::GET_MANIFEST,
        9,
        &GetManifest { game: game.to_string(), root: root.to_string() },
    )?;
    let f = gsync_proto::read_frame(s)?;
    if f.kind == msg::ERROR {
        let e: ErrorMsg = f.json()?;
        bail!("获取 manifest 失败: {}", e.msg);
    }
    Ok(f.json()?)
}

fn connect_peer(addr: &str) -> Result<TcpStream> {
    let sa: SocketAddr = addr.parse().with_context(|| format!("非法对端地址: {addr}"))?;
    let s = TcpStream::connect_timeout(&sa, Duration::from_secs(5))
        .with_context(|| format!("连接 {addr} 失败"))?;
    s.set_read_timeout(Some(Duration::from_secs(120)))?;
    s.set_write_timeout(Some(Duration::from_secs(120)))?;
    Ok(s)
}

fn handshake(ctx: &Ctx, s: &mut TcpStream) -> Result<String> {
    gsync_proto::write_json(s, msg::HELLO, 0, &ctx.hello())?;
    let ack = gsync_proto::read_frame(s)?;
    if ack.kind == msg::ERROR {
        let e: ErrorMsg = ack.json()?;
        bail!("对端拒绝: {}", e.msg);
    }
    let hello: Hello = ack.json()?;
    Ok(hello.device)
}

// ---------------------------------------------------------------------------
// Pull
// ---------------------------------------------------------------------------

fn pull_peer(ctx: &Ctx, peer: &Peer) -> Result<()> {
    let cfg = ctx.cfg();
    let mut s = connect_peer(&peer.addr)?;
    let remote_dev = handshake(ctx, &mut s)?;

    let ours = SyncState { games: local_states(ctx)? };
    gsync_proto::write_json(&mut s, msg::SYNC_STATE, 0, &ours)?;
    let f = gsync_proto::read_frame(&mut s)?;
    if f.kind == msg::ERROR {
        let e: ErrorMsg = f.json()?;
        bail!("对端拒绝: {}", e.msg);
    }
    let theirs: SyncState = f.json()?;

    let peer_name = display_label(&peer.label, &peer.addr);
    let mut missing: Vec<GameState> = Vec::new();

    for remote in &theirs.games {
        let game = match cfg.games.get(&remote.id) {
            Some(g) if g.enabled => g,
            _ => {
                // 本机没有的存档，先在配置页提示，用户确认后再设置本地路径。
                if !cfg.games.contains_key(&remote.id) {
                    missing.push(remote.clone());
                }
                continue;
            }
        };
        if state::load_resolution(&ctx.state, &remote.id)?.is_some() {
            continue;
        }
        let local = game_state(ctx, &remote.id)?;

        if !remote.root.is_empty() && remote.root == local.root {
            if remote.vv != local.vv {
                let mut v = state::load(&ctx.state, &remote.id)?;
                v.vv = state::merge_vv(&v.vv, &remote.vv);
                state::save(&ctx.state, &remote.id, &v)?;
            }
            continue;
        }

        match gsync_proto::relate(&remote.vv, &local.vv) {
            Rel::Dominates => {
                println!("拉取 [{}] ← {}", remote.id, peer_name);
                pull_game(ctx, &mut s, &remote.id, &remote.root, game)?;
            }
            Rel::Concurrent => {
                eprintln!("[{0}] 与 {1} 存在并发版本，已记录到配置页待选择", remote.id, peer_name);
                if let Err(e) = record_conflict(ctx, &mut s, remote, peer, &remote_dev) {
                    eprintln!("[{}] 记录冲突失败: {e:#}", remote.id);
                }
            }
            _ => {}
        }
    }

    if !missing.is_empty() {
        if let Err(e) = record_remote_games(ctx, &missing, &peer_name) {
            eprintln!("记录远程存档提示失败: {e:#}");
        }
    }
    Ok(())
}

fn remote_games_path(ctx: &Ctx) -> PathBuf {
    ctx.state.join("remote_games.json")
}

#[derive(Default, Serialize, Deserialize)]
struct RemoteTip {
    #[serde(default)]
    name: String,
    #[serde(default)]
    devices: Vec<String>,
    #[serde(default)]
    ts: u64,
}

fn record_remote_games(ctx: &Ctx, games: &[GameState], peer: &str) -> Result<()> {
    let path = remote_games_path(ctx);
    let mut tips: BTreeMap<String, RemoteTip> = match std::fs::read_to_string(&path) {
        Ok(text) => serde_json::from_str(&text).unwrap_or_default(),
        Err(_) => BTreeMap::new(),
    };
    for g in games {
        let tip = tips.entry(g.id.clone()).or_default();
        tip.name = g.name.clone().unwrap_or_default();
        tip.ts = g.ts;
        if !peer.is_empty() && !tip.devices.iter().any(|d| d == peer) {
            tip.devices.push(peer.to_string());
        }
    }
    std::fs::write(&path, serde_json::to_vec_pretty(&tips)?)?;
    Ok(())
}

/// 供配置页展示的「其他设备有、本机没有」的存档；本机已添加的会被过滤掉。
pub fn remote_games(ctx: &Ctx) -> Result<Vec<serde_json::Value>> {
    let path = remote_games_path(ctx);
    let text = match std::fs::read_to_string(&path) {
        Ok(t) => t,
        Err(_) => return Ok(Vec::new()),
    };
    let tips: BTreeMap<String, RemoteTip> = serde_json::from_str(&text).unwrap_or_default();
    let cfg = ctx.cfg();
    Ok(tips
        .into_iter()
        .filter(|(id, _)| !cfg.games.contains_key(id))
        .map(|(id, t)| {
            serde_json::json!({
                "id": id,
                "name": if t.name.is_empty() { id.clone() } else { t.name },
                "devices": t.devices,
                "ts": t.ts,
            })
        })
        .collect())
}

fn record_conflict(
    ctx: &Ctx,
    s: &mut TcpStream,
    remote: &GameState,
    peer: &Peer,
    remote_dev: &str,
) -> Result<()> {
    let cfg = ctx.cfg();
    let remote_man = fetch_manifest(s, &remote.id, &remote.root)?;
    let local = game_state(ctx, &remote.id)?;
    let local_man = if local.root.is_empty() {
        None
    } else {
        load_manifest(ctx, &remote.id, &local.root).ok()
    };
    let (added, removed, changed) = match &local_man {
        Some(l) => diff(l, &remote_man),
        None => (remote_man.entries.len(), 0, 0),
    };

    let mut c = state::load_conflict(&ctx.state, &remote.id)?.unwrap_or(Conflict {
        game: remote.id.clone(),
        detected_at: 0,
        candidates: Vec::new(),
    });
    c.game = remote.id.clone();
    c.detected_at = state::now();
    c.candidates.retain(|x| {
        x.device != cfg.device.id && x.addr != peer.addr && x.device != remote_dev
    });

    c.candidates.push(Candidate {
        device: cfg.device.id.clone(),
        label: display_label(&cfg.device.label, &cfg.device.id),
        addr: String::new(),
        root: local.root.clone(),
        vv: local.vv.clone(),
        ts: local.ts,
        files: local_man.as_ref().map(|m| m.entries.len()).unwrap_or(0),
        bytes: local_man.as_ref().map(bytes_of).unwrap_or(0),
        added: 0,
        removed: 0,
        changed: 0,
    });
    c.candidates.push(Candidate {
        device: remote_dev.to_string(),
        label: display_label(&peer.label, &peer.addr),
        addr: peer.addr.clone(),
        root: remote.root.clone(),
        vv: remote.vv.clone(),
        ts: remote.ts,
        files: remote_man.entries.len(),
        bytes: bytes_of(&remote_man),
        added,
        removed,
        changed,
    });

    state::save_conflict(&ctx.state, &remote.id, &c)?;
    Ok(())
}

fn diff(local: &Manifest, remote: &Manifest) -> (usize, usize, usize) {
    let am: BTreeMap<&str, &[String]> =
        local.entries.iter().map(|e| (e.p.as_str(), e.c.as_slice())).collect();
    let bm: BTreeMap<&str, &[String]> =
        remote.entries.iter().map(|e| (e.p.as_str(), e.c.as_slice())).collect();

    let mut added = 0;
    let mut removed = 0;
    let mut changed = 0;
    for (p, c) in bm.iter() {
        match am.get(p) {
            None => added += 1,
            Some(ac) => {
                if *ac != *c {
                    changed += 1;
                }
            }
        }
    }
    for p in am.keys() {
        if !bm.contains_key(*p) {
            removed += 1;
        }
    }
    (added, removed, changed)
}

fn pull_game(ctx: &Ctx, s: &mut TcpStream, game_id: &str, root: &str, game: &Game) -> Result<()> {
    let man = fetch_manifest(s, game_id, root)?;
    let calc = manifest::root_of(&man.entries)?;
    if calc != man.root {
        bail!("manifest root 校验失败: 期望 {} 实际 {}", man.root, calc);
    }

    let mut missing = Vec::new();
    let mut seen = HashSet::new();
    for e in &man.entries {
        for c in &e.c {
            if !ctx.cas.has(c) && seen.insert(c.clone()) {
                missing.push(c.clone());
            }
        }
    }

    for batch in missing.chunks(2048) {
        gsync_proto::write_json(
            s,
            msg::NEED_CHUNKS,
            2,
            &NeedChunks {
                game: game_id.to_string(),
                hashes: batch.iter().map(|x| x.to_string()).collect(),
            },
        )?;
        loop {
            let f = gsync_proto::read_frame(s)?;
            match f.kind {
                msg::CHUNK => {
                    if f.body.len() < 32 {
                        bail!("分块帧过短");
                    }
                    let raw = &f.body[..32];
                    let data = &f.body[32..];
                    if blake3::hash(data).as_bytes() != raw {
                        bail!("分块哈希不匹配");
                    }
                    let key = format!("blake3:{}", hex::encode(raw));
                    ctx.cas.put_raw(&key, data)?;
                }
                msg::CHUNK_END => break,
                msg::ERROR => {
                    let e: ErrorMsg = f.json()?;
                    bail!("拉取分块失败: {}", e.msg);
                }
                other => bail!("拉取分块时收到意外帧 {other}"),
            }
        }
    }

    manifest::apply(&man, &ctx.cas, Path::new(&game.path), game_id)?;
    save_manifest(ctx, &man)?;

    let mut v = state::load(&ctx.state, game_id)?;
    v.vv = man.vv.clone();
    v.versions.push(VersionRec {
        root: man.root.clone(),
        vv: man.vv.clone(),
        ts: state::now(),
        device: "remote".to_string(),
    });
    trim(&mut v, game.retain());
    state::save(&ctx.state, game_id, &v)?;

    println!("[{}] 已应用远端版本 root={}", game_id, short(&man.root));
    Ok(())
}

// ---------------------------------------------------------------------------
// 人工选择
// ---------------------------------------------------------------------------

pub fn apply_resolutions(ctx: &Ctx) -> Result<()> {
    let cfg = ctx.cfg();
    let games: Vec<(String, Game)> = cfg
        .games
        .iter()
        .filter(|(_, g)| g.enabled)
        .map(|(k, g)| (k.clone(), g.clone()))
        .collect();

    for (id, game) in games {
        let res = match state::load_resolution(&ctx.state, &id)? {
            Some(r) => r,
            None => continue,
        };
        if let Err(e) = do_resolve(ctx, &id, &game, &res) {
            eprintln!("[{id}] 应用选择失败（稍后重试）: {e:#}");
        }
    }
    Ok(())
}

fn do_resolve(ctx: &Ctx, id: &str, game: &Game, res: &Resolution) -> Result<()> {
    let cfg = ctx.cfg();
    let local = game_state(ctx, id)?;
    let conflict = state::load_conflict(&ctx.state, id)?;

    let mut merged = local.vv.clone();
    if let Some(c) = &conflict {
        for cand in &c.candidates {
            merged = state::merge_vv(&merged, &cand.vv);
        }
    }
    merged = state::merge_vv(&merged, &res.vv);

    if res.choose != cfg.device.id {
        let addr = cfg
            .peers
            .iter()
            .find(|p| p.id == res.choose)
            .map(|p| p.addr.clone())
            .or_else(|| {
                conflict.as_ref().and_then(|c| {
                    c.candidates
                        .iter()
                        .find(|x| x.device == res.choose)
                        .map(|x| x.addr.clone())
                })
            })
            .filter(|a| !a.is_empty())
            .ok_or_else(|| anyhow!("找不到设备 {} 的地址", res.choose))?;

        let mut s = connect_peer(&addr)?;
        handshake(ctx, &mut s)?;
        pull_game(ctx, &mut s, id, &res.root, game)?;
    }

    let mut v = state::load(&ctx.state, id)?;
    v.vv = merged;
    {
        let slot = v.vv.entry(cfg.device.id.clone()).or_insert(0);
        *slot += 1;
    }
    let root = v.versions.last().map(|r| r.root.clone()).unwrap_or_default();
    v.versions.push(VersionRec {
        root,
        vv: v.vv.clone(),
        ts: state::now(),
        device: cfg.device.id.clone(),
    });
    trim(&mut v, game.retain());
    state::save(&ctx.state, id, &v)?;

    state::clear_conflict(&ctx.state, id)?;
    state::clear_resolution(&ctx.state, id)?;
    println!("[{id}] 已按选择收敛（{}），冲突已解除", res.choose);
    Ok(())
}

// ---------------------------------------------------------------------------
// Entry points
// ---------------------------------------------------------------------------

pub fn run_once(ctx: &Ctx) -> Result<()> {
    // 暂停期间不做任何提交/拉取，周期任务与手动同步都直接跳过。
    if ctx.cfg().paused {
        return Ok(());
    }
    let _guard = match ctx.gate.try_lock() {
        Ok(g) => g,
        Err(_) => {
            eprintln!("同步正在进行，跳过本次触发");
            return Ok(());
        }
    };

    apply_resolutions(ctx)?;

    let cfg = ctx.cfg();
    let games: Vec<(String, Game)> = cfg
        .games
        .iter()
        .filter(|(_, g)| g.enabled)
        .map(|(k, g)| (k.clone(), g.clone()))
        .collect();

    for (id, game) in &games {
        if let Err(e) = commit_local(ctx, id, game) {
            eprintln!("[{id}] 提交失败: {e:#}");
        }
    }

    for peer in cfg.peers.clone() {
        if let Err(e) = pull_peer(ctx, &peer) {
            eprintln!("与 {} 同步失败: {e:#}", display_label(&peer.label, &peer.addr));
        }
    }
    Ok(())
}

pub fn spawn_sync(ctx: &Ctx) {
    let c = ctx.clone();
    std::thread::spawn(move || {
        if let Err(e) = run_once(&c) {
            eprintln!("后台同步失败: {e:#}");
        }
    });
}

pub fn daemon(ctx: &Ctx, interval_secs: u64) -> Result<()> {
    let c = ctx.clone();
    std::thread::spawn(move || {
        if let Err(e) = serve(&c) {
            eprintln!("监听线程退出: {e:#}");
        }
    });
    let cu = ctx.clone();
    std::thread::spawn(move || {
        if let Err(e) = crate::ui::serve_ui(&cu, UI_PORT) {
            eprintln!("配置页退出: {e:#}");
        }
    });
    crate::discover::spawn(ctx);
    loop {
        if let Err(e) = run_once(ctx) {
            eprintln!("同步轮次失败: {e:#}");
        }
        std::thread::sleep(Duration::from_secs(interval_secs.max(5)));
    }
}
