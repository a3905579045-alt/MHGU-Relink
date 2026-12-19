//! A four-player room, a player leaving, and somebody taking the slot they left.
//!
//! The node slot is what decides a player's address (`subnet | (slot + 1)`), and the host sends a
//! unicast to the peer that holds the address in the destination. So a slot handed out twice would put
//! two players on one address and every packet for one of them would reach the other — which is what a
//! four-player room did before `accept_one`'s "first free slot, refuse when full" was in place.
//!
//! The link's state is one global per process, so every end is this test binary run again with
//! `LINK_ROLE`; the hub runs here, and the host drives its sends from a small command file.

use std::ffi::CString;
use std::fs;
use std::path::PathBuf;
use std::sync::Mutex;
use std::time::{Duration, Instant};

use mhgu_link_ffi::*;

const SUBNET: u32 = 0xA9FE_0000; // 169.254.0.0/24 for this link
const HOST_IP: u32 = SUBNET | 1;

static RX: Mutex<Vec<String>> = Mutex::new(Vec::new());

extern "C" fn on_packet(_p: *const MhguVPacket, data: *const u8, len: u32) {
    let bytes = unsafe { std::slice::from_raw_parts(data, len as usize) };
    RX.lock().unwrap().push(String::from_utf8_lossy(bytes).into_owned());
}

extern "C" fn on_aux(_d: *const u8, _l: u32) {}

fn valid_info() -> Vec<u8> {
    let mut i = vec![0u8; 0x480];
    i[0x4B] = 2; // network type: ldn
    i[0x66] = 4; // node max: the host plus three stations
    i[0x67] = 1; // node count
    i[0x68 + 4..0x68 + 10].copy_from_slice(&[0x02, 0, 0, 0x11, 0x22, 0x33]);
    i[0x68 + 0x0B] = 1; // node 0 connected
    i
}

fn room_dir() -> PathBuf {
    PathBuf::from(std::env::var("LINK_DIR").expect("LINK_DIR"))
}

fn mark(name: &str) {
    fs::write(room_dir().join(name), b"").expect("write a mark");
}

fn marked(name: &str) -> bool {
    room_dir().join(name).exists()
}

fn wait_for(name: &str, secs: u64) -> bool {
    let until = Instant::now() + Duration::from_secs(secs);
    while Instant::now() < until {
        if marked(name) {
            return true;
        }
        std::thread::sleep(Duration::from_millis(30));
    }
    false
}

fn send(dst: u32, tag: &str) {
    let v = MhguVPacket {
        src_ip: mhgu_ldn_own_ip(),
        dst_ip: dst,
        src_port: 0x4242,
        dst_port: 0x0BEB,
        proto: 0,
        kind: 0,
        pad: 0,
    };
    mhgu_ldn_send(&v, tag.as_ptr(), tag.len() as u32);
}

fn write_rx(role: &str) {
    let got = RX.lock().unwrap().join("\n");
    fs::write(room_dir().join(format!("{role}.rx")), got).expect("write the packets this end got");
}

/// The host: hosts, lists on the hub, and then does what the command file says (`send <dst> <tag>`,
/// `quit`).
fn run_host() {
    mhgu_ldn_set_direct(0);
    mhgu_ldn_set_delivery(Some(on_packet), Some(on_aux));
    let info = valid_info();
    let name = CString::new("host").expect("name");
    let server = CString::new(std::env::var("HUB_ADDR").expect("HUB_ADDR")).expect("addr");
    let key = CString::new("hubtest").expect("key");
    let mut port = 0u16;
    assert!(mhgu_ldn_host(0, &mut port, name.as_ptr(), info.as_ptr(), info.len() as u32));
    let mut listed = false;
    for _ in 0..60 {
        if mhgu_ldn_host_server(server.as_ptr(), key.as_ptr()) {
            listed = true;
            break;
        }
        std::thread::sleep(Duration::from_millis(100));
    }
    assert!(listed, "the host could not list itself on the hub");
    mark("host.ready");

    let mut seen = 0usize;
    let deadline = Instant::now() + Duration::from_secs(60);
    while Instant::now() < deadline {
        mhgu_ldn_poll();
        let text = fs::read_to_string(room_dir().join("cmd")).unwrap_or_default();
        let lines: Vec<&str> = text.lines().collect();
        for line in lines.iter().skip(seen) {
            if *line == "quit" {
                write_rx("host");
                mhgu_ldn_leave();
                return;
            }
            if let Some(rest) = line.strip_prefix("send ") {
                let mut it = rest.splitn(2, ' ');
                let dst = u32::from_str_radix(it.next().unwrap_or("0"), 16).unwrap_or(0);
                let tag = it.next().unwrap_or("?");
                send(dst, tag);
            }
        }
        seen = lines.len();
        std::thread::sleep(Duration::from_millis(30));
    }
    write_rx("host");
    mhgu_ldn_leave();
}

