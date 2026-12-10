use crate::config::Peer;
use crate::sync::Ctx;
use gsync_proto::PROTO;
use if_addrs::IfAddr;
use std::net::{IpAddr, Ipv4Addr, SocketAddr, UdpSocket};
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::Arc;
use std::time::Duration;

pub const DISCOVERY_PORT: u16 = 47111;
const MAGIC: &[u8; 7] = b"GSYNC1\0";

/// 启动广播与监听两个后台线程。
pub fn spawn(ctx: &Ctx) {
    spawn_until(ctx, Arc::new(AtomicBool::new(false)));
}

/// 可被 stop 标志中断的发现线程。
pub fn spawn_until(ctx: &Ctx, stop: Arc<AtomicBool>) {
    let c = ctx.clone();
    let s = stop.clone();
    std::thread::spawn(move || announce_loop(&c, &s));
    let c = ctx.clone();
    std::thread::spawn(move || listen_loop(&c, &stop));
}

fn packet(device: &str, port: u16, label: &str, platform: &str) -> Vec<u8> {
    let mut v = Vec::with_capacity(64);
    v.extend_from_slice(MAGIC);
    let mut id = [b'?'; 16];
    for (i, b) in device.as_bytes().iter().take(16).enumerate() {
        id[i] = *b;
    }
    v.extend_from_slice(&id);
    v.push(PROTO);
    v.extend_from_slice(&(port as u32).to_le_bytes());
    let lb = label.as_bytes();
    let n = lb.len().min(48) as u8;
    v.push(n);
    v.extend_from_slice(&lb[..n as usize]);
    let pb = platform.as_bytes();
    let m = pb.len().min(16) as u8;
    v.push(m);
    v.extend_from_slice(&pb[..m as usize]);
    v
}

/// 返回 (device_id, port, label, platform)。旧版 28 字节报文没有名称，按空字符串处理。
fn parse(buf: &[u8]) -> Option<(String, u16, String, String)> {
    if buf.len() < 28 || &buf[0..7] != MAGIC || buf[23] != PROTO {
        return None;
    }
    let id = std::str::from_utf8(&buf[7..23]).ok()?.trim().to_string();
    let port = u32::from_le_bytes([buf[24], buf[25], buf[26], buf[27]]);
    if id.is_empty() || port == 0 || port > u16::MAX as u32 {
        return None;
    }

    let mut label = String::new();
    let mut platform = String::new();
    let mut i = 28;
    for (slot, max) in [(&mut label, 48usize), (&mut platform, 16usize)] {
        if buf.len() <= i {
            break;
        }
        let n = buf[i] as usize;
        i += 1;
        if n > max || buf.len() < i + n {
            break;
        }
        *slot = String::from_utf8_lossy(&buf[i..i + n]).to_string();
        i += n;
    }
    Some((id, port as u16, label, platform))
}

fn local_port(listen: &str) -> Option<u16> {
    listen.rsplit(':').next()?.parse().ok()
}

/// 本机所有非回环的 IPv4 地址与掩码。
fn local_v4() -> Vec<(Ipv4Addr, Ipv4Addr)> {
    let mut out = Vec::new();
    if let Ok(ifaces) = if_addrs::get_if_addrs() {
        for i in ifaces {
            if let IfAddr::V4(v4) = i.addr {
                if v4.ip.is_loopback() {
                    continue;
                }
                out.push((v4.ip, v4.netmask));
            }
        }
    }
    out
}

/// 广播目标：全局广播 + 每个网段的定向广播。
/// 部分路由器会丢弃无线客户端之间的全局广播，定向广播通常还能过。
fn broadcast_targets() -> Vec<Ipv4Addr> {
    let mut out = vec![Ipv4Addr::BROADCAST, Ipv4Addr::LOCALHOST];
    for (ip, mask) in local_v4() {
        let ipb = u32::from(ip);
        let mb = u32::from(mask);
        let b = Ipv4Addr::from(ipb | !mb);
        if b != Ipv4Addr::BROADCAST && !out.contains(&b) {
            out.push(b);
        }
    }
    out
}

