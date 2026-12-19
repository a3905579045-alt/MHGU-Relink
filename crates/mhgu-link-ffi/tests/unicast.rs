//! A unicast packet must reach the player it names and nobody else.
//!
//! The host is the only place a packet is copied, and `ldn.c`'s `host_route` only copies a unicast to
//! the peer whose address is the destination: `169.254.0.2 -> 169.254.0.3` lands on .3, not on .1 or .4.
//! Before that selection was in place every peer got a copy, which is what put another player's packets
//! into a station's sockets and cost it the session (2618-502).
//!
//! The link's state is one global per process, so every end of the room is this same test binary run
//! again with `LINK_ROLE` set: the hub runs here, and the host plus two stations are its children.

use std::ffi::CString;
use std::fs;
use std::path::PathBuf;
use std::sync::atomic::{AtomicU32, Ordering};
use std::sync::Mutex;
use std::time::{Duration, Instant};

use mhgu_link_ffi::*;

const HOST_IP: u32 = 0xA9FE_0001; // 169.254.0.1
const G1_IP: u32 = 0xA9FE_0002;
const G2_IP: u32 = 0xA9FE_0003;
const BROADCAST: u32 = 0xA9FE_00FF;
const NOT_A_NODE: u32 = 0xA9FE_0009;

/// What this end received, as the payload text of each packet.
static RX: Mutex<Vec<String>> = Mutex::new(Vec::new());
static RX_COUNT: AtomicU32 = AtomicU32::new(0);

extern "C" fn on_packet(_p: *const MhguVPacket, data: *const u8, len: u32) {
    let bytes = unsafe { std::slice::from_raw_parts(data, len as usize) };
    RX.lock().unwrap().push(String::from_utf8_lossy(bytes).into_owned());
    RX_COUNT.fetch_add(1, Ordering::SeqCst);
}

extern "C" fn on_aux(_d: *const u8, _l: u32) {}

/// A `NetworkInfo` the hub accepts (and the host's node 0 filled in): 4 nodes at most.
fn valid_info() -> Vec<u8> {
    let mut i = vec![0u8; 0x480];
    i[0x4B] = 2; // network type: ldn
    i[0x66] = 4; // node max
    i[0x67] = 1; // node count
    i[0x68 + 4..0x68 + 10].copy_from_slice(&[0x02, 0, 0, 0x11, 0x22, 0x33]); // node 0 MAC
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
        std::thread::sleep(Duration::from_millis(50));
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
    fs::write(room_dir().join(format!("{role}.rx")), got).expect("write this end's packets");
}

/// The host: hosts the link, lists it on the hub, then sends one packet of each kind.
fn run_host() {
    mhgu_ldn_set_direct(0); // every packet on the relay: the routing is what is under test
    mhgu_ldn_set_delivery(Some(on_packet), Some(on_aux));
    let info = valid_info();
    let name = CString::new("host").expect("name");
    let server = CString::new(std::env::var("HUB_ADDR").expect("HUB_ADDR")).expect("addr");
    let key = CString::new("hubtest").expect("key");
    let mut port = 0u16;
    assert!(mhgu_ldn_host(0, &mut port, name.as_ptr(), info.as_ptr(), info.len() as u32), "the host did not start");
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
    assert!(wait_for("both.ready", 40), "the stations never joined");

    std::thread::sleep(Duration::from_millis(500));
    send(G2_IP, "u3"); // the station in slot 2 only
    std::thread::sleep(Duration::from_millis(300));
    send(BROADCAST, "b1"); // everyone
    std::thread::sleep(Duration::from_millis(300));
    send(NOT_A_NODE, "u9"); // nobody: no such node

    // Keep polling: what the stations send comes back through the host's relay.
    let until = Instant::now() + Duration::from_secs(3);
    while Instant::now() < until {
        mhgu_ldn_poll();
        std::thread::sleep(Duration::from_millis(10));
    }
    write_rx("host");
    mhgu_ldn_leave();
}

