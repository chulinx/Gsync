//! Gsync wire protocol v1.
//!
//! Frame layout:
//! ```text
//! u32 len      // len of (type + flags + req_id + body), little endian
//! u8  type
//! u8  flags    // bit0 = encrypted body
//! u32 req_id
//! body[len-6]
//! ```
//! Bodies are UTF-8 JSON except `CHUNK`, which is raw binary.

use serde::de::DeserializeOwned;
use serde::{Deserialize, Serialize};
use std::collections::BTreeMap;
use std::io::{self, Read, Write};

pub const PROTO: u8 = 1;
pub const MAX_FRAME: u32 = 16 * 1024 * 1024;
const HEADER_LEN: u32 = 6;

pub mod msg {
    pub const HELLO: u8 = 0x01;
    pub const HELLO_ACK: u8 = 0x02;
    pub const AUTH_CHALLENGE: u8 = 0x03;
    pub const AUTH_RESPONSE: u8 = 0x04;
    pub const SYNC_STATE: u8 = 0x10;
    pub const GET_MANIFEST: u8 = 0x11;
    pub const MANIFEST: u8 = 0x12;
    pub const NEED_CHUNKS: u8 = 0x13;
    pub const CHUNK: u8 = 0x14;
    pub const CHUNK_END: u8 = 0x15;
    pub const COMMIT: u8 = 0x16;
    pub const ERROR: u8 = 0x20;
    pub const PING: u8 = 0x21;
    pub const PONG: u8 = 0x22;
}

#[derive(Debug)]
pub struct Frame {
    pub kind: u8,
    pub flags: u8,
    pub req_id: u32,
    pub body: Vec<u8>,
}

impl Frame {
    pub fn json<T: DeserializeOwned>(&self) -> Result<T, serde_json::Error> {
        serde_json::from_slice(&self.body)
    }
}

pub fn write_frame<W: Write + ?Sized>(w: &mut W, kind: u8, req_id: u32, body: &[u8]) -> io::Result<()> {
    let len = HEADER_LEN + body.len() as u32;
    if len > MAX_FRAME {
        return Err(io::Error::new(io::ErrorKind::InvalidInput, "frame too large"));
    }
    let mut buf = Vec::with_capacity(4 + len as usize);
    buf.extend_from_slice(&len.to_le_bytes());
    buf.push(kind);
    buf.push(0);
    buf.extend_from_slice(&req_id.to_le_bytes());
    buf.extend_from_slice(body);
    w.write_all(&buf)?;
    w.flush()
}

pub fn write_json<W: Write + ?Sized, T: Serialize>(
    w: &mut W,
    kind: u8,
    req_id: u32,
    value: &T,
) -> io::Result<()> {
    let body = serde_json::to_vec(value)
        .map_err(|e| io::Error::new(io::ErrorKind::InvalidData, e))?;
    write_frame(w, kind, req_id, &body)
}

pub fn read_frame<R: Read + ?Sized>(r: &mut R) -> io::Result<Frame> {
    let mut len_buf = [0u8; 4];
    r.read_exact(&mut len_buf)?;
    let len = u32::from_le_bytes(len_buf);
    if len < HEADER_LEN || len > MAX_FRAME {
        return Err(io::Error::new(io::ErrorKind::InvalidData, "bad frame length"));
    }
    let mut buf = vec![0u8; len as usize];
    r.read_exact(&mut buf)?;
    let kind = buf[0];
    let flags = buf[1];
    let req_id = u32::from_le_bytes([buf[2], buf[3], buf[4], buf[5]]);
    Ok(Frame { kind, flags, req_id, body: buf[6..].to_vec() })
}

// ---------------------------------------------------------------------------
// Payload types
// ---------------------------------------------------------------------------

pub type Vv = BTreeMap<String, u64>;

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct Hello {
    pub proto: u8,
    pub device: String,
    pub pubkey: String,
    pub platform: String,
    pub caps: Vec<String>,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct GameState {
    pub id: String,
    /// 对端的显示名，仅用于提示「发现远程存档」。
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub name: Option<String>,
    pub vv: Vv,
    pub root: String,
    /// 仅用于展示，不参与任何新旧判定。
    #[serde(default)]
    pub ts: u64,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct SyncState {
    pub games: Vec<GameState>,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct Entry {
    pub p: String,
    pub s: u64,
    pub c: Vec<String>,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct Manifest {
    pub game: String,
    pub root: String,
    pub vv: Vv,
    pub entries: Vec<Entry>,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct GetManifest {
    pub game: String,
    pub root: String,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct NeedChunks {
    pub game: String,
    pub hashes: Vec<String>,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct ChunkEnd {
    pub game: String,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct Commit {
    pub game: String,
    pub vv: Vv,
    pub root: String,
    pub sig: String,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct ErrorMsg {
    pub code: String,
    pub msg: String,
    pub retry: bool,
}

impl ErrorMsg {
    pub fn new(code: &str, msg: impl Into<String>) -> Self {
        Self { code: code.to_string(), msg: msg.into(), retry: false }
    }
}

// ---------------------------------------------------------------------------
// Version vector relations
// ---------------------------------------------------------------------------

#[derive(Debug, PartialEq, Eq)]
pub enum Rel {
    Equal,
    /// First argument strictly dominates the second.
    Dominates,
    /// First argument is strictly dominated by the second.
    Dominated,
    Concurrent,
}

pub fn relate(a: &Vv, b: &Vv) -> Rel {
    let mut a_gt = false;
    let mut b_gt = false;
    for (k, &av) in a {
        let bv = b.get(k).copied().unwrap_or(0);
        match av.cmp(&bv) {
            std::cmp::Ordering::Greater => a_gt = true,
            std::cmp::Ordering::Less => b_gt = true,
            std::cmp::Ordering::Equal => {}
        }
    }
    for (k, &bv) in b {
        if !a.contains_key(k) && bv > 0 {
            b_gt = true;
        }
    }
    match (a_gt, b_gt) {
        (true, true) => Rel::Concurrent,
        (true, false) => Rel::Dominates,
        (false, true) => Rel::Dominated,
        (false, false) => Rel::Equal,
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn vv(pairs: &[(&str, u64)]) -> Vv {
        pairs.iter().map(|(k, v)| (k.to_string(), *v)).collect()
    }

    #[test]
    fn relate_cases() {
        let a = vv(&[("x", 2)]);
        let b = vv(&[("x", 1)]);
        assert_eq!(relate(&a, &b), Rel::Dominates);
        assert_eq!(relate(&b, &a), Rel::Dominated);
        assert_eq!(relate(&a, &a), Rel::Equal);
        let c = vv(&[("y", 1)]);
        assert_eq!(relate(&a, &c), Rel::Concurrent);
        assert_eq!(relate(&vv(&[]), &c), Rel::Dominated);
    }

    #[test]
    fn frame_roundtrip() {
        let mut buf = Vec::new();
        write_frame(&mut buf, msg::PING, 7, b"abc").unwrap();
        let f = read_frame(&mut &buf[..]).unwrap();
        assert_eq!(f.kind, msg::PING);
        assert_eq!(f.req_id, 7);
        assert_eq!(f.body, b"abc");
    }
}
