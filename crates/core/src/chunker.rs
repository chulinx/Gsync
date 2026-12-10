//! 确定性内容分块器。
//!
//! 参数固定为 min 16 KiB / avg 64 KiB / max 256 KiB。gear 表由 BLAKE3 派生，
//! 因此 C / Kotlin / Rust 实现可以用同样的方式重建同一张表：
//!
//! ```text
//! gear[i] = u64le( BLAKE3("gsync-fastcdc-v1" || [i])[0..8] )
//! ```

use std::sync::OnceLock;

pub const MIN: usize = 16 * 1024;
pub const MAX: usize = 256 * 1024;
const MASK_BITS: u32 = 16;

fn table() -> &'static [u64; 256] {
    static TABLE: OnceLock<[u64; 256]> = OnceLock::new();
    TABLE.get_or_init(|| {
        let mut t = [0u64; 256];
        for (i, slot) in t.iter_mut().enumerate() {
            let mut h = blake3::Hasher::new();
            h.update(b"gsync-fastcdc-v1");
            h.update(&[i as u8]);
            let digest = h.finalize();
            let mut b = [0u8; 8];
            b.copy_from_slice(&digest.as_bytes()[0..8]);
            *slot = u64::from_le_bytes(b);
        }
        t
    })
}

/// 返回分块边界（每块的结束偏移），最后一向是 data.len()。
pub fn boundaries(data: &[u8]) -> Vec<usize> {
    let t = table();
    let mask = (1u64 << MASK_BITS) - 1;
    let mut out = Vec::new();
    let mut start = 0usize;
    let mut h = 0u64;

    for i in 0..data.len() {
        if i - start >= MAX {
            out.push(i);
            start = i;
            h = 0;
            continue;
        }
        h = (h << 1).wrapping_add(t[data[i] as usize]);
        if i + 1 - start >= MIN && (h & mask) == 0 {
            out.push(i + 1);
            start = i + 1;
            h = 0;
        }
    }
    if start < data.len() {
        out.push(data.len());
    }
    out
}

pub fn chunks(data: &[u8]) -> Vec<&[u8]> {
    let mut out = Vec::new();
    let mut prev = 0usize;
    for end in boundaries(data) {
        out.push(&data[prev..end]);
        prev = end;
    }
    out
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn boundaries_cover_whole_input() {
        let data: Vec<u8> = (0..300_000).map(|i| (i * 7 % 251) as u8).collect();
        let b = boundaries(&data);
        assert_eq!(*b.last().unwrap(), data.len());
        let mut prev = 0;
        for end in b {
            let len = end - prev;
            assert!(len <= MAX);
            prev = end;
        }
    }

    #[test]
    fn empty_input_has_no_chunks() {
        assert!(chunks(&[]).is_empty());
    }

    #[test]
    fn deterministic_across_calls() {
        let data: Vec<u8> = (0..100_000).map(|i| (i % 97) as u8).collect();
        assert_eq!(boundaries(&data), boundaries(&data));
    }
}
