//! Minimal ZIP writer/reader for the single `system` save.
//!
//! Only the subset used by MHGU cloud saves is implemented, with explicit
//! bounds, size and CRC checks. No ZIP64, encryption, symlinks or path
//! traversal.

use std::collections::HashSet;
use std::io::{Read, Write};

use flate2::write::DeflateEncoder;
use flate2::Compression;

use crate::{Error, Result, MAX_ZIP, SAVE_SIZE};

const MAX_ENTRIES: usize = 128;
const MAX_UNCOMPRESSED: u64 = 32 * 1024 * 1024;

const SIG_LOCAL: u32 = 0x0403_4b50;
const SIG_CENTRAL: u32 = 0x0201_4b50;
const SIG_EOCD: u32 = 0x0605_4b50;

const SYSTEM_NAMES: [&str; 2] = ["system", "0100770008DD8000/system"];
const BACKUP_NAMES: [&str; 2] = ["system_backup", "0100770008DD8000/system_backup"];

/// Pack `data` as a ZIP containing exactly one entry named `system`.
pub fn pack_system(data: &[u8]) -> Result<Vec<u8>> {
    if data.len() > u32::MAX as usize {
        return Err(Error("存档过大，无法打包。".into()));
    }

    let crc = crc32fast::hash(data);
    let mut encoder = DeflateEncoder::new(Vec::new(), Compression::default());
    encoder
        .write_all(data)
        .map_err(|e| Error(format!("无法压缩存档：{e}")))?;
    let compressed = encoder
        .finish()
        .map_err(|e| Error(format!("无法压缩存档：{e}")))?;
    let (method, compressed) = if compressed.len() < data.len() {
        (8u16, Some(compressed))
    } else {
        (0u16, None)
    };
    let payload = compressed.as_deref().unwrap_or(data);

    let name = b"system";
    let (time, date) = dos_datetime();

    let mut out = Vec::with_capacity(payload.len() + 256);
    push_u32(&mut out, SIG_LOCAL);
    push_u16(&mut out, 20); // version needed
    push_u16(&mut out, 0); // flags
    push_u16(&mut out, method);
    push_u16(&mut out, time);
    push_u16(&mut out, date);
    push_u32(&mut out, crc);
    push_u32(&mut out, payload.len() as u32);
    push_u32(&mut out, data.len() as u32);
    push_u16(&mut out, name.len() as u16);
    push_u16(&mut out, 0); // extra length
    out.extend_from_slice(name);
    out.extend_from_slice(payload);

    let central_offset = out.len() as u32;
    push_u32(&mut out, SIG_CENTRAL);
    push_u16(&mut out, 20); // version made by
    push_u16(&mut out, 20); // version needed
    push_u16(&mut out, 0); // flags
    push_u16(&mut out, method);
    push_u16(&mut out, time);
    push_u16(&mut out, date);
    push_u32(&mut out, crc);
    push_u32(&mut out, payload.len() as u32);
    push_u32(&mut out, data.len() as u32);
    push_u16(&mut out, name.len() as u16);
    push_u16(&mut out, 0); // extra
    push_u16(&mut out, 0); // comment
    push_u16(&mut out, 0); // disk
    push_u16(&mut out, 0); // internal attrs
    push_u32(&mut out, 0); // external attrs
    push_u32(&mut out, 0); // local header offset
    out.extend_from_slice(name);

    let central_size = out.len() as u32 - central_offset;
    push_u32(&mut out, SIG_EOCD);
    push_u16(&mut out, 0); // disk
    push_u16(&mut out, 0); // central directory disk
    push_u16(&mut out, 1); // entries on disk
    push_u16(&mut out, 1); // total entries
    push_u32(&mut out, central_size);
    push_u32(&mut out, central_offset);
    push_u16(&mut out, 0); // comment length

    Ok(out)
}

