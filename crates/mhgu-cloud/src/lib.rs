//! PC cloud saves for MHGU Relink.
//!
//! The network/TLS/ZIP work lives here; `runtime/cloud.h` is the C surface.
//! Every exported function is blocking and never lets a panic cross the FFI
//! boundary.
//!
//! The exported functions dereference caller-owned C pointers exactly as the
//! header contract specifies, so they are inherently unsafe to Rust despite
//! the `extern "C"` signature.
#![allow(clippy::not_unsafe_ptr_arg_deref)]

mod dav;
mod save;
mod xml;
mod zip;

use std::ffi::{c_char, c_int, CStr, CString};
use std::fmt;
use std::path::Path;
use std::ptr;

pub const SERVER: &str = "https://dav.jianguoyun.com/dav";
pub const FOLDER: &str = "/MH存档/MHGU";
pub(crate) const FOLDER_PATH: &str = "/dav/MH存档/MHGU";
pub const SAVE_SIZE: usize = 5_159_100;
pub const MAX_ZIP: usize = 16 * 1024 * 1024;
pub const MARKER: [u8; 4] = [0x74, 0xee, 0xb2, 0x36];

#[derive(Debug, Clone)]
pub(crate) struct Error(String);

impl fmt::Display for Error {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        f.write_str(&self.0)
    }
}

impl std::error::Error for Error {}

pub(crate) type Result<T, E = Error> = std::result::Result<T, E>;

fn test_connection(user: &str, password: &str) -> Result<()> {
    dav::Dav::new(user, password)?.test()
}

fn list_archives(user: &str, password: &str, max: usize) -> Result<Vec<xml::Entry>> {
    dav::Dav::new(user, password)?.list(max)
}

fn upload_save(user: &str, password: &str, save_path: &str, name: &str) -> Result<()> {
    xml::check_filename(name)?;
    let data = save::read(Path::new(save_path))?;
    let archive = zip::pack_system(&data)?;
    dav::Dav::new(user, password)?.upload(&archive, name)
}

fn download_save(user: &str, password: &str, remote_name: &str, save_path: &str) -> Result<()> {
    xml::check_filename(remote_name)?;
    let archive = dav::Dav::new(user, password)?.get(remote_name)?;
    let data = zip::extract_system(&archive)?;
    save::validate(&data)?;
    save::write_atomic(Path::new(save_path), &data)
}

/// C layout from `runtime/cloud.h`.
#[repr(C)]
pub struct CloudItem {
    pub name: [u8; 256],
    pub modified: [u8; 64],
    pub size: i64,
}

const _: () = assert!(std::mem::size_of::<CloudItem>() == 328);
const _: () = assert!(std::mem::align_of::<CloudItem>() == 8);

fn set_why(why: *mut c_char, why_size: usize, message: &str) {
    if why.is_null() || why_size == 0 {
        return;
    }
    let bytes = message.as_bytes();
    let mut len = bytes.len().min(why_size - 1);
    while len > 0 && !message.is_char_boundary(len) {
        len -= 1;
    }
    unsafe {
        let dst = why as *mut u8;
        if len > 0 {
            ptr::copy_nonoverlapping(bytes.as_ptr(), dst, len);
        }
        *dst.add(len) = 0;
    }
}

fn finish(result: Result<()>, why: *mut c_char, why_size: usize) -> c_int {
    match result {
        Ok(()) => {
            set_why(why, why_size, "");
            0
        }
        Err(error) => {
            set_why(why, why_size, &error.to_string());
            -1
        }
    }
}

fn copy_text(dst: &mut [u8], value: &str) {
    let bytes = value.as_bytes();
    let mut len = bytes.len().min(dst.len().saturating_sub(1));
    while len > 0 && !value.is_char_boundary(len) {
        len -= 1;
    }
    dst[..len].copy_from_slice(&bytes[..len]);
    dst[len] = 0;
}

/// # Safety
/// `pointer` must be null or a valid NUL-terminated C string.
unsafe fn cstr<'a>(pointer: *const c_char, what: &str) -> Result<&'a str> {
    if pointer.is_null() {
        return Err(Error(format!("{what}不能为空。")));
    }
    CStr::from_ptr(pointer)
        .to_str()
        .map_err(|_| Error(format!("{what}不是有效的 UTF-8 文本。")))
}

/// Test the JianguoYun account and application password.
#[no_mangle]
pub extern "C" fn cloud_test(
    user: *const c_char,
    password: *const c_char,
    why: *mut c_char,
    why_size: usize,
) -> c_int {
    let outcome = std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| {
        let user = unsafe { cstr(user, "坚果云账号") }?;
        let password = unsafe { cstr(password, "应用密码") }?;
        test_connection(user, password)
    }));
    finish(
        outcome.unwrap_or_else(|_| Err(Error("云端操作发生内部错误。".into()))),
        why,
        why_size,
    )
}

