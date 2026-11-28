//! Blocking WebDAV client for the fixed JianguoYun server and folder.

use std::io::Read;
use std::time::Duration;

use base64::Engine as _;

use crate::xml::{self, Entry};
use crate::{Error, Result, FOLDER, FOLDER_PATH, MAX_ZIP, SERVER};

const PROPFIND_BODY: &[u8] = b"<?xml version=\"1.0\" encoding=\"utf-8\"?>\
<d:propfind xmlns:d=\"DAV:\"><d:prop><d:resourcetype/>\
<d:getcontentlength/><d:getlastmodified/></d:prop></d:propfind>";
const XML_CONTENT_TYPE: &str = "application/xml; charset=utf-8";
const MAX_XML_RESPONSE: usize = 2 * 1024 * 1024;
const MAX_ERROR_BODY: usize = 64 * 1024;

pub struct Dav {
    agent: ureq::Agent,
    auth: String,
}

impl Dav {
    pub fn new(user: &str, password: &str) -> Result<Self> {
        let user = user.trim();
        if user.is_empty() || password.is_empty() {
            return Err(Error("请填写坚果云账号和应用密码。".into()));
        }
        if user.contains(':') {
            return Err(Error("坚果云账号不能包含冒号（:）。".into()));
        }
        if has_header_break(user) || has_header_break(password) {
            return Err(Error("账号或应用密码包含无效字符。".into()));
        }

        let encoded =
            base64::engine::general_purpose::STANDARD.encode(format!("{user}:{password}"));
        let agent = ureq::AgentBuilder::new()
            .timeout_connect(Duration::from_secs(15))
            .timeout(Duration::from_secs(180))
            .redirects(0)
            .user_agent("MHGU-Relink-Cloud/1")
            .build();
        Ok(Self {
            agent,
            auth: format!("Basic {encoded}"),
        })
    }

    /// Verify credentials against the server root (WebDAV PROPFIND).
    pub fn test(&self) -> Result<()> {
        let url = format!("{SERVER}/");
        let (code, _) = self.request(
            "PROPFIND",
            &url,
            Some(PROPFIND_BODY),
            Some(XML_CONTENT_TYPE),
            &[("Depth", "0")],
            MAX_XML_RESPONSE,
        )?;
        if code == 207 || code == 200 {
            Ok(())
        } else {
            Err(unexpected(code))
        }
    }

    /// List archives in `/MH存档/MHGU`, newest first, at most `max`.
    pub fn list(&self, max: usize) -> Result<Vec<Entry>> {
        let url = collection_url();
        let (code, body) = self.request(
            "PROPFIND",
            &url,
            Some(PROPFIND_BODY),
            Some(XML_CONTENT_TYPE),
            &[("Depth", "1")],
            MAX_XML_RESPONSE,
        )?;
        if code == 404 {
            return Ok(Vec::new());
        }
        if code != 207 {
            return Err(unexpected(code));
        }
        let mut entries = xml::parse_listing(&body, FOLDER_PATH)?;
        entries
            .retain(|entry| !entry.directory && entry.name.to_ascii_lowercase().ends_with(".zip"));
        xml::sort_newest_first(&mut entries);
        entries.truncate(max);
        Ok(entries)
    }

    /// Create the fixed folder chain if the account does not have it yet.
    pub fn ensure_folder(&self) -> Result<()> {
        self.ensure_dir("/MH存档")?;
        self.ensure_dir(FOLDER)
    }

    fn ensure_dir(&self, path: &str) -> Result<()> {
        let url = format!("{}{}/", SERVER, encode_path(path));
        let (code, _) = self.request(
            "PROPFIND",
            &url,
            Some(PROPFIND_BODY),
            Some(XML_CONTENT_TYPE),
            &[("Depth", "0")],
            MAX_ERROR_BODY,
        )?;
        if code == 207 || code == 200 {
            return Ok(());
        }
        if code != 404 {
            return Err(unexpected(code));
        }
        let (code, _) = self.request("MKCOL", &url, Some(&[]), None, &[], MAX_ERROR_BODY)?;
        if code == 201 || code == 204 || code == 405 {
            return Ok(());
        }
        if code == 409 {
            return Err(Error("无法创建云端目录，请检查坚果云应用授权。".into()));
        }
        Err(unexpected(code))
    }

    /// Upload `zip` under `name`; refuse to overwrite and verify the readback.
    pub fn upload(&self, zip: &[u8], name: &str) -> Result<()> {
        if zip.len() > MAX_ZIP {
            return Err(Error("ZIP 超过 16 MB 限制。".into()));
        }
        self.ensure_folder()?;
        let url = item_url(name);
        let (code, _) = self.request(
            "PUT",
            &url,
            Some(zip),
            Some("application/zip"),
            &[("If-None-Match", "*")],
            MAX_ERROR_BODY,
        )?;
        if code == 412 {
            return Err(Error("云端已有同名文件，不会覆盖。请换一个文件名。".into()));
        }
        if code != 201 && code != 204 {
            return Err(unexpected(code));
        }
        let remote = self.get(name)?;
        if remote != zip {
            return Err(Error(
                "上传已接收，但回读校验不一致，请勿使用此云端存档恢复。".into(),
            ));
        }
        Ok(())
    }

