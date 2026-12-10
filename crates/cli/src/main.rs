use anyhow::{bail, Result};
use gsync_core::config::{default_config_path, Config};
use gsync_core::sync::{self, Ctx};
use gsync_core::{manifest, state};
use std::path::{Path, PathBuf};
use std::process::ExitCode;
use std::time::Duration;

fn main() -> ExitCode {
    match run() {
        Ok(()) => ExitCode::SUCCESS,
        Err(e) => {
            eprintln!("错误: {e:#}");
            ExitCode::FAILURE
        }
    }
}

fn run() -> Result<()> {
    let args: Vec<String> = std::env::args().skip(1).collect();
    let mut config: Option<String> = None;
    let mut cmd: Option<String> = None;
    let mut interval: u64 = 30;
    // 桌面原生外壳会自己承载配置页，用 --no-open / GSYNC_NO_BROWSER=1 禁止再拉起浏览器。
    let mut no_open = std::env::var("GSYNC_NO_BROWSER").as_deref() == Ok("1");

    let mut i = 0;
    while i < args.len() {
        match args[i].as_str() {
            "--config" | "-c" => {
                i += 1;
                config = args.get(i).cloned();
            }
            "--interval" => {
                i += 1;
                interval = args.get(i).and_then(|s| s.parse().ok()).unwrap_or(30);
            }
            "--no-open" => no_open = true,
            "-h" | "--help" => {
                print_usage();
                return Ok(());
            }
            s if s.starts_with('-') => bail!("未知参数: {s}"),
            s => cmd = Some(s.to_string()),
        }
        i += 1;
    }

    let cfg_path = config.map(PathBuf::from).unwrap_or_else(default_config_path);
    let cfg = Config::load_or_init(&cfg_path)?;
    let ctx = Ctx::new(cfg_path, cfg)?;

    // 设备名跟随系统：改了电脑名称后重启即生效。
    if let Some(name) = gsync_core::config::os_label() {
        if ctx.cfg().device.label != name {
            let _ = ctx.update(|c| c.device.label = name);
        }
    }

    match cmd.as_deref() {
        None | Some("app") => app_mode(&ctx, no_open),
        Some("daemon") => sync::daemon(&ctx, interval),
        Some("once") => sync::run_once(&ctx),
        Some("scan") => scan(&ctx),
        Some("status") => status(&ctx),
        Some("serve") => sync::serve(&ctx),
        Some("ui") => gsync_core::ui::serve_ui(&ctx, sync::UI_PORT),
        Some(other) => bail!("未知命令: {other}\n{}", usage()),
    }
}

fn usage() -> &'static str {
    "用法: gsync [--config <path>] [app|daemon|once|scan|status|serve|ui] [--interval 秒]"
}

fn print_usage() {
    println!("{}", usage());
    println!("  不带参数    启动服务并打开配置页（推荐）");
    println!("  daemon      监听 + 配置页 + 周期同步");
    println!("  once        提交本地快照并从所有对端拉取");
    println!("  scan        只扫描本地路径并打印 manifest 摘要");
    println!("  status      打印本地版本历史");
    println!("  serve       只监听");
    println!("  ui          只启动配置页 http://127.0.0.1:47120");
}

fn app_mode(ctx: &Ctx, no_open: bool) -> Result<()> {
    let url = format!("http://127.0.0.1:{}", sync::UI_PORT);
    if ui_alive(sync::UI_PORT) {
        if !no_open {
            open_browser(&url);
        }
        return Ok(());
    }

    // 把同步服务放到独立进程里跑，让 .app 本体尽快退出。
    // 否则 Finder 会把这个没有主循环的后台进程当成“没有响应”。
    let exe = std::env::current_exe()?;
    let mut cmd = std::process::Command::new(exe);
    cmd.arg("--config")
        .arg(ctx.config_path())
        .arg("daemon")
        .stdin(std::process::Stdio::null())
        .stdout(std::process::Stdio::null())
        .stderr(std::process::Stdio::null());
    match cmd.spawn() {
        Ok(_child) => {
            for _ in 0..50 {
                if ui_alive(sync::UI_PORT) {
                    break;
                }
                std::thread::sleep(Duration::from_millis(100));
            }
            println!("配置页: {url}");
            if !no_open {
                open_browser(&url);
            }
            Ok(())
        }
        Err(e) => {
            eprintln!("后台进程启动失败，改为前台运行: {e}");
            let u = url.clone();
            if !no_open {
                std::thread::spawn(move || {
                    std::thread::sleep(Duration::from_millis(700));
                    open_browser(&u);
                });
            }
            println!("配置页: {url}");
            sync::daemon(ctx, 30)
        }
    }
}

fn ui_alive(port: u16) -> bool {
    let addr = match format!("127.0.0.1:{port}").parse() {
        Ok(a) => a,
        Err(_) => return false,
    };
    std::net::TcpStream::connect_timeout(&addr, Duration::from_millis(300)).is_ok()
}

fn open_browser(url: &str) {
    #[cfg(target_os = "macos")]
    {
        let _ = std::process::Command::new("open").arg(url).spawn();
    }
    #[cfg(target_os = "windows")]
    {
        let _ = std::process::Command::new("cmd").args(["/C", "start", "", url]).spawn();
    }
    #[cfg(all(unix, not(target_os = "macos")))]
    {
        let _ = std::process::Command::new("xdg-open").arg(url).spawn();
    }
}

fn scan(ctx: &Ctx) -> Result<()> {
    let cfg = ctx.cfg();
    let mut found = false;
    for (id, game) in &cfg.games {
        if !game.enabled {
            continue;
        }
        found = true;
        let path = Path::new(&game.path);
        if !path.exists() {
            println!("[{id}] 路径不存在: {}", game.path);
            continue;
        }
        if let Err(e) = cfg.validate_game_path(id, game) {
            println!("[{id}] 配置无效: {e}");
            continue;
        }
        let entries = manifest::build(path, &ctx.cas)?;
        let root = manifest::root_of(&entries)?;
        let total: u64 = entries.iter().map(|e| e.s).sum();
        let v = state::load(&ctx.state, id)?;
        println!("[{id}] {} 个文件, {} 字节, root={}, vv={:?}", entries.len(), total, root, v.vv);
    }
    if !found {
        println!("还没有配置游戏");
    }
    Ok(())
}

fn status(ctx: &Ctx) -> Result<()> {
    let cfg = ctx.cfg();
    println!("device: {} ({})", cfg.device.id, cfg.platform());
    println!("config: {}", ctx.config_path().display());
    println!("state:  {}", ctx.state.display());
    for (id, game) in &cfg.games {
        let v = state::load(&ctx.state, id)?;
        println!("\n[{id}] {} -> {}", game.name.clone().unwrap_or_default(), game.path);
        println!("  vv: {:?}", v.vv);
        if v.versions.is_empty() {
            println!("  (无版本)");
        }
        for rec in v.versions.iter().rev().take(5) {
            println!("  {}  root={}  device={}", rec.ts, rec.root, rec.device);
        }
    }
    Ok(())
}
