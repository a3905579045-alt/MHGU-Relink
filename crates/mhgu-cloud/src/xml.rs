//! Safe DAV multistatus parsing.
//!
//! The parser rejects DTDs/entities, caps the document and the number of
//! responses, verifies that every href stays inside the fixed folder and
//! never follows links outside the server path.

use std::collections::HashSet;

use quick_xml::events::Event;
use quick_xml::name::ResolveResult;
use quick_xml::NsReader;

use crate::{Error, Result};

pub const MAX_LIST_XML: usize = 2 * 1024 * 1024;
pub const MAX_RESPONSES: usize = 750;

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Entry {
    pub name: String,
    pub modified: String,
    pub size: i64,
    pub directory: bool,
}

#[derive(Default)]
struct Pending {
    href: Option<String>,
    modified: String,
    size: Option<i64>,
    directory: bool,
    saw_ok_propstat: bool,
}

#[derive(Default)]
struct Propstat {
    modified: String,
    size: Option<i64>,
    directory: bool,
    status: Option<bool>,
}

#[derive(Clone, Copy, PartialEq, Eq)]
enum Capture {
    None,
    Href,
    Size,
    Modified,
    Status,
}

pub fn parse_listing(xml: &[u8], folder_path: &str) -> Result<Vec<Entry>> {
    if xml.len() > MAX_LIST_XML {
        return Err(Error("云端返回的数据过大。".into()));
    }
    if xml.contains(&0) {
        return Err(unsafe_xml());
    }
    let lower: Vec<u8> = xml.iter().map(|b| b.to_ascii_lowercase()).collect();
    if contains(&lower, b"<!doctype") || contains(&lower, b"<!entity") {
        return Err(unsafe_xml());
    }

    let mut reader = NsReader::from_reader(xml);
    reader.trim_text(true);

    let mut root_seen = false;
    let mut responses = 0usize;
    let mut current: Option<Pending> = None;
    let mut propstat: Option<Propstat> = None;
    let mut in_prop = false;
    let mut capture = Capture::None;
    let mut text = String::new();
    let mut names: HashSet<String> = HashSet::new();
    let mut entries: Vec<Entry> = Vec::new();

    loop {
        let (resolved, event) = reader.read_resolved_event().map_err(|_| unsafe_xml())?;
        let is_dav = matches!(resolved, ResolveResult::Bound(ns) if ns.as_ref() == b"DAV:");

        match event {
            Event::Start(element) => {
                let local = element.local_name().as_ref().to_vec();
                if !root_seen {
                    root_seen = true;
                    if local != b"multistatus" || !is_dav {
                        return Err(Error("云端未返回有效目录。".into()));
                    }
                }
                if !is_dav {
                    continue;
                }
                match local.as_slice() {
                    b"response" => {
                        responses += 1;
                        if responses >= MAX_RESPONSES {
                            return Err(Error(
                                "此目录达到坚果云单次列表上限，请先将旧备份移到其他文件夹后重试。"
                                    .into(),
                            ));
                        }
                        if current.is_some() {
                            return Err(Error("云端目录 XML 格式不安全。".into()));
                        }
                        current = Some(Pending::default());
                    }
                    b"propstat" => {
                        if current.is_none() || propstat.is_some() {
                            return Err(Error("云端目录 XML 格式不安全。".into()));
                        }
                        propstat = Some(Propstat::default());
                    }
                    b"prop" => {
                        if propstat.is_some() {
                            in_prop = true;
                        }
                    }
                    b"collection" => {
                        if in_prop {
                            if let Some(prop) = propstat.as_mut() {
                                prop.directory = true;
                            }
                        }
                    }
                    b"href" => {
                        if current.is_some() && !in_prop {
                            capture = Capture::Href;
                            text.clear();
                        }
                    }
                    b"getcontentlength" => {
                        if in_prop {
                            capture = Capture::Size;
                            text.clear();
                        }
                    }
                    b"getlastmodified" => {
                        if in_prop {
                            capture = Capture::Modified;
                            text.clear();
                        }
                    }
                    b"status" if propstat.is_some() && !in_prop => {
                        capture = Capture::Status;
                        text.clear();
                    }
                    _ => {}
                }
            }
            Event::Empty(element) => {
                let local = element.local_name().as_ref().to_vec();
                if !root_seen {
                    root_seen = true;
                    if local != b"multistatus" || !is_dav {
                        return Err(Error("云端未返回有效目录。".into()));
                    }
                }
                if !is_dav {
                    continue;
                }
                if local == b"collection" && in_prop {
                    if let Some(prop) = propstat.as_mut() {
                        prop.directory = true;
                    }
                }
            }
            Event::Text(value) => {
                if capture != Capture::None {
                    let decoded = value.unescape().map_err(|_| unsafe_xml())?;
                    text.push_str(&decoded);
                }
            }
            Event::CData(value) => {
                if capture != Capture::None {
                    let decoded = std::str::from_utf8(&value).map_err(|_| unsafe_xml())?;
                    text.push_str(decoded);
                }
            }
            Event::End(element) => {
                if !is_dav {
                    continue;
                }
                let local = element.local_name().as_ref().to_vec();
                match local.as_slice() {
                    b"href" => {
                        if capture == Capture::Href {
                            capture = Capture::None;
                            let value = std::mem::take(&mut text);
                            if let Some(pending) = current.as_mut() {
                                if value.is_empty() {
                                    return Err(Error("云端目录条目缺少地址。".into()));
                                }
                                match pending.href.as_ref() {
                                    None => pending.href = Some(value),
                                    Some(old) if *old == value => {}
                                    Some(_) => {
                                        return Err(Error("云端目录 XML 格式不安全。".into()))
                                    }
                                }
                            }
                        }
                    }
                    b"getcontentlength" => {
                        if capture == Capture::Size {
                            capture = Capture::None;
                            let value = std::mem::take(&mut text);
                            if !value.is_empty() {
                                if let Some(prop) = propstat.as_mut() {
                                    if prop.size.is_none() {
                                        let size = value
                                            .parse::<i64>()
                                            .map_err(|_| Error("云端文件大小无效。".into()))?;
                                        if size < 0 {
                                            return Err(Error("云端文件大小无效。".into()));
                                        }
                                        prop.size = Some(size);
                                    }
                                }
                            }
                        }
                    }
                    b"getlastmodified" => {
                        if capture == Capture::Modified {
                            capture = Capture::None;
                            let value = std::mem::take(&mut text);
                            if let Some(prop) = propstat.as_mut() {
                                if prop.modified.is_empty() {
                                    prop.modified = value;
                                }
                            }
                        }
                    }
                    b"status" => {
                        if capture == Capture::Status {
                            capture = Capture::None;
                            let value = std::mem::take(&mut text);
                            if let Some(prop) = propstat.as_mut() {
                                prop.status = Some(status_is_ok(&value));
                            }
                        }
                    }
                    b"prop" => in_prop = false,
                    b"propstat" => {
                        if let Some(prop) = propstat.take() {
                            if let Some(pending) = current.as_mut() {
                                if prop.status == Some(true) {
                                    pending.saw_ok_propstat = true;
                                    if !prop.modified.is_empty() {
                                        pending.modified = prop.modified;
                                    }
                                    if prop.size.is_some() {
                                        pending.size = prop.size;
                                    }
                                    pending.directory |= prop.directory;
                                }
                            }
                        }
                    }
                    b"response" => {
                        let pending = current
                            .take()
                            .ok_or_else(|| Error("云端目录 XML 格式不安全。".into()))?;
                        let href = pending
                            .href
                            .ok_or_else(|| Error("云端目录条目缺少地址。".into()))?;
                        let parsed = entry_name(&href, folder_path)?;
                        let Some((name, directory)) = parsed else {
                            continue;
                        };
                        if !pending.saw_ok_propstat {
                            return Err(Error("无法读取部分云端文件的属性，请检查权限。".into()));
                        }
                        if !names.insert(name.clone()) {
                            return Err(Error("云端返回了重复目录条目。".into()));
                        }
                        entries.push(Entry {
                            name,
                            modified: pending.modified,
                            size: pending.size.unwrap_or(0),
                            directory,
                        });
                    }
                    _ => {}
                }
            }
            Event::DocType(_) => return Err(unsafe_xml()),
            Event::Eof => break,
            _ => {}
        }
    }

    if !root_seen {
        return Err(Error("云端未返回有效目录。".into()));
    }
    if current.is_some() {
        return Err(Error("云端目录 XML 格式不安全。".into()));
    }
    Ok(entries)
}