/// Extract the single `system` entry from a downloaded ZIP.
///
/// Accepts both the PC layout (`system`) and the Switch folder layout used by
/// the Android port (`0100770008DD8000/system`). CRC and declared size are
/// verified; the caller validates the save itself.
pub fn extract_system(data: &[u8]) -> Result<Vec<u8>> {
    if data.len() > MAX_ZIP {
        return Err(Error("ZIP 超过 16 MB 限制。".into()));
    }
    if data.len() < 22 {
        return Err(Error("不是有效的 ZIP 文件。".into()));
    }

    let eocd = find_eocd(data)?;
    let disk = u16_at(data, eocd + 4).ok_or_else(bad_zip)?;
    let central_disk = u16_at(data, eocd + 6).ok_or_else(bad_zip)?;
    let entries_disk = u16_at(data, eocd + 8).ok_or_else(bad_zip)?;
    let entries = u16_at(data, eocd + 10).ok_or_else(bad_zip)?;
    let central_size = u32_at(data, eocd + 12).ok_or_else(bad_zip)? as usize;
    let central_offset = u32_at(data, eocd + 16).ok_or_else(bad_zip)? as usize;

    if disk != 0 || central_disk != 0 || entries_disk != entries {
        return Err(Error("不支持多卷 ZIP。".into()));
    }
    if entries == 0 {
        return Err(Error("ZIP 中没有文件。".into()));
    }
    if entries as usize > MAX_ENTRIES {
        return Err(Error("ZIP 文件数量过多。".into()));
    }
    let central_end = central_offset
        .checked_add(central_size)
        .ok_or_else(bad_zip)?;
    if central_offset > eocd || central_end > eocd {
        return Err(Error("ZIP 目录位置无效。".into()));
    }

    let mut pos = central_offset;
    let mut system: Option<Vec<u8>> = None;
    let mut names: HashSet<String> = HashSet::new();
    let mut system_count = 0usize;

    for _ in 0..entries {
        if pos + 46 > central_end {
            return Err(Error("ZIP 目录被截断。".into()));
        }
        if u32_at(data, pos) != Some(SIG_CENTRAL) {
            return Err(Error("ZIP 目录格式不正确。".into()));
        }
        let flags = u16_at(data, pos + 8).ok_or_else(bad_zip)?;
        let method = u16_at(data, pos + 10).ok_or_else(bad_zip)?;
        let crc = u32_at(data, pos + 16).ok_or_else(bad_zip)?;
        let compressed_size = u32_at(data, pos + 20).ok_or_else(bad_zip)? as u64;
        let uncompressed_size = u32_at(data, pos + 24).ok_or_else(bad_zip)? as u64;
        let name_len = u16_at(data, pos + 28).ok_or_else(bad_zip)? as usize;
        let extra_len = u16_at(data, pos + 30).ok_or_else(bad_zip)? as usize;
        let comment_len = u16_at(data, pos + 32).ok_or_else(bad_zip)? as usize;
        let local_offset = u32_at(data, pos + 42).ok_or_else(bad_zip)? as u64;

        if flags & 0x1 != 0 || flags & 0x40 != 0 {
            return Err(Error("ZIP 使用了不支持的加密格式。".into()));
        }
        if compressed_size == u32::MAX as u64
            || uncompressed_size == u32::MAX as u64
            || local_offset == u32::MAX as u64
        {
            return Err(Error("不支持 ZIP64 格式。".into()));
        }
        if method != 0 && method != 8 {
            return Err(Error("ZIP 使用了不支持的压缩方式。".into()));
        }

        let name_start = pos + 46;
        let name_end = name_start.checked_add(name_len).ok_or_else(bad_zip)?;
        let next = name_end
            .checked_add(extra_len)
            .and_then(|v| v.checked_add(comment_len))
            .ok_or_else(bad_zip)?;
        if name_end > central_end || next > central_end {
            return Err(Error("ZIP 目录被截断。".into()));
        }
        let name = std::str::from_utf8(&data[name_start..name_end])
            .map_err(|_| Error("ZIP 包含无效文件名。".into()))?;
        let safe_name = normalize_name(name)?;
        if !names.insert(safe_name.clone()) {
            return Err(Error("ZIP 包含重复文件。".into()));
        }
        pos = next;

        let is_directory = safe_name.ends_with('/');
        if is_directory {
            continue;
        }
        let wanted = SYSTEM_NAMES.contains(&safe_name.as_str());
        let backup = BACKUP_NAMES.contains(&safe_name.as_str());
        if wanted {
            system_count += 1;
            if system_count > 1 {
                return Err(Error("ZIP 包含多个 system，请只保留一个存档。".into()));
            }
        } else if !backup {
            return Err(Error("ZIP 格式不正确，应只包含 system 存档。".into()));
        }

        let bytes = read_entry(
            data,
            local_offset as usize,
            &data[name_start..name_end],
            method,
            compressed_size,
            uncompressed_size,
            crc,
            central_offset,
            wanted,
        )?;
        if wanted {
            system = Some(bytes);
        }
    }

    if pos != central_end {
        return Err(Error("ZIP 目录格式不正确。".into()));
    }
    system.ok_or_else(|| Error("ZIP 中没有 system 存档。".into()))
}

