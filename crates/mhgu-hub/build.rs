fn main() {
    println!("cargo:rerun-if-changed=data");
    println!("cargo:rustc-check-cfg=cfg(local_quests)");
    if std::path::Path::new("data/quests.json").is_file() {
        println!("cargo:rustc-cfg=local_quests");
    }
}