/// Newest first; unparseable or missing dates go last. Ties use the name
/// descending, matching the Android client's archive order.
pub fn sort_newest_first(entries: &mut [Entry]) {
    entries.sort_by(|a, b| {
        let left = httpdate::parse_http_date(&a.modified).ok();
        let right = httpdate::parse_http_date(&b.modified).ok();
        match (left, right) {
            (Some(left), Some(right)) => right.cmp(&left).then_with(|| b.name.cmp(&a.name)),
            (Some(_), None) => std::cmp::Ordering::Less,
            (None, Some(_)) => std::cmp::Ordering::Greater,
            (None, None) => b.name.cmp(&a.name),
        }
    });
}

fn status_is_ok(value: &str) -> bool {
    let mut parts = value.split_whitespace();
    matches!(parts.next(), Some(protocol) if protocol.starts_with("HTTP/"))
        && parts.next() == Some("200")
}

/// Validate an href and return its folder-relative name.
///
/// Only path-absolute references and same-origin absolute URLs inside
/// `folder_path` are accepted; other hosts, queries, fragments, encoded
/// separators and traversal are rejected.
const ORIGIN: &str = "https://dav.jianguoyun.com";

/// Accept path-absolute references and absolute URLs for the fixed origin.
fn href_path(href: &str) -> Result<&str> {
    let origin = ORIGIN.as_bytes();
    let starts_with_origin = href
        .as_bytes()
        .get(..origin.len())
        .is_some_and(|prefix| prefix.eq_ignore_ascii_case(origin));
    let path = if starts_with_origin {
        let rest = &href[origin.len()..];
        rest.strip_prefix(":443").unwrap_or(rest)
    } else {
        href
    };
    if !path.starts_with('/') || path.starts_with("//") {
        return Err(Error("云端目录包含无效地址。".into()));
    }
    Ok(path)
}