#[allow(clippy::too_many_arguments)]
fn read_entry(
    data: &[u8],
    local_offset: usize,
    raw_name: &[u8],
    method: u16,
    compressed_size: u64,
    uncompressed_size: u64,
    crc: u32,
    central_offset: usize,
    wanted: bool,
) -> Result<Vec<u8>> {
    let header_end = local_offset.checked_add(30).ok_or_else(bad_zip)?;
    if header_end > data.len() {
        return Err(Error("ZIP 文件被截断。".into()));
    }
    if u32_at(data, local_offset) != Some(SIG_LOCAL) {
        return Err(Error("ZIP 本地文件头无效。".into()));
    }
    let local_flags = u16_at(data, local_offset + 6).ok_or_else(bad_zip)?;
    let local_method = u16_at(data, local_offset + 8).ok_or_else(bad_zip)?;
    let local_name_len = u16_at(data, local_offset + 26).ok_or_else(bad_zip)? as usize;
    let local_extra_len = u16_at(data, local_offset + 28).ok_or_else(bad_zip)? as usize;
    if local_flags & 0x1 != 0 {
        return Err(Error("ZIP 使用了不支持的加密格式。".into()));
    }
    if local_method != method {
        return Err(Error("ZIP 本地文件头不一致。".into()));
    }
    let local_name_start = local_offset + 30;
    let local_name_end = local_name_start
        .checked_add(local_name_len)
        .ok_or_else(bad_zip)?;
    if local_name_end > data.len() || &data[local_name_start..local_name_end] != raw_name {
        return Err(Error("ZIP 本地文件名不一致。".into()));
    }
    let data_start = local_name_end
        .checked_add(local_extra_len)
        .ok_or_else(bad_zip)?;
    let data_end = data_start
        .checked_add(compressed_size as usize)
        .ok_or_else(bad_zip)?;
    if data_end > data.len() || data_end > central_offset {
        return Err(Error("ZIP 文件数据超出范围。".into()));
    }

    if !wanted {
        // system_backup is allowed for compatibility but never used.
        return Ok(Vec::new());
    }
    if uncompressed_size > SAVE_SIZE as u64 || uncompressed_size > MAX_UNCOMPRESSED {
        return Err(Error("ZIP 解压内容过大。".into()));
    }

    let raw = &data[data_start..data_end];
    let out = match method {
        0 => {
            if compressed_size != uncompressed_size {
                return Err(Error("ZIP 校验失败，文件可能损坏。".into()));
            }
            raw.to_vec()
        }
        8 => {
            let limit = uncompressed_size + 1;
            let mut decoder = flate2::read::DeflateDecoder::new(raw).take(limit);
            let mut out = Vec::new();
            decoder
                .read_to_end(&mut out)
                .map_err(|_| Error("ZIP 解压失败，文件可能损坏。".into()))?;
            out
        }
        _ => return Err(Error("ZIP 使用了不支持的压缩方式。".into())),
    };

    if out.len() as u64 != uncompressed_size {
        return Err(Error("ZIP 校验失败，文件可能损坏。".into()));
    }
    if crc32fast::hash(&out) != crc {
        return Err(Error("ZIP 校验失败，文件可能损坏。".into()));
    }
    Ok(out)
}