/// A station: joins through the hub, then (the first one) sends a unicast for the other station and one
/// for the host.
fn run_guest(role: &str) {
    mhgu_ldn_set_direct(0);
    mhgu_ldn_set_delivery(Some(on_packet), Some(on_aux));
    let server_text = std::env::var("HUB_ADDR").expect("HUB_ADDR");
    let info = valid_info();
    let key = CString::new("hubtest").expect("key");
    let server = CString::new(server_text.clone()).expect("addr");
    let name = CString::new(role).expect("name");
    let room = mhgu_link::room_from_key("hubtest");

    let mut hubs = Vec::new();
    let until = Instant::now() + Duration::from_secs(20);
    while Instant::now() < until {
        if let Ok(list) = mhgu_link::Lobby::new(server_text.parse().expect("hub address"))
            .list(mhgu_protocol::LINK_PROTO_VERSION, room)
        {
            if !list.is_empty() {
                hubs = list;
                break;
            }
        }
        std::thread::sleep(Duration::from_millis(200));
    }
    let hub = hubs.iter().max_by_key(|h| h.id).expect("a hub to join").id;
    let entry = hubs.iter().find(|h| h.id == hub).expect("the hub entry");
    let code = entry.code;
    let code_ptr = if code.iter().any(|&b| b != 0) { code.as_ptr() } else { std::ptr::null() };
    let mut joined = false;
    for _ in 0..30 {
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
        std::thread::sleep(Duration::from_millis(200));
    }
    assert!(joined, "{role} could not join through the hub");
    mark(&format!("{role}.ready"));
    assert!(wait_for("both.ready", 40), "{role}: the room never assembled");

    if role == "g1" {
        std::thread::sleep(Duration::from_millis(1400)); // after the host's three packets
        send(G2_IP, "g2c"); // a station's unicast for the other station
        std::thread::sleep(Duration::from_millis(300));
        send(HOST_IP, "g2h"); // and one for the host itself
    }

    let until = Instant::now() + Duration::from_secs(if role == "g1" { 4 } else { 6 });
    while Instant::now() < until {
        mhgu_ldn_poll();
        std::thread::sleep(Duration::from_millis(10));
    }
    write_rx(role);
    mhgu_ldn_leave();
}

#[test]
fn unicast_stays_on_the_destination_peer() {
    if let Ok(role) = std::env::var("LINK_ROLE") {
        if role == "host" {
            run_host();
        } else {
            run_guest(&role);
        }
        return;
    }

    // The hub, in this process: a test needs no server running outside.
    let dir = std::env::temp_dir().join(format!("mhgu-unicast-{}", std::process::id()));
    let _ = fs::remove_dir_all(&dir);
    fs::create_dir_all(&dir).expect("create the room's directory");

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
            .arg("unicast_stays_on_the_destination_peer")
            .arg("--nocapture")
            .spawn()
            .unwrap_or_else(|e| panic!("spawn {role}: {e}"))
    };

    children.push(spawn("host"));
    assert!(wait_in(&dir, "host.ready", 30), "the host never listed itself");
    children.push(spawn("g1"));
    assert!(wait_in(&dir, "g1.ready", 30), "the first station never joined");
    children.push(spawn("g2"));
    assert!(wait_in(&dir, "g2.ready", 30), "the second station never joined");
    fs::write(dir.join("both.ready"), b"").expect("release the room");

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
    let (host, g1, g2) = (rx("host"), rx("g1"), rx("g2"));

    // A unicast for the second station reaches that station, and only that one.
    assert!(g2.contains(&"u3".to_string()), "the packet for .3 never reached it: {g2:?}");
    assert!(!g1.contains(&"u3".to_string()), "the packet for .3 also reached .2: {g1:?}");

    // A broadcast reaches both stations.
    assert!(g1.contains(&"b1".to_string()), "the broadcast never reached the first station: {g1:?}");
    assert!(g2.contains(&"b1".to_string()), "the broadcast never reached the second station: {g2:?}");

    // An address that is nobody's node goes nowhere.
    for (who, got) in [("host", &host), ("g1", &g1), ("g2", &g2)] {
        assert!(!got.contains(&"u9".to_string()), "a packet for an address no node owns reached {who}: {got:?}");
    }

    // A station's unicast for the other station does not land on the host.
    assert!(g2.contains(&"g2c".to_string()), "the first station's packet for .3 never reached it: {g2:?}");
    assert!(!host.contains(&"g2c".to_string()), "the packet for .3 was delivered to the host as well: {host:?}");
    assert!(!g1.contains(&"g2c".to_string()), "the sender got its own packet back: {g1:?}");

    // A station's unicast for the host reaches the host, and nothing else.
    assert!(host.contains(&"g2h".to_string()), "the packet for the host never reached it: {host:?}");
    assert!(!g2.contains(&"g2h".to_string()), "the packet for the host also reached the other station: {g2:?}");
}

/// The parent's version of the stations' wait: it has no `LINK_DIR`, so it looks in the room
/// directory itself.
fn wait_in(dir: &std::path::Path, name: &str, secs: u64) -> bool {
    let until = Instant::now() + Duration::from_secs(secs);
    while Instant::now() < until {
        if dir.join(name).exists() {
            return true;
        }
        std::thread::sleep(Duration::from_millis(50));
    }
    false
}