fn entry_name(href: &str, folder_path: &str) -> Result<Option<(String, bool)>> {
    let href = href.trim();
    if href.is_empty() || href.chars().any(|c| c == '?' || c == '#') {
        return Err(Error("云端目录包含无效地址。".into()));
    }
    let path = href_path(href)?;
    let decoded = percent_decode(path)?;
    if decoded.contains('\0') {
        return Err(Error("云端目录包含无效地址。".into()));
    }
    let prefix = format!("{folder_path}/");
    if decoded == folder_path || decoded == prefix {
        return Ok(None);
    }
    let rest = decoded
        .strip_prefix(&prefix)
        .ok_or_else(|| Error("云端目录条目超出所选文件夹。".into()))?;
    let directory = rest.ends_with('/');
    let name = rest.trim_end_matches('/');
    if name.is_empty() || name.contains('/') {
        return Err(Error("云端文件名不合法。".into()));
    }
    check_filename(name)?;
    Ok(Some((name.to_string(), directory)))
}

pub fn check_filename(name: &str) -> Result<()> {
    if name.is_empty() || name == "." || name == ".." {
        return Err(Error("云端文件名不合法。".into()));
    }
    let bad = name.chars().any(|c| {
        c == '/' || c == '\\' || c == '\0' || c < ' ' || c == '\u{7f}' || c == '\r' || c == '\n'
    });
    if bad {
        return Err(Error("云端文件名不合法。".into()));
    }
    Ok(())
}

fn percent_decode(value: &str) -> Result<String> {
    let bytes = value.as_bytes();
    let mut out = Vec::with_capacity(bytes.len());
    let mut index = 0;
    while index < bytes.len() {
        if bytes[index] == b'%' {
            if index + 2 >= bytes.len() {
                return Err(Error("云端目录包含无效地址。".into()));
            }
            let high = hex_value(bytes[index + 1]);
            let low = hex_value(bytes[index + 2]);
            match (high, low) {
                (Some(high), Some(low)) => out.push((high << 4) | low),
                _ => return Err(Error("云端目录包含无效地址。".into())),
            }
            index += 3;
        } else {
            out.push(bytes[index]);
            index += 1;
        }
    }
    String::from_utf8(out).map_err(|_| Error("云端目录包含无效地址。".into()))
}

fn hex_value(byte: u8) -> Option<u8> {
    match byte {
        b'0'..=b'9' => Some(byte - b'0'),
        b'a'..=b'f' => Some(byte - b'a' + 10),
        b'A'..=b'F' => Some(byte - b'A' + 10),
        _ => None,
    }
}