fn find_eocd(data: &[u8]) -> Result<usize> {
    if data.len() < 22 {
        return Err(Error("不是有效的 ZIP 文件。".into()));
    }
    let earliest = data.len().saturating_sub(22 + 0xffff);
    let mut pos = data.len() - 22;
    loop {
        if data[pos..pos + 4] == SIG_EOCD.to_le_bytes() {
            if let Some(comment_len) = u16_at(data, pos + 20) {
                if pos + 22 + comment_len as usize == data.len() {
                    return Ok(pos);
                }
            }
        }
        if pos == earliest {
            break;
        }
        pos -= 1;
    }
    Err(Error("不是有效的 ZIP 文件。".into()))
}

fn normalize_name(name: &str) -> Result<String> {
    if name.is_empty() || name.contains('\0') {
        return Err(Error("ZIP 包含不安全路径。".into()));
    }
    if name.starts_with('/') || name.starts_with("./") || name.contains('\\') {
        return Err(Error("ZIP 包含不安全路径。".into()));
    }
    if name.contains(':') {
        return Err(Error("ZIP 包含不安全路径。".into()));
    }
    let body = name.strip_suffix('/').unwrap_or(name);
    if body.is_empty() {
        return Err(Error("ZIP 包含不安全路径。".into()));
    }
    for segment in body.split('/') {
        if segment.is_empty() || segment == "." || segment == ".." {
            return Err(Error("ZIP 包含不安全路径。".into()));
        }
        if segment.chars().any(|c| c < ' ' || c == '\u{7f}') {
            return Err(Error("ZIP 包含不安全路径。".into()));
        }
    }
    Ok(name.to_string())
}

fn bad_zip() -> Error {
    Error("不是有效的 ZIP 文件。".into())
}

fn u16_at(data: &[u8], offset: usize) -> Option<u16> {
    let bytes = data.get(offset..offset.checked_add(2)?)?;
    Some(u16::from_le_bytes([bytes[0], bytes[1]]))
}

fn u32_at(data: &[u8], offset: usize) -> Option<u32> {
    let bytes = data.get(offset..offset.checked_add(4)?)?;
    Some(u32::from_le_bytes([bytes[0], bytes[1], bytes[2], bytes[3]]))
}

fn push_u16(out: &mut Vec<u8>, value: u16) {
    out.extend_from_slice(&value.to_le_bytes());
}

fn push_u32(out: &mut Vec<u8>, value: u32) {
    out.extend_from_slice(&value.to_le_bytes());
}

/// ZIP stores local time; UTC is close enough for a generated archive.
fn dos_datetime() -> (u16, u16) {
    let secs = std::time::SystemTime::now()
        .duration_since(std::time::UNIX_EPOCH)
        .map(|d| d.as_secs())
        .unwrap_or(0);
    let days = (secs / 86_400) as i64;
    let seconds_of_day = secs % 86_400;
    let (year, month, day) = civil_from_days(days);
    let year = year.clamp(1980, 2107) as u16;
    let time = ((seconds_of_day / 3600) as u16) << 11
        | (((seconds_of_day % 3600) / 60) as u16) << 5
        | ((seconds_of_day % 60) / 2) as u16;
    let date = ((year - 1980) << 9) | ((month as u16) << 5) | day as u16;
    (time, date)
}