/// /24 网段内的单播扫描目标。广播被过滤时靠它兜底。
fn sweep_targets() -> Vec<Ipv4Addr> {
    let mut out = Vec::new();
    for (ip, mask) in local_v4() {
        if mask != Ipv4Addr::new(255, 255, 255, 0) {
            continue;
        }
        let [a, b, c, _] = ip.octets();
        for h in 1..=254u8 {
            let dst = Ipv4Addr::new(a, b, c, h);
            if dst != ip {
                out.push(dst);
            }
        }
    }
    out
}

fn announce_loop(ctx: &Ctx, stop: &AtomicBool) {
    let sock = match UdpSocket::bind("0.0.0.0:0") {
        Ok(s) => s,
        Err(e) => {
            eprintln!("发现广播初始化失败: {e}");
            return;
        }
    };
    let _ = sock.set_broadcast(true);
    let mut round: u64 = 0;
    while !stop.load(Ordering::Relaxed) {
        let cfg = ctx.cfg();
        if cfg.network.discovery {
            if let Some(port) = cfg.network.listen.as_deref().and_then(local_port) {
                let pkt = packet(&cfg.device.id, port, &cfg.device.label, &cfg.platform());
                for dst in broadcast_targets() {
                    let _ = sock.send_to(&pkt, SocketAddr::new(IpAddr::V4(dst), DISCOVERY_PORT));
                }
                // 每 10 秒做一次单播扫描：有些 AP 会丢弃客户端之间的广播。
                if round % 2 == 1 {
                    for dst in sweep_targets() {
                        let _ = sock.send_to(&pkt, SocketAddr::new(IpAddr::V4(dst), DISCOVERY_PORT));
                    }
                }
            }
        }
        round = round.wrapping_add(1);
        std::thread::sleep(Duration::from_secs(5));
    }
}

fn listen_loop(ctx: &Ctx, stop: &AtomicBool) {
    let sock = match UdpSocket::bind(("0.0.0.0", DISCOVERY_PORT)) {
        Ok(s) => s,
        Err(e) => {
            eprintln!("设备发现端口 {DISCOVERY_PORT} 监听失败: {e}");
            return;
        }
    };
    let _ = sock.set_read_timeout(Some(Duration::from_millis(500)));
    let mut buf = [0u8; 128];
    while !stop.load(Ordering::Relaxed) {
        let (n, from) = match sock.recv_from(&mut buf) {
            Ok(v) => v,
            Err(_) => continue,
        };
        let (device, port, label, platform) = match parse(&buf[..n]) {
            Some(v) => v,
            None => continue,
        };
        let cfg = ctx.cfg();
        if device == cfg.device.id || cfg.ignored.contains(&device) {
            continue;
        }
        let addr = format!("{}:{}", from.ip(), port);

        // 先回一个单播，保证对端即使收不到我们的广播也能发现本机。
        if let Some(own_port) = cfg.network.listen.as_deref().and_then(local_port) {
            let reply = packet(&cfg.device.id, own_port, &cfg.device.label, &cfg.platform());
            let _ = sock.send_to(&reply, SocketAddr::new(from.ip(), DISCOVERY_PORT));
        }

        if let Some(p) = cfg.peers.iter().find(|p| p.id == device || p.addr == addr) {
            // 自动发现的设备跟随对端改名；手动添加的只补空字段。
            let needs = if p.auto {
                p.label != label || p.platform != platform
            } else {
                (p.label.is_empty() && !label.is_empty())
                    || (p.platform.is_empty() && !platform.is_empty())
            };
            if needs {
                let dev = device.clone();
                let ad = addr.clone();
                let lb = label.clone();
                let pf = platform.clone();
                let _ = ctx.update(|c| {
                    if let Some(p) = c.peers.iter_mut().find(|p| p.id == dev || p.addr == ad) {
                        if p.auto || p.label.is_empty() {
                            p.label = lb.clone();
                        }
                        if p.auto || p.platform.is_empty() {
                            p.platform = pf.clone();
                        }
                    }
                });
            }
            continue;
        }

        let dev = device.clone();
        let ad = addr.clone();
        let lb = label.clone();
        let pf = platform.clone();
        if ctx
            .update(|c| {
                if !c.peers.iter().any(|p| p.id == dev || p.addr == ad) {
                    c.peers.push(Peer {
                        id: dev.clone(),
                        label: lb.clone(),
                        platform: pf.clone(),
                        addr: ad.clone(),
                        auto: true,
                    });
                }
            })
            .is_ok()
        {
            println!("自动发现设备 {device} ({label}) @ {addr}");
        }
    }
}