/// A station: joins (retrying while the hub still lists the room), reports its own address, then keeps
/// polling until the command file tells it to leave.
fn run_guest(role: &str) {
    mhgu_ldn_set_direct(0);
    mhgu_ldn_set_delivery(Some(on_packet), Some(on_aux));
    let server_text = std::env::var("HUB_ADDR").expect("HUB_ADDR");
    let info = valid_info();
    let key = CString::new("hubtest").expect("key");
    let server = CString::new(server_text.clone()).expect("addr");
    let name = CString::new(role).expect("name");
    let room = mhgu_link::room_from_key("hubtest");

    let mut joined = false;
    for _ in 0..40 {
        let hubs = match mhgu_link::Lobby::new(server_text.parse().expect("hub address"))
            .list(mhgu_protocol::LINK_PROTO_VERSION, room)
        {
            Ok(l) if !l.is_empty() => l,
            _ => {
                std::thread::sleep(Duration::from_millis(150));
                continue;
            }
        };
        let hub = hubs.iter().max_by_key(|h| h.id).expect("a hub").id;
        let entry = hubs.iter().find(|h| h.id == hub).expect("the hub entry");
        let code = entry.code;
        let code_ptr = if code.iter().any(|&b| b != 0) { code.as_ptr() } else { std::ptr::null() };
        if mhgu_ldn_join_server(
            server.as_ptr(),
            key.as_ptr(),
            hub,
            code_ptr,
            entry.link_proto,
            name.as_ptr(),
            info.as_ptr(),
            info.len() as u32,
        ) {
            joined = true;
            break;
        }
        std::thread::sleep(Duration::from_millis(150));
    }
    if !joined {
        mark(&format!("{role}.refused"));
        return;
    }
    fs::write(room_dir().join(format!("{role}.ip")), mhgu_ldn_own_ip().to_string()).expect("write the address");
    mark(&format!("{role}.ready"));

    let deadline = Instant::now() + Duration::from_secs(45);
    while Instant::now() < deadline {
        mhgu_ldn_poll();
        let text = fs::read_to_string(room_dir().join("cmd")).unwrap_or_default();
        if text.lines().any(|l| l == format!("leave {role}") || l == "quit") {
            break;
        }
        std::thread::sleep(Duration::from_millis(30));
    }
    write_rx(role);
    mhgu_ldn_leave();
}