/// Howard Hinnant's civil_from_days.
fn civil_from_days(days: i64) -> (i64, u32, u32) {
    let z = days + 719_468;
    let era = if z >= 0 { z } else { z - 146_096 } / 146_097;
    let doe = (z - era * 146_097) as u64;
    let yoe = (doe - doe / 1460 + doe / 36_524 - doe / 146_096) / 365;
    let year = yoe as i64 + era * 400;
    let doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    let mp = (5 * doy + 2) / 153;
    let day = (doy - (153 * mp + 2) / 5 + 1) as u32;
    let month = if mp < 10 { mp + 3 } else { mp - 9 } as u32;
    (year + i64::from(month <= 2), month, day)
}

#[cfg(test)]
mod tests {
    use super::*;

    fn build_zip(entries: &[(&str, &[u8])]) -> Vec<u8> {
        let mut out = Vec::new();
        let mut central = Vec::new();
        for (name, data) in entries {
            let offset = out.len() as u32;
            let crc = crc32fast::hash(data);
            push_u32(&mut out, SIG_LOCAL);
            push_u16(&mut out, 20);
            push_u16(&mut out, 0);
            push_u16(&mut out, 0);
            push_u16(&mut out, 0);
            push_u16(&mut out, 0);
            push_u32(&mut out, crc);
            push_u32(&mut out, data.len() as u32);
            push_u32(&mut out, data.len() as u32);
            push_u16(&mut out, name.len() as u16);
            push_u16(&mut out, 0);
            out.extend_from_slice(name.as_bytes());
            out.extend_from_slice(data);

            push_u32(&mut central, SIG_CENTRAL);
            push_u16(&mut central, 20);
            push_u16(&mut central, 20);
            push_u16(&mut central, 0);
            push_u16(&mut central, 0);
            push_u16(&mut central, 0);
            push_u16(&mut central, 0);
            push_u32(&mut central, crc);
            push_u32(&mut central, data.len() as u32);
            push_u32(&mut central, data.len() as u32);
            push_u16(&mut central, name.len() as u16);
            push_u16(&mut central, 0);
            push_u16(&mut central, 0);
            push_u16(&mut central, 0);
            push_u16(&mut central, 0);
            push_u32(&mut central, 0);
            push_u32(&mut central, offset);
            central.extend_from_slice(name.as_bytes());
        }
        let central_offset = out.len() as u32;
        let central_size = central.len() as u32;
        out.extend_from_slice(&central);
        push_u32(&mut out, SIG_EOCD);
        push_u16(&mut out, 0);
        push_u16(&mut out, 0);
        push_u16(&mut out, entries.len() as u16);
        push_u16(&mut out, entries.len() as u16);
        push_u32(&mut out, central_size);
        push_u32(&mut out, central_offset);
        push_u16(&mut out, 0);
        out
    }

    #[test]
    fn packs_and_unpacks_exactly_one_system() {
        let data: Vec<u8> = (0..10_000u32).map(|i| (i % 251) as u8).collect();
        let zip = pack_system(&data).unwrap();
        assert_eq!(extract_system(&zip).unwrap(), data);

        let eocd = find_eocd(&zip).unwrap();
        assert_eq!(u16_at(&zip, eocd + 10), Some(1));
    }

    #[test]
    fn stores_incompressible_data() {
        let mut seed = 0x1234_5678u32;
        let data: Vec<u8> = (0..4096)
            .map(|_| {
                seed ^= seed << 13;
                seed ^= seed >> 17;
                seed ^= seed << 5;
                (seed >> 24) as u8
            })
            .collect();
        let zip = pack_system(&data).unwrap();
        // Local header method field at +8.
        assert_eq!(u16_at(&zip, 8), Some(0));
        assert_eq!(extract_system(&zip).unwrap(), data);
    }

    #[test]
    fn accepts_switch_folder_layout_and_backup() {
        let zip = build_zip(&[
            ("0100770008DD8000/", b""),
            ("0100770008DD8000/system", b"save"),
            ("0100770008DD8000/system_backup", b"old"),
        ]);
        assert_eq!(extract_system(&zip).unwrap(), b"save");
    }