fn contains(haystack: &[u8], needle: &[u8]) -> bool {
    haystack
        .windows(needle.len())
        .any(|window| window == needle)
}

fn unsafe_xml() -> Error {
    Error("云端目录 XML 格式不安全。".into())
}

#[cfg(test)]
mod tests {
    use super::*;

    const FOLDER: &str = "/dav/MH存档/MHGU";
    const BASE: &str = "/dav/MH%E5%AD%98%E6%A1%A3/MHGU";

    fn response(href: &str, size: &str, modified: &str, extra: &str) -> String {
        format!(
            "<d:response><d:href>{href}</d:href><d:propstat><d:prop>\
             <d:resourcetype>{extra}</d:resourcetype>\
             <d:getcontentlength>{size}</d:getcontentlength>\
             <d:getlastmodified>{modified}</d:getlastmodified>\
             </d:prop><d:status>HTTP/1.1 200 OK</d:status></d:propstat></d:response>"
        )
    }

    fn document(inner: &str) -> Vec<u8> {
        format!(
            "<?xml version=\"1.0\" encoding=\"utf-8\"?>\
             <d:multistatus xmlns:d=\"DAV:\">{inner}</d:multistatus>"
        )
        .into_bytes()
    }

    fn valid_document() -> Vec<u8> {
        document(&format!(
            "{}{}{}",
            response(&format!("{BASE}/"), "", "", "<d:collection/>"),
            response(
                &format!("{BASE}/a.zip"),
                "1234",
                "Wed, 21 Oct 2015 07:28:00 GMT",
                ""
            ),
            response(
                &format!("{BASE}/b.zip"),
                "99",
                "Thu, 22 Oct 2015 07:28:00 GMT",
                ""
            ),
        ))
    }

    #[test]
    fn parses_entries_and_skips_folder() {
        let entries = parse_listing(&valid_document(), FOLDER).unwrap();
        assert_eq!(entries.len(), 2);
        assert_eq!(entries[0].name, "a.zip");
        assert_eq!(entries[0].size, 1234);
        assert_eq!(entries[1].name, "b.zip");
        assert!(!entries[0].directory);
    }

    #[test]
    fn parses_utf8_href_and_directories() {
        let xml = document(&response(
            &format!("{BASE}/%E4%B8%AD%E6%96%87.zip"),
            "7",
            "Wed, 21 Oct 2015 07:28:00 GMT",
            "",
        ));
        let entries = parse_listing(&xml, FOLDER).unwrap();
        assert_eq!(entries[0].name, "中文.zip");
        assert_eq!(entries[0].size, 7);
    }

    #[test]
    fn sorts_newest_first() {
        let mut entries = parse_listing(&valid_document(), FOLDER).unwrap();
        sort_newest_first(&mut entries);
        assert_eq!(entries[0].name, "b.zip");
        assert_eq!(entries[1].name, "a.zip");
    }

    #[test]
    fn rejects_dtd_and_entities() {
        for xml in [
            b"<!DOCTYPE foo [<!ENTITY x SYSTEM \"file:///etc/passwd\">]><d:multistatus xmlns:d=\"DAV:\"/>".to_vec(),
            b"<d:multistatus xmlns:d=\"DAV:\"><!ENTITY x \"y\"/></d:multistatus>".to_vec(),
        ] {
            assert!(parse_listing(&xml, FOLDER).is_err());
        }
    }

    #[test]
    fn accepts_same_origin_absolute_hrefs() {
        let xml = document(&response(
            &format!("https://dav.jianguoyun.com{BASE}/x.zip"),
            "1",
            "",
            "",
        ));
        let entries = parse_listing(&xml, FOLDER).unwrap();
        assert_eq!(entries[0].name, "x.zip");

        let xml = document(&response(
            &format!("HTTPS://DAV.JIANGUOYUN.COM:443{BASE}/y.zip"),
            "1",
            "",
            "",
        ));
        let entries = parse_listing(&xml, FOLDER).unwrap();
        assert_eq!(entries[0].name, "y.zip");
    }