#[test]
fn a_fourth_player_reuses_a_vacated_slot() {
    if let Ok(role) = std::env::var("LINK_ROLE") {
        if role == "host" {
            run_host();
        } else {
            run_guest(&role);
        }
        return;
    }

    let dir = std::env::temp_dir().join(format!("mhgu-room-{}", std::process::id()));
    let _ = fs::remove_dir_all(&dir);
    fs::create_dir_all(&dir).expect("create the room's directory");
    fs::write(dir.join("cmd"), b"").expect("start the command file");

    let mut cfg = mhgu_hub::Config::default();
    cfg.addr = "127.0.0.1:0".into();
    cfg.web = "off".into();
    cfg.handshake = Duration::from_secs(2);
    let hub = std::sync::Arc::new(mhgu_hub::Server::new(cfg).expect("bind the hub"));
    let addr = hub.addr();
    let hub2 = std::sync::Arc::clone(&hub);
    std::thread::spawn(move || {
        let _ = hub2.serve();
    });

    let exe = std::env::current_exe().expect("this test binary");
    let mut children = Vec::new();
    let mut spawn = |role: &str| {
        std::process::Command::new(&exe)
            .env("LINK_ROLE", role)
            .env("LINK_DIR", &dir)
            .env("HUB_ADDR", addr.to_string())
            .arg("--exact")
            .arg("a_fourth_player_reuses_a_vacated_slot")
            .arg("--nocapture")
            .spawn()
            .unwrap_or_else(|e| panic!("spawn {role}: {e}"))
    };

    let mut cmd = String::new();
    let mut order = |line: &str| {
        cmd.push_str(line);
        cmd.push('\n');
        fs::write(dir.join("cmd"), &cmd).expect("write the command file");
    };
    let ip = |role: &str| -> u32 {
        fs::read_to_string(dir.join(format!("{role}.ip")))
            .unwrap_or_default()
            .trim()
            .parse()
            .unwrap_or(0)
    };
    let wait_in = |name: &str, secs: u64| -> bool {
        let until = Instant::now() + Duration::from_secs(secs);
        while Instant::now() < until {
            if dir.join(name).exists() {
                return true;
            }
            std::thread::sleep(Duration::from_millis(30));
        }
        false
    };

    children.push(spawn("host"));
    assert!(wait_in("host.ready", 30), "the host never listed itself");
    children.push(spawn("g1"));
    assert!(wait_in("g1.ready", 30), "the first station never joined");
    children.push(spawn("g2"));
    assert!(wait_in("g2.ready", 30), "the second station never joined");
    children.push(spawn("g3"));
    assert!(wait_in("g3.ready", 30), "the third station never joined");

    let (g1, g2, g3) = (ip("g1"), ip("g2"), ip("g3"));
    assert_eq!(
        [g1, g2, g3],
        [SUBNET | 2, SUBNET | 3, SUBNET | 4],
        "three stations are not on .2/.3/.4"
    );

    // The host sends one unicast to each of two stations: each reaches its own station only.
    order(&format!("send {g3:x} u-to-g3"));
    std::thread::sleep(Duration::from_millis(500));
    order(&format!("send {g2:x} u-to-g2"));
    std::thread::sleep(Duration::from_millis(500));

    // The second station leaves; the slot it had is the one the next player must take.
    order("leave g2");
    std::thread::sleep(Duration::from_millis(1200));
    children.push(spawn("g4"));
    assert!(wait_in("g4.ready", 30), "the fourth station never joined after the second left");
    let g4 = ip("g4");
    assert_eq!(g4, g2, "the newcomer took {g4:08x} instead of the vacated {g2:08x}");
    assert_ne!(g4, g3, "the newcomer took the third station's address");

    // One unicast for each of the two players on the reused and the untouched slot.
    order(&format!("send {g4:x} u-to-g4"));
    std::thread::sleep(Duration::from_millis(500));
    order(&format!("send {g3:x} u-to-g3b"));
    std::thread::sleep(Duration::from_millis(500));

    // A network with four nodes has three slots: a fourth station is refused, not squeezed in.
    children.push(spawn("g5"));
    assert!(wait_in("g5.refused", 20), "a fourth station was not refused");

    order("quit");
    for mut c in children {
        let _ = c.wait();
    }

    let rx = |role: &str| -> Vec<String> {
        fs::read_to_string(dir.join(format!("{role}.rx")))
            .unwrap_or_default()
            .lines()
            .map(|l| l.to_string())
            .collect()
    };
    let (host, g1rx, g2rx, g3rx, g4rx) = (rx("host"), rx("g1"), rx("g2"), rx("g3"), rx("g4"));

    // Four players: each unicast reaches the station it names, and the others get nothing.
    assert!(g3rx.contains(&"u-to-g3".to_string()), "the packet for .4 never reached it: {g3rx:?}");
    assert!(!g2rx.contains(&"u-to-g3".to_string()), "the packet for .4 also reached .3: {g2rx:?}");
    assert!(!g1rx.contains(&"u-to-g3".to_string()), "the packet for .4 also reached .2: {g1rx:?}");
    assert!(g2rx.contains(&"u-to-g2".to_string()), "the packet for .3 never reached it: {g2rx:?}");
    assert!(!g3rx.contains(&"u-to-g2".to_string()), "the packet for .3 also reached .4: {g3rx:?}");

    // The reused slot belongs to its new player alone: the packet for it stops at .3, and the packet for
    // .4 does not leak there. This is the collision the clamp on the node slot used to cause.
    assert!(g4rx.contains(&"u-to-g4".to_string()), "the packet for the reused .3 never reached its new owner: {g4rx:?}");
    assert!(!g3rx.contains(&"u-to-g4".to_string()), "the packet for .3 also reached .4: {g3rx:?}");
    assert!(g3rx.contains(&"u-to-g3b".to_string()), "the packet for .4 never reached it after the churn: {g3rx:?}");
    assert!(!g4rx.contains(&"u-to-g3b".to_string()), "the packet for .4 also reached the reused .3: {g4rx:?}");

    // A station that is nobody's destination receives nothing at all.
    assert!(g1rx.is_empty(), "a station that was never addressed got packets: {g1rx:?}");
    assert!(host.is_empty(), "the host got packets that were addressed to stations: {host:?}");
}

/// The parent's wait, looking in the room directory (it has no `LINK_DIR` of its own).
#[allow(dead_code)]
fn wait_in_dir(dir: &std::path::Path, name: &str, secs: u64) -> bool {
    let until = Instant::now() + Duration::from_secs(secs);
    while Instant::now() < until {
        if dir.join(name).exists() {
            return true;
        }
        std::thread::sleep(Duration::from_millis(30));
    }
    false
}
