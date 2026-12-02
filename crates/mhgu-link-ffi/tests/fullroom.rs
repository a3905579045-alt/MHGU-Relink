//! A full network refuses a joiner instead of handing out an address twice.
//!
//! `accept_one` finds the first free node slot and answers `R_TOO_MANY_PLAYERS` when there is none;
//! before that the host clamped the slot index, so the second joiner of a one-slot network was given an
//! address that belonged to the first. Here the network is a two-node one (the host plus one station):
//! the first joiner takes slot 1, and the second must be turned away.
//!
//! This is a direct (LAN) join, not one through a hub: the hub has its own capacity check from the same
//! `NetworkInfo`, so going straight at the host is what exercises the host's own refusal.

use std::ffi::CString;
use std::fs;
use std::path::PathBuf;
use std::time::{Duration, Instant};

use mhgu_link_ffi::*;

fn room_dir() -> PathBuf {
    PathBuf::from(std::env::var("LINK_DIR").expect("LINK_DIR"))
}

/// A two-node `NetworkInfo`: the host and one station.
fn two_node_info() -> Vec<u8> {
    let mut i = vec![0u8; 0x480];
    i[0x4B] = 2; // network type: ldn
    i[0x66] = 2; // node max: two
    i[0x67] = 1; // node count
    i[0x68 + 4..0x68 + 10].copy_from_slice(&[0x02, 0, 0, 0x11, 0x22, 0x33]);
    i[0x68 + 0x0B] = 1;
    i
}

extern "C" fn on_packet(_p: *const MhguVPacket, _d: *const u8, _l: u32) {}
extern "C" fn on_aux(_d: *const u8, _l: u32) {}

fn run_host() {
    mhgu_ldn_set_delivery(Some(on_packet), Some(on_aux));
    let info = two_node_info();
    let name = CString::new("host").expect("name");
    let mut port = 0u16;
    assert!(mhgu_ldn_host(0, &mut port, name.as_ptr(), info.as_ptr(), info.len() as u32));
    fs::write(room_dir().join("port"), port.to_string()).expect("write the port");
    let until = Instant::now() + Duration::from_secs(20);
    while Instant::now() < until {
        mhgu_ldn_poll();
        std::thread::sleep(Duration::from_millis(10));
    }
    mhgu_ldn_leave();
}

fn join_role(role: &str) {
    mhgu_ldn_set_delivery(Some(on_packet), Some(on_aux));
    let port: u16 = fs::read_to_string(room_dir().join("port")).expect("port").trim().parse().expect("port");
    let addr = CString::new(format!("127.0.0.1:{port}")).expect("addr");
    let name = CString::new(role).expect("name");
    let info = two_node_info();
    let mut joined = false;
    let mut elapsed = Duration::ZERO;
    for _ in 0..40 {
        let t0 = Instant::now();
        if mhgu_ldn_join(addr.as_ptr(), name.as_ptr(), info.as_ptr(), info.len() as u32) {
            joined = true;
            break;
        }
        elapsed = t0.elapsed();
        std::thread::sleep(Duration::from_millis(100));
    }
    if joined {
        fs::write(room_dir().join(format!("{role}.ip")), mhgu_ldn_own_ip().to_string()).expect("ip");
        fs::write(room_dir().join(format!("{role}.joined")), b"").expect("mark");
        // Stay in the room until the test ends.
        let until = Instant::now() + Duration::from_secs(12);
        while Instant::now() < until {
            mhgu_ldn_poll();
            std::thread::sleep(Duration::from_millis(20));
        }
        assert!(mhgu_ldn_net_up(), "{role} lost the link while the other joiner was refused");
    } else {
        fs::write(room_dir().join(format!("{role}.refused")), elapsed.as_millis().to_string())
            .expect("mark the refusal");
    }
    mhgu_ldn_leave();
}

#[test]
fn a_full_two_node_network_refuses_the_second_station() {
    if let Ok(role) = std::env::var("LINK_ROLE") {
        if role == "host" {
            run_host();
        } else {
            join_role(&role);
        }
        return;
    }

    let dir = std::env::temp_dir().join(format!("mhgu-full-{}", std::process::id()));
    let _ = fs::remove_dir_all(&dir);
    fs::create_dir_all(&dir).expect("create the room's directory");
    let exe = std::env::current_exe().expect("this test binary");
    let spawn = |role: &str| {
        std::process::Command::new(&exe)
            .env("LINK_ROLE", role)
            .env("LINK_DIR", &dir)
            .arg("--exact")
            .arg("a_full_two_node_network_refuses_the_second_station")
            .arg("--nocapture")
            .spawn()
            .unwrap_or_else(|e| panic!("spawn {role}: {e}"))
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

    let mut host = spawn("host");
    assert!(wait_in("port", 20), "the host never started");

    let mut j1 = spawn("j1");
    assert!(wait_in("j1.joined", 20), "the first station never joined");
    let own: u32 = fs::read_to_string(dir.join("j1.ip")).expect("j1 ip").trim().parse().expect("ip");
    assert_eq!(own, 0xA9FE_0002, "the first station is not on .2");

    let mut j2 = spawn("j2");
    assert!(wait_in("j2.refused", 20), "the second station was not refused by a full network");
    // A refusal, not a link that never answers: the joiner hears it back straight away.
    let took: u128 = fs::read_to_string(dir.join("j2.refused")).expect("refusal").trim().parse().unwrap_or(u128::MAX);
    assert!(took < 1500, "the refusal took {took} ms: the joiner was left waiting for a WELCOME");

    let _ = j1.wait();
    let _ = j2.wait();
    let _ = host.kill();
    let _ = host.wait();
    assert!(!dir.join("j2.joined").exists(), "the second station was let in as well");
}