    #[test]
    fn accepts_data_descriptor_entries() {
        // Java's ZipOutputStream writes a data descriptor after the data and
        // leaves the local CRC/sizes at zero; the central directory is authoritative.
        let mut zip = build_zip(&[("system", b"save")]);
        let data_end = 30 + "system".len() + 4;
        let mut descriptor = Vec::new();
        push_u32(&mut descriptor, 0x0807_4b50);
        push_u32(&mut descriptor, crc32fast::hash(b"save"));
        push_u32(&mut descriptor, 4);
        push_u32(&mut descriptor, 4);
        zip.splice(data_end..data_end, descriptor);
        zip[6..8].copy_from_slice(&0x0008u16.to_le_bytes());
        zip[14..18].copy_from_slice(&0u32.to_le_bytes());
        zip[18..22].copy_from_slice(&0u32.to_le_bytes());
        zip[22..26].copy_from_slice(&0u32.to_le_bytes());
        let eocd = find_eocd(&zip).unwrap();
        let offset = u32_at(&zip, eocd + 16).unwrap() + 16;
        zip[eocd + 16..eocd + 20].copy_from_slice(&offset.to_le_bytes());
        assert_eq!(extract_system(&zip).unwrap(), b"save");
    }

    #[test]
    fn rejects_path_traversal() {
        for name in [
            "../system",
            "/system",
            "./system",
            "a/../system",
            "0100770008DD8000/../../system",
            "a\\system",
            "a/b/system",
            "system/",
        ] {
            let zip = build_zip(&[(name, b"save")]);
            assert!(extract_system(&zip).is_err(), "{name} should be rejected");
        }
    }

    #[test]
    fn rejects_duplicate_and_multiple_system() {
        let zip = build_zip(&[("system", b"one"), ("system", b"two")]);
        assert!(extract_system(&zip).is_err());
        let zip = build_zip(&[("system", b"one"), ("0100770008DD8000/system", b"two")]);
        assert!(extract_system(&zip).is_err());
    }

    #[test]
    fn rejects_unknown_files() {
        let zip = build_zip(&[("system", b"save"), ("readme.txt", b"hi")]);
        assert!(extract_system(&zip).is_err());
    }

    #[test]
    fn rejects_crc_mismatch() {
        let mut zip = build_zip(&[("system", b"save")]);
        let data_start = 30 + "system".len();
        zip[data_start] ^= 0xff;
        assert!(extract_system(&zip).is_err());
    }

    #[test]
    fn rejects_declared_size_mismatch() {
        let mut zip = build_zip(&[("system", b"save")]);
        // Central directory uncompressed size field: entry record is 46 + name.
        let cd = find_eocd(&zip).unwrap() - 46 - "system".len();
        let value = (zip[cd + 24] as u32 + 1) as u32;
        zip[cd + 24..cd + 28].copy_from_slice(&value.to_le_bytes());
        assert!(extract_system(&zip).is_err());
    }

    #[test]
    fn rejects_truncated_and_garbage() {
        assert!(extract_system(b"").is_err());
        assert!(extract_system(b"not a zip at all, definitely not").is_err());
        let zip = pack_system(b"hello").unwrap();
        assert!(extract_system(&zip[..zip.len() / 2]).is_err());
    }

    #[test]
    fn rejects_oversized_system_entry() {
        let mut zip = build_zip(&[("system", b"save")]);
        let cd = find_eocd(&zip).unwrap() - 46 - "system".len();
        let value = (SAVE_SIZE as u32 + 1).to_le_bytes();
        zip[cd + 24..cd + 28].copy_from_slice(&value);
        assert!(extract_system(&zip).is_err());
    }

    #[test]
    fn dos_date_is_sane() {
        let (time, date) = dos_datetime();
        let year = 1980 + (date >> 9);
        let month = (date >> 5) & 0xf;
        let day = date & 0x1f;
        assert!((1980..=2107).contains(&year));
        assert!((1..=12).contains(&month));
        assert!((1..=31).contains(&day));
        assert!(time < 24 << 11);
    }
}
