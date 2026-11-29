//! Where the 193's viewer spends its time decoding (run by hand, not in
//! the suite: it is `#[ignore]`d):
//!
//!     RNSE_SDK=$PWD/../rnse-sdk-car PATH=$RNSE_SDK/tools/sh4-docker:$PATH \
//!     RNSE_PROFILE_STREAM=$PWD/work/streams1/MAP.264 RNSE_PROFILE_OUT=$PWD/work/profile-map.txt \
//!     [RNSE_PROFILE_CFLAGS="-O2"] cargo test --release --test profile -- --ignored --nocapture
//!
//! The viewer (-DAA_CRC, plus RNSE_PROFILE_CFLAGS) is built, started on
//! the emulated 193 with the stream on the bridge's card, and run until
//! every picture is decoded; the program counter is taken every 2000
//! cycles.  It prints the cycles per picture and each picture's CRC-32
//! (the same for any build that decodes right), and writes the samples
//! (address, count) to RNSE_PROFILE_OUT for tools/profile-report.py,
//! which names the functions from the ELF.  One instruction is one
//! cycle in the emulator: a count of instructions, not the unit's time
//! (its caches and memory are not in it).
use rnse::board::Model;
use rnse::machine::Machine;
use rnse::sh4::cpu::Stop;

fn card(stream: &std::path::Path) -> Vec<u8> {
    let root = std::path::Path::new(env!("CARGO_MANIFEST_DIR"));
    let dir = std::env::temp_dir().join(format!("rnse-profile-{}", std::process::id()));
    std::fs::create_dir_all(&dir).unwrap();
    let tool = dir.join("host");
    let src = root.join("src");
    let cc = std::process::Command::new("cc").args(["-O2", "-o"]).arg(&tool).arg(root.join("tests/host.c"))
        .arg(src.join("card.c")).arg(src.join("volume.c")).arg(src.join("crc.c")).arg(src.join("aap.c"))
        .arg(src.join("aastream.c")).output().unwrap();
    assert!(cc.status.success(), "{}", String::from_utf8_lossy(&cc.stderr));
    let image = dir.join("card.img");
    assert!(std::process::Command::new(&tool).arg(&image).arg(stream).status().unwrap().success());
    let card = std::fs::read(&image).unwrap();
    std::fs::remove_dir_all(&dir).ok();
    card
}

#[test]
#[ignore]
fn profile_the_viewer_on_the_193() {
    let root = std::path::Path::new(env!("CARGO_MANIFEST_DIR"));
    let sdk = std::env::var_os("RNSE_SDK").map(std::path::PathBuf::from).unwrap_or_else(|| root.join("../rnse-sdk"));
    let stream = std::path::PathBuf::from(std::env::var_os("RNSE_PROFILE_STREAM").expect("RNSE_PROFILE_STREAM"));
    let flags = format!("-DAA_CRC {}", std::env::var("RNSE_PROFILE_CFLAGS").unwrap_or_default());
    let out = std::process::Command::new("sh").arg(sdk.join("build.sh")).arg("193").arg(root.join("aaviewer"))
        .env("EXTRA_CFLAGS", &flags).output().unwrap();
    assert!(out.status.success(), "build: {}", String::from_utf8_lossy(&out.stderr));
    let program = std::fs::read(sdk.join("out/aaviewer-193.bin")).unwrap();
    std::fs::copy(sdk.join("out/aaviewer-193.elf"), root.join("work/profile.elf")).unwrap();

    let mut m = Machine::for_model(Model::Rnse193);
    m.scramble_ram();
    m.install_boot_stub("V575");
    m.board.load(0x09b6_0080, &program);
    m.cpu.reset();
    m.cpu.set_sr(0x7000_00f0);
    m.cpu.pc = u32::from_be_bytes([program[0], program[1], program[2], program[3]]);
    m.cpu.r[15] = 0x09c5_fff0;
    m.watchdog_always = true;
    assert!(m.insert_card(0, rnse::dev::sdhi::Card::from_bytes(card(&stream)).unwrap()));

    // The pictures in the stream: its access unit delimiters or slices
    // are not counted here; the viewer's lines are, until none comes for
    // two emulated seconds after the last.
    let ms = m.cycles_per_ms();
    let console = |m: &Machine| String::from_utf8_lossy(&m.console).into_owned();
    let frames = |m: &Machine| console(m).lines().filter(|l| l.starts_with("aaviewer: frame ")).count();
    let mut samples: std::collections::HashMap<u32, u64> = std::collections::HashMap::new();
    let (mut cycles, mut first_at, mut last_at, mut last_n, mut quiet) = (0u64, 0u64, 0u64, 0usize, 0u64);
    const STEP: u64 = 2000;
    while quiet < 2000 * ms && cycles < 400_000 * ms {
        assert_eq!(m.run(STEP), Stop::Budget, "{:?}: {}", m.cpu.fault, console(&m));
        cycles += STEP;
        let n = frames(&m);
        if n != last_n {
            if last_n == 0 {
                first_at = cycles;
            }
            last_n = n;
            last_at = cycles;
            quiet = 0;
        } else if n > 0 {
            quiet += STEP;
        }
        // (Between the first picture and the last: the decoding.)
        if n > 0 {
            *samples.entry(m.cpu.pc).or_default() += 1;
        }
    }
    let text = console(&m);
    let crcs: Vec<&str> = text.lines().filter_map(|l| l.strip_prefix("aaviewer: frame ")).collect();
    assert!(crcs.len() > 1, "{}", text);
    let per = (last_at - first_at) / (crcs.len() as u64 - 1);
    println!("{}: {} pictures, {} cycles a picture ({:.1} ms at 1 cycle/ns... as the emulator counts: {:.1} ms)",
        stream.display(), crcs.len(), per, per as f64 / 1e6, per as f64 / ms as f64);
    for c in &crcs {
        println!("frame {}", c);
    }
    if let Some(path) = std::env::var_os("RNSE_PROFILE_OUT") {
        let mut v: Vec<_> = samples.into_iter().collect();
        v.sort();
        let body: String = v.iter().map(|(pc, n)| format!("{:08x} {}\n", pc, n)).collect();
        std::fs::write(path, body).unwrap();
    }
}