    #[test]
    fn accepts_default_namespace() {
        let xml = format!(
            "<multistatus xmlns=\"DAV:\">\
             <response><href>{BASE}/a.zip</href><propstat><prop>\
             <resourcetype/><getcontentlength>1</getcontentlength>\
             </prop><status>HTTP/1.1 200 OK</status></propstat></response>\
             </multistatus>"
        );
        let entries = parse_listing(xml.as_bytes(), FOLDER).unwrap();
        assert_eq!(entries[0].name, "a.zip");
    }

    #[test]
    fn rejects_bad_root_namespace() {
        let xml = b"<multistatus><response/></multistatus>";
        assert!(parse_listing(xml, FOLDER).is_err());
        let xml = b"<x:multistatus xmlns:x=\"urn:other\"/>";
        assert!(parse_listing(xml, FOLDER).is_err());
    }

    #[test]
    fn rejects_href_outside_folder() {
        let xml = document(&response(
            "/dav/MH%E5%AD%98%E6%A1%A3/MHXX/x.zip",
            "1",
            "",
            "",
        ));
        assert!(parse_listing(&xml, FOLDER).is_err());
    }

    #[test]
    fn rejects_absolute_or_query_href() {
        for href in [
            "https://evil.example/dav/x.zip",
            "//evil.example/dav/x.zip",
            "/dav/x.zip?download=1",
            "/dav/x.zip#fragment",
            "%2e%2e/dav/x.zip",
        ] {
            let xml = document(&response(href, "1", "", ""));
            assert!(parse_listing(&xml, FOLDER).is_err(), "{href}");
        }
    }

    #[test]
    fn rejects_encoded_separator_and_traversal() {
        for href in [
            format!("{BASE}/%2e%2e/x.zip"),
            format!("{BASE}/a%2Fb.zip"),
            format!("{BASE}/a%5Cb.zip"),
        ] {
            let xml = document(&response(&href, "1", "", ""));
            assert!(parse_listing(&xml, FOLDER).is_err(), "{href}");
        }
    }

    #[test]
    fn rejects_duplicate_entries() {
        let entry = response(&format!("{BASE}/a.zip"), "1", "", "");
        let xml = document(&format!("{entry}{entry}"));
        assert!(parse_listing(&xml, FOLDER).is_err());
    }

    #[test]
    fn rejects_missing_ok_propstat() {
        let xml = document(&format!(
            "<d:response><d:href>{BASE}/a.zip</d:href>\
             <d:propstat><d:prop><d:getcontentlength>1</d:getcontentlength></d:prop>\
             <d:status>HTTP/1.1 404 Not Found</d:status></d:propstat></d:response>"
        ));
        assert!(parse_listing(&xml, FOLDER).is_err());
    }

    #[test]
    fn rejects_bad_size() {
        let xml = document(&response(&format!("{BASE}/a.zip"), "-1", "", ""));
        assert!(parse_listing(&xml, FOLDER).is_err());
        let xml = document(&response(&format!("{BASE}/a.zip"), "not-a-number", "", ""));
        assert!(parse_listing(&xml, FOLDER).is_err());
    }

    #[test]
    fn rejects_too_many_responses() {
        let entry = response(&format!("{BASE}/a.zip"), "1", "", "");
        let mut inner = String::with_capacity(entry.len() * MAX_RESPONSES);
        for _ in 0..MAX_RESPONSES {
            inner.push_str(&entry);
        }
        assert!(parse_listing(&document(&inner), FOLDER).is_err());
    }

    #[test]
    fn rejects_malformed_and_oversized_xml() {
        assert!(parse_listing(b"<d:multistatus xmlns:d=\"DAV:\"", FOLDER).is_err());
        assert!(parse_listing(&vec![b' '; MAX_LIST_XML + 1], FOLDER).is_err());
    }

    #[test]
    fn filename_rules() {
        assert!(check_filename("a.zip").is_ok());
        assert!(check_filename("中文.zip").is_ok());
        for name in ["", ".", "..", "a/b", "a\\b", "a\0b"] {
            assert!(check_filename(name).is_err(), "{name:?}");
        }
    }

    #[test]
    fn percent_decoding_is_strict() {
        assert_eq!(percent_decode("%E4%B8%AD").unwrap(), "中");
        assert_eq!(percent_decode("a%20b").unwrap(), "a b");
        assert!(percent_decode("%").is_err());
        assert!(percent_decode("%zz").is_err());
        assert!(percent_decode("%ff").is_err());
    }
}
