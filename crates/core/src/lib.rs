pub mod cas;
pub mod chunker;
pub mod config;
pub mod discover;
pub mod manifest;
pub mod state;
pub mod sync;
pub mod ui;

/// 把任意字符串收敛成可用作目录名的形式。
pub fn safe_name(s: &str) -> String {
    s.chars()
        .map(|c| if c.is_ascii_alphanumeric() || c == '-' || c == '_' || c == '.' { c } else { '_' })
        .collect()
}