    /// Download one remote archive, capped at 16 MB.
    pub fn get(&self, name: &str) -> Result<Vec<u8>> {
        let url = item_url(name);
        let (code, body) = self.request("GET", &url, None, None, &[], MAX_ZIP)?;
        if code == 404 {
            return Err(Error("云端存档不存在或已被删除。".into()));
        }
        if code != 200 {
            return Err(unexpected(code));
        }
        Ok(body)
    }

    #[allow(clippy::too_many_arguments)]
    fn request(
        &self,
        method: &str,
        url: &str,
        body: Option<&[u8]>,
        content_type: Option<&str>,
        headers: &[(&str, &str)],
        limit: usize,
    ) -> Result<(u16, Vec<u8>)> {
        let mut request = self
            .agent
            .request(method, url)
            .set("Authorization", &self.auth)
            .set("Accept-Encoding", "identity");
        if let Some(content_type) = content_type {
            request = request.set("Content-Type", content_type);
        }
        for (name, value) in headers {
            request = request.set(name, value);
        }

        let outcome = match body {
            Some(bytes) => request.send_bytes(bytes),
            None if method == "GET" => request.call(),
            None => request.send_bytes(&[]),
        };

        let response = match outcome {
            Ok(response) => response,
            Err(ureq::Error::Status(_, response)) => response,
            Err(error) => return Err(Error(format!("无法连接坚果云：{error}"))),
        };
        let code = response.status();

        if (300..400).contains(&code) {
            return Err(Error(
                "云端地址发生重定向，已停止请求以保护账号信息。".into(),
            ));
        }
        if let Some(error) = status_error(code) {
            return Err(error);
        }
        if !(200..300).contains(&code) {
            return Ok((code, Vec::new()));
        }

        if let Some(length) = response
            .header("Content-Length")
            .and_then(|value| value.parse::<u64>().ok())
        {
            if length > limit as u64 {
                return Err(Error("云端返回的数据过大。".into()));
            }
        }
        let mut reader = response.into_reader().take(limit as u64 + 1);
        let mut data = Vec::new();
        reader
            .read_to_end(&mut data)
            .map_err(|error| Error(format!("读取云端响应失败：{error}")))?;
        if data.len() > limit {
            return Err(Error("云端返回的数据过大。".into()));
        }
        Ok((code, data))
    }
}

fn status_error(code: u16) -> Option<Error> {
    let message = match code {
        401 => "账号或应用密码不正确。请使用坚果云生成的应用密码。",
        403 => "坚果云拒绝访问，请检查应用授权和目录权限。",
        429 => "请求过于频繁，请稍后重试。",
        507 => "云端空间或流量不足，请检查坚果云账号配额。",
        _ => return None,
    };
    Some(Error(message.into()))
}

fn unexpected(code: u16) -> Error {
    Error(format!(
        "云端请求失败（HTTP {code}），请检查网络和账号配额后重试。"
    ))
}

fn has_header_break(value: &str) -> bool {
    value.chars().any(|c| c == '\r' || c == '\n')
}

pub fn collection_url() -> String {
    format!("{SERVER}{}/", encode_path(FOLDER))
}

pub fn item_url(name: &str) -> String {
    format!("{SERVER}{}/{}", encode_path(FOLDER), encode_segment(name))
}

fn encode_path(path: &str) -> String {
    path.split('/')
        .map(encode_segment)
        .collect::<Vec<_>>()
        .join("/")
}

fn encode_segment(segment: &str) -> String {
    const HEX: &[u8; 16] = b"0123456789ABCDEF";
    let mut out = String::with_capacity(segment.len());
    for &byte in segment.as_bytes() {
        if byte.is_ascii_alphanumeric() || matches!(byte, b'-' | b'_' | b'.' | b'~') {
            out.push(byte as char);
        } else {
            out.push('%');
            out.push(HEX[(byte >> 4) as usize] as char);
            out.push(HEX[(byte & 0xf) as usize] as char);
        }
    }
    out
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn encodes_the_fixed_folder() {
        assert_eq!(
            collection_url(),
            "https://dav.jianguoyun.com/dav/MH%E5%AD%98%E6%A1%A3/MHGU/"
        );
        assert_eq!(
            item_url("a b.zip"),
            "https://dav.jianguoyun.com/dav/MH%E5%AD%98%E6%A1%A3/MHGU/a%20b.zip"
        );
    }

    #[test]
    fn rejects_bad_credentials_locally() {
        assert!(Dav::new("", "x").is_err());
        assert!(Dav::new("a@b.c", "").is_err());
        assert!(Dav::new("a:b", "x").is_err());
        assert!(Dav::new("a\nb", "x").is_err());
        assert!(Dav::new("a@b.c", "x\r\nInjected: 1").is_err());
        assert!(Dav::new(" a@b.c ", "app-password").is_ok());
    }

    #[test]
    fn error_messages_are_clear() {
        for (code, needle) in [
            (401, "账号或应用密码不正确"),
            (403, "拒绝访问"),
            (429, "请求过于频繁"),
            (507, "空间或流量不足"),
        ] {
            let error = status_error(code).unwrap();
            assert!(error.to_string().contains(needle));
        }
        assert!(status_error(404).is_none());
    }
}