/// List `/MH存档/MHGU` newest first. `*count` receives the number written.
#[no_mangle]
pub extern "C" fn cloud_list(
    user: *const c_char,
    password: *const c_char,
    items: *mut CloudItem,
    max: c_int,
    count: *mut c_int,
    why: *mut c_char,
    why_size: usize,
) -> c_int {
    if !count.is_null() {
        unsafe { *count = 0 };
    }
    let outcome = std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| {
        let user = unsafe { cstr(user, "坚果云账号") }?;
        let password = unsafe { cstr(password, "应用密码") }?;
        let max = max.max(0) as usize;
        if max > 0 && items.is_null() {
            return Err(Error("云端列表缓冲区不能为空。".into()));
        }
        let entries = list_archives(user, password, max)?;
        unsafe {
            for (index, entry) in entries.iter().enumerate() {
                let slot = &mut *items.add(index);
                ptr::write_bytes(slot as *mut CloudItem, 0, 1);
                copy_text(&mut slot.name, &entry.name);
                copy_text(&mut slot.modified, &entry.modified);
                slot.size = entry.size;
            }
            *count = entries.len() as c_int;
        }
        Ok(())
    }));
    finish(
        outcome.unwrap_or_else(|_| Err(Error("云端操作发生内部错误。".into()))),
        why,
        why_size,
    )
}

/// Pack `save_path` (the live `system`) into a ZIP and upload it; never
/// overwrites a same-named remote file.
#[no_mangle]
pub extern "C" fn cloud_upload(
    user: *const c_char,
    password: *const c_char,
    save_path: *const c_char,
    name: *const c_char,
    why: *mut c_char,
    why_size: usize,
) -> c_int {
    let outcome = std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| {
        let user = unsafe { cstr(user, "坚果云账号") }?;
        let password = unsafe { cstr(password, "应用密码") }?;
        let save_path = unsafe { cstr(save_path, "本地存档路径") }?;
        let name = unsafe { cstr(name, "云端文件名") }?;
        upload_save(user, password, save_path, name)
    }));
    finish(
        outcome.unwrap_or_else(|_| Err(Error("云端操作发生内部错误。".into()))),
        why,
        why_size,
    )
}

/// Download `remote_name`, validate the ZIP/system, and atomically replace
/// `save_path`. The caller owns any backup.
#[no_mangle]
pub extern "C" fn cloud_download(
    user: *const c_char,
    password: *const c_char,
    remote_name: *const c_char,
    save_path: *const c_char,
    why: *mut c_char,
    why_size: usize,
) -> c_int {
    let outcome = std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| {
        let user = unsafe { cstr(user, "坚果云账号") }?;
        let password = unsafe { cstr(password, "应用密码") }?;
        let remote_name = unsafe { cstr(remote_name, "云端文件名") }?;
        let save_path = unsafe { cstr(save_path, "本地存档路径") }?;
        download_save(user, password, remote_name, save_path)
    }));
    finish(
        outcome.unwrap_or_else(|_| Err(Error("云端操作发生内部错误。".into()))),
        why,
        why_size,
    )
}

/// Free a string allocated by this library.
#[no_mangle]
pub extern "C" fn cloud_free(pointer: *mut c_char) {
    if pointer.is_null() {
        return;
    }
    unsafe {
        drop(CString::from_raw(pointer));
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn why_is_nul_terminated_and_truncated_on_a_char_boundary() {
        let mut buffer = [0xffu8; 8];
        set_why(
            buffer.as_mut_ptr() as *mut c_char,
            buffer.len(),
            "中文错误信息",
        );
        assert_eq!(&buffer[..6], "中文".as_bytes());
        assert_eq!(buffer[6], 0);
    }

    #[test]
    fn why_handles_null_and_zero_size() {
        set_why(ptr::null_mut(), 10, "ignored");
        let mut buffer = [0x7fu8; 4];
        set_why(buffer.as_mut_ptr() as *mut c_char, 0, "ignored");
        assert_eq!(buffer, [0x7f; 4]);
    }

    #[test]
    fn ffi_rejects_null_arguments_without_network() {
        let mut why = [0i8; 128];
        let result = cloud_test(ptr::null(), ptr::null(), why.as_mut_ptr(), why.len());
        assert_eq!(result, -1);
        let message = unsafe { CStr::from_ptr(why.as_ptr()) }.to_str().unwrap();
        assert!(message.contains("不能为空"));

        let result = cloud_list(
            ptr::null(),
            ptr::null(),
            ptr::null_mut(),
            0,
            ptr::null_mut(),
            why.as_mut_ptr(),
            why.len(),
        );
        assert_eq!(result, -1);
    }

    #[test]
    fn cloud_free_accepts_null() {
        cloud_free(ptr::null_mut());
    }

    #[test]
    fn cloud_item_layout_matches_the_header() {
        assert_eq!(std::mem::size_of::<CloudItem>(), 256 + 64 + 8);
        assert_eq!(std::mem::offset_of!(CloudItem, name), 0);
        assert_eq!(std::mem::offset_of!(CloudItem, modified), 256);
        assert_eq!(std::mem::offset_of!(CloudItem, size), 320);
    }
}
