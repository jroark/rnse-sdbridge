//! Android Auto in the stock software of the 193 (`aastock/`): the
//! program packed behind the stock module APFM with the viewer
//! (`rnse staged`), the stock software started with it, and the
//! take-over: MEDIA held starts the viewer from flash, which finds the
//! bridge's card in the slot the unit calls 2 and decodes its stream.
//!
//!     RNSE_DISC=/path/NA_FW_0320_0350.iso cargo test --release --test aastock -- --nocapture
//!
//! Needs `RNSE_DISC` (an update disc with V575 software 0320: firmware,
//! never committed), an SH-4 GCC and a host C compiler; without any of
//! them the tests return at once and pass, which proves nothing.  The
//! installation by the disc's own loader is rnse's test
//! (`program_behind_apfm_is_installed_and_called`); here the modules go
//! into flash as the loader leaves them.

use rnse::board::Model;
use rnse::fw;
use rnse::machine::Machine;
use rnse::sh4::cpu::Stop;

fn disc() -> Option<Vec<u8>> {
    std::fs::read(std::env::var_os("RNSE_DISC")?).ok()
}

/// The variant of the disc the tests are for: V575 (North America), or
/// RNSE_AASTOCK_VARIANT (V574, VB48 of a European disc).
fn variant() -> String {
    std::env::var("RNSE_AASTOCK_VARIANT").unwrap_or_else(|_| "V575".into())
}

/// The header of aastock/builds/ for an OS module's version (build.sh's
/// STOCK), if aastock knows that build: V575 10AA has everything where
/// 1050 has it.
fn stock(version: &str) -> Option<String> {
    let name = if version == "V57510AA" { "V5751050" } else { version };
    std::path::Path::new(env!("CARGO_MANIFEST_DIR")).join(format!("aastock/builds/{}.h", name)).exists().then(|| name.to_string())
}

/// The same for the disc's variant.
fn stock_of_disc() -> Option<String> {
    let image = disc()?;
    let variants = fw::load_variants(&image).ok()?;
    let v = variants.iter().find(|v| v.name == variant())?;
    stock(&v.module("OSM")?.version)
}

/// The viewer for the 193 (-DAA_CRC) and aastock with it behind:
/// the take-over build, or the one that shows Android Auto beside the
/// stock software (-DAA_BESIDE).
fn build_as(beside: bool) -> Option<Vec<u8>> {
    static BUILT: std::sync::Mutex<[Option<Option<Vec<u8>>>; 2]> = std::sync::Mutex::new([None, None]);
    let mut built = BUILT.lock().unwrap();
    if let Some(program) = &built[beside as usize] {
        return program.clone();
    }
    // RNSE_AASTOCK_FLAGS: more of the viewer's options for a run (its
    // YCbCr pictures: "-DAA_YUV=1 -DAA_YUV_SQ").
    let flags = format!("-DAA_CRC {}", std::env::var("RNSE_AASTOCK_FLAGS").unwrap_or_default());
    let program = (|| {
        let here = std::path::Path::new(env!("CARGO_MANIFEST_DIR"));
        let sdk = std::env::var_os("RNSE_SDK").map(std::path::PathBuf::from).unwrap_or_else(|| here.join("../rnse-sdk"));
        let sdk = sdk.canonicalize().ok()?;
        let out = std::process::Command::new("sh").arg(sdk.join("build.sh")).arg("193").arg(here.join("aaviewer"))
            .env("EXTRA_CFLAGS", &flags).current_dir(&sdk).output().ok()?;
        if !out.status.success() {
            let text = String::from_utf8_lossy(&out.stderr);
            assert!(text.contains("gcc: not found") || text.contains("gcc: command not found"), "build: {}", text);
            return None;
        }
        let viewer = std::env::temp_dir().join(format!("rnse-aastock-viewer-{}.bin", std::process::id()));
        std::fs::copy(sdk.join("out/aaviewer-193.bin"), &viewer).unwrap();
        // The ordinary build back, for whoever takes it from there.
        let _ = std::process::Command::new("sh").arg(sdk.join("build.sh")).arg("193").arg(here.join("aaviewer")).current_dir(&sdk).output();
        let out = std::process::Command::new("sh").arg(here.join("aastock/build.sh")).arg(&viewer)
            .env("EXTRA_CFLAGS", &flags).env("RNSE_SDK", &sdk).env("STOCK", stock_of_disc().unwrap_or_else(|| "V5751050".into()))
            .envs(beside.then_some(("BESIDE", "1"))).output().unwrap();
        std::fs::remove_file(&viewer).ok();
        assert!(out.status.success(), "aastock/build.sh: {}", String::from_utf8_lossy(&out.stderr));
        Some(std::fs::read(here.join("aastock/out/aastock.bin")).unwrap())
    })();
    built[beside as usize] = Some(program.clone());
    program
}

fn build() -> Option<Vec<u8>> {
    build_as(false)
}

/// The bridge's card with a stream in it, from its host test program
/// (as tests/aaviewer.rs makes it).
fn card(stream: &std::path::Path) -> Option<Vec<u8>> {
    card_with_sound(stream, 0)
}

/// The same with `ms` of the phone's sound in it (tests/host.c: a tone
/// of 1 kHz, the left half as loud as the right), if not 0.
fn card_with_sound(stream: &std::path::Path, ms: u32) -> Option<Vec<u8>> {
    let root = std::path::Path::new(env!("CARGO_MANIFEST_DIR"));
    static N: std::sync::atomic::AtomicU32 = std::sync::atomic::AtomicU32::new(0);
    let n = N.fetch_add(1, std::sync::atomic::Ordering::Relaxed);
    let dir = std::env::temp_dir().join(format!("rnse-aastock-{}-{}", std::process::id(), n));
    std::fs::create_dir_all(&dir).unwrap();
    let tool = dir.join("host");
    let src = root.join("src");
    let cc = std::process::Command::new("cc").args(["-O2", "-o"]).arg(&tool).arg(root.join("tests/host.c"))
        .arg(src.join("card.c")).arg(src.join("volume.c")).arg(src.join("crc.c")).arg(src.join("aap.c"))
        .arg(src.join("aastream.c")).output().ok()?;
    assert!(cc.status.success(), "{}", String::from_utf8_lossy(&cc.stderr));
    let image = dir.join("card.img");
    let mut run = std::process::Command::new(&tool);
    run.arg(&image).arg(stream);
    if ms > 0 {
        run.arg(ms.to_string());
    }
    assert!(run.status().unwrap().success());
    let card = std::fs::read(&image).unwrap();
    std::fs::remove_dir_all(&dir).ok();
    Some(card)
}

/// Whether the bridge's card says a phone is there with its video
/// under way: the flags of AALINK.BIN's first sector (aaviewer/aalink.h;
/// the file begins at sector 16801, src/volume.c).
fn phone(card: &mut [u8], there: bool) {
    let at = 16801 * 512;
    assert_eq!(&card[at..at + 4], b"AALC");
    card[at + 20..at + 22].copy_from_slice(&(if there { 3u16 } else { 0 }).to_be_bytes());
}

/// The same of the card in the unit's slot 2, as a bridge changes it.
fn phone_in_slot(m: &mut Machine, there: bool) {
    phone(m.cpu.io.navi.as_mut().unwrap().sdhi.cards[0].as_mut().unwrap().image_mut().unwrap(), there);
}

fn crcs(m: &Machine) -> Vec<String> {
    console(m).lines().filter_map(|l| l.trim_start_matches("[fw] ").strip_prefix("aaviewer: frame "))
        .filter_map(|l| l.split(" crc ").nth(1)).map(|c| c.trim().to_ascii_lowercase()).collect()
}

/// The viewer's pictures after the take-over, each frame's CRC-32 as
/// ffmpeg's.
fn decodes(m: &mut Machine, from: &str) {
    let root = std::path::Path::new(env!("CARGO_MANIFEST_DIR"));
    let want: Vec<String> = std::fs::read_to_string(root.join("tests/data/margin.crc")).unwrap()
        .lines().map(|l| l.trim().to_ascii_lowercase()).filter(|l| !l.is_empty()).collect();
    let ms = m.cycles_per_ms();
    for _ in 0..600 {
        if crcs(m).len() >= want.len() {
            break;
        }
        assert_eq!(m.run(100 * ms), Stop::Budget, "{:?}: {}", m.cpu.fault, console(m));
    }
    let text = console(m);
    let tail = &text[text.find(from).expect("the take-over in the log")..];
    println!("{}", tail);
    if let Some(path) = std::env::var_os("RNSE_AASTOCK_SHOT") {
        let (w, h, rgb) = m.render();
        std::fs::write(path, rnse::png::encode_rgb(w, h, &rgb)).unwrap();
    }
    assert!(tail.contains("BRIDGE IN SLOT 2"), "{}", tail);
    let got = crcs(m);
    assert_eq!(got.len(), want.len(), "{}", tail);
    for (i, (g, w)) in got.iter().zip(want.iter()).enumerate() {
        assert_eq!(g.trim_start_matches('0'), w.trim_start_matches('0'), "frame {}: {}", i, tail);
    }
}

fn console(m: &Machine) -> String {
    String::from_utf8_lossy(&m.console).into_owned()
}

/// The stock software with aastock behind APFM, the bridge's card in
/// the unit's slot 2, started as the boot ROM starts it.
fn started(image: &[u8], program: &[u8], card: Option<Vec<u8>>) -> Machine {
    let new = fw::staged_disc(image, variant().as_str(), program).unwrap();
    let variants = fw::load_variants(&new).unwrap();
    let v = variants.iter().find(|v| v.name == variant().as_str()).unwrap();
    let index = fw::IndexInfo::from_disc(&new, variant().as_str()).unwrap();
    let mut m = Machine::for_model(Model::Rnse193);
    m.echo_console = std::env::var_os("RNSE_LINK_ECHO").is_some();
    // The caches as on a unit (the program is in RAM the processor
    // caches with copy-back, and the sound and display hardware read
    // that RAM past the cache), unless RNSE_AASTOCK_NOCACHE.
    if std::env::var_os("RNSE_AASTOCK_NOCACHE").is_none() {
        m.cache_model();
    }
    m.install_boot_stub(variant().as_str());
    m.install(v, &index);
    if let Some(card) = card {
        assert!(m.insert_card(0, rnse::dev::sdhi::Card::from_bytes(card).unwrap()));
    }
    m.set_ignition(true);
    m.start_os(v).unwrap();
    m.hook_printf({ let osm = v.module("OSM").unwrap(); Machine::known_printf(&osm.version).or_else(|| Machine::find_printf(osm)).unwrap() });
    m
}

fn press(m: &mut Machine, key: &str, ms: u64) {
    assert!(m.panel_key(key, true));
    assert_eq!(m.run(ms * m.cycles_per_ms()), Stop::Budget, "{:?}", m.cpu.fault);
    assert!(m.panel_key(key, false));
}

/// MEDIA held for a second and a half, no phone at the bridge: the
/// stock software stops and the viewer, copied from flash, comes up;
/// the phone's pictures are shown when it is there.  A short MEDIA
/// before that is the stock software's own key and starts nothing.
#[test]
fn aa_takes_over_on_long_media() {
    let Some(image) = disc() else { return };
    if !fw::load_variants(&image).unwrap().iter().any(|v| v.name == variant().as_str() && v.module("OSM").is_some_and(|m| stock(&m.version).is_some())) {
        return;
    }
    let root = std::path::Path::new(env!("CARGO_MANIFEST_DIR"));
    let Some(program) = build() else { return };
    let Some(mut card) = card(&root.join("tests/data/margin.264")) else { return };
    phone(&mut card, false);

    let mut m = started(&image, &program, Some(card));
    let ms = m.cycles_per_ms();
    assert_eq!(m.run(30_000 * ms), Stop::Budget, "{:?}", m.cpu.fault);
    let text = console(&m);
    assert!(text.contains("aastock: started") && text.contains("aastock: the bridge is in slot 2"), "{}", text);
    let before = m.render().2;
    press(&mut m, "MEDIA", 300);
    assert_eq!(m.run(4_000 * ms), Stop::Budget, "{:?}", m.cpu.fault);
    assert!(!console(&m).contains("takes over"), "a short MEDIA started the viewer");
    assert_ne!(before, m.render().2, "the stock software did not take the short MEDIA");

    press(&mut m, "MEDIA", 1_600);
    assert!(console(&m).contains("aastock: MEDIA held"), "{}", console(&m));
    phone_in_slot(&mut m, true);
    decodes(&mut m, "aastock: MEDIA held");
}

/// A phone comes to the bridge while the stock software runs: our task
/// among the stock software's sees it in the bridge's first sector,
/// read through the stock driver, and the viewer takes over by itself.
/// Until then the screens are the stock software's.
#[test]
fn aa_starts_when_the_phone_arrives() {
    let Some(image) = disc() else { return };
    if !fw::load_variants(&image).unwrap().iter().any(|v| v.name == variant().as_str() && v.module("OSM").is_some_and(|m| stock(&m.version).is_some())) {
        return;
    }
    let root = std::path::Path::new(env!("CARGO_MANIFEST_DIR"));
    let Some(program) = build() else { return };
    let Some(mut card) = card(&root.join("tests/data/margin.264")) else { return };
    phone(&mut card, false);

    let mut m = started(&image, &program, Some(card));
    let ms = m.cycles_per_ms();
    assert_eq!(m.run(30_000 * ms), Stop::Budget, "{:?}", m.cpu.fault);
    let before = m.render().2;
    press(&mut m, "SETUP", 300);
    assert_eq!(m.run(10_000 * ms), Stop::Budget, "{:?}", m.cpu.fault);
    assert_ne!(before, m.render().2, "the stock software did not take SETUP");
    let text = console(&m);
    assert!(text.contains("aastock: the bridge is in slot 2") && !text.contains("takes over"), "{}", text);

    phone_in_slot(&mut m, true);
    assert_eq!(m.run(1_500 * ms), Stop::Budget, "{:?}", m.cpu.fault);
    assert!(console(&m).contains("aastock: a phone at the bridge"), "{}", console(&m));
    decodes(&mut m, "aastock: a phone at the bridge");
}

/// Without a bridge and without the key the unit is the stock unit:
/// two minutes with keys, no fault, its screens as without the program.
#[test]
fn stock_unchanged_without_bridge() {
    let Some(image) = disc() else { return };
    if !fw::load_variants(&image).unwrap().iter().any(|v| v.name == variant().as_str() && v.module("OSM").is_some_and(|m| stock(&m.version).is_some())) {
        return;
    }
    let Some(program) = build() else { return };
    let variants = fw::load_variants(&image).unwrap();
    let v = variants.iter().find(|v| v.name == variant().as_str()).unwrap();
    let index = fw::IndexInfo::from_disc(&image, variant().as_str()).unwrap();
    let mut stock = Machine::for_model(Model::Rnse193);
    stock.echo_console = false;
    stock.install_boot_stub(variant().as_str());
    stock.install(v, &index);
    stock.set_ignition(true);
    stock.start_os(v).unwrap();
    let mut with = started(&image, &program, None);
    let ms = with.cycles_per_ms();
    for (at, key) in [(30_000u64, "SETUP"), (40_000, "RETURN"), (50_000, "MEDIA"), (65_000, "RADIO"), (80_000, "NAV"), (100_000, "INFO")] {
        for m in [&mut with, &mut stock] {
            let now = m.cpu.cycles / ms;
            assert_eq!(m.run((at - now) * ms), Stop::Budget, "{:?}", m.cpu.fault);
            press(m, key, 300);
        }
        for m in [&mut with, &mut stock] {
            assert_eq!(m.run(5_000 * ms), Stop::Budget, "{:?}", m.cpu.fault);
        }
        assert!(with.render().2 == stock.render().2, "the screen after {} with the program and without", key);
    }
    let text = console(&with);
    assert!(text.contains("aastock: started") && !text.contains("takes over") && !text.contains("malloc error"), "{}", text);
}

/// Android Auto beside the stock software (the build with BESIDE=1):
/// the viewer itself as a task among the stock software's, reading the
/// bridge through the stock driver and drawing on a plane of its own.
/// The phone's pictures are decoded with the stock software running,
/// each frame's CRC-32 as ffmpeg's, and come in front by themselves;
/// MEDIA held gives the stock screens back, untouched, and its keys.
#[test]
fn aa_beside_stock_decodes() {
    let Some(image) = disc() else { return };
    if !fw::load_variants(&image).unwrap().iter().any(|v| v.name == variant().as_str() && v.module("OSM").is_some_and(|m| stock(&m.version).is_some())) {
        return;
    }
    let root = std::path::Path::new(env!("CARGO_MANIFEST_DIR"));
    let Some(program) = build_as(true) else { return };
    let Some(card) = card(&root.join("tests/data/margin.264")) else { return };
    let want: Vec<String> = std::fs::read_to_string(root.join("tests/data/margin.crc")).unwrap()
        .lines().map(|l| l.trim().to_ascii_lowercase()).filter(|l| !l.is_empty()).collect();

    // The stock software's screen with the same program and no bridge.
    let mut alone = started(&image, &program, None);
    let ms = alone.cycles_per_ms();
    assert_eq!(alone.run(30_000 * ms), Stop::Budget, "{:?}", alone.cpu.fault);
    let stock = alone.render().2;
    assert!(!console(&alone).contains("Android Auto in front"), "in front without a bridge: {}", console(&alone));

    // The bridge as on a unit: wired to the slot with no card in it,
    // so that the stock software sees none and leaves the slot alone.
    let mut m = started(&image, &program, Some(card));
    m.cpu.io.navi.as_mut().unwrap().sdhi.undetected[0] = true;
    for _ in 0..600 {
        if crcs(&m).len() >= want.len() {
            break;
        }
        assert_eq!(m.run(100 * ms), Stop::Budget, "{:?}: {}", m.cpu.fault, console(&m));
    }
    assert_eq!(m.run(30_000 * ms), Stop::Budget, "{:?}", m.cpu.fault);
    let text = console(&m);
    let got = crcs(&m);
    assert_eq!(got.len(), want.len(), "{}", text);
    for (i, (g, w)) in got.iter().zip(want.iter()).enumerate() {
        assert_eq!(g.trim_start_matches('0'), w.trim_start_matches('0'), "frame {}: {}", i, text);
    }
    assert!(console(&m).contains("aastock: Android Auto in front"), "{}", console(&m));
    if let Some(path) = std::env::var_os("RNSE_AASTOCK_SHOT") {
        let (w, h, rgb) = m.render();
        std::fs::write(path, rnse::png::encode_rgb(w, h, &rgb)).unwrap();
    }
    assert!(m.render().2 != stock, "the phone's picture is not on the screen");
    assert!(!console(&m).contains("sd2_state = 2"), "the stock software took the bridge for a card of its own: {}", console(&m));

    // The stock software went on meanwhile, and has its screens and keys
    // back (a key that is Android Auto's while that is in front first:
    // the stock software is to know nothing of it).
    press(&mut m, "NEXT", 300);
    assert_eq!(m.run(2_000 * ms), Stop::Budget, "{:?}", m.cpu.fault);
    press(&mut m, "MEDIA", 1_700);
    assert_eq!(m.run(2_000 * ms), Stop::Budget, "{:?}", m.cpu.fault);
    assert!(console(&m).contains("aastock: the stock screens in front"), "{}", console(&m));
    assert!(m.render().2 == stock, "the stock screen is not as it was before Android Auto was in front");
    press(&mut m, "SETUP", 300);
    assert_eq!(m.run(5_000 * ms), Stop::Budget, "{:?}", m.cpu.fault);
    assert!(m.render().2 != stock, "SETUP afterwards is the stock software's");
    assert!(!console(&m).contains("malloc error"), "{}", console(&m));
}

/// The phone's sound beside the stock software: out of the chip's
/// sound interface as from the loader's viewer, with the amplifier
/// asked for it through the stock software's own line to the radio
/// processor while Android Auto is in front, and the stock software's
/// source (the tuner) asked back when its screens are.
#[test]
fn the_phone_s_sound_beside_the_stock_software() {
    use rnse::dev::radio::Radio;
    let Some(image) = disc() else { return };
    if !fw::load_variants(&image).unwrap().iter().any(|v| v.name == variant().as_str() && v.module("OSM").is_some_and(|m| stock(&m.version).is_some())) {
        return;
    }
    let root = std::path::Path::new(env!("CARGO_MANIFEST_DIR"));
    let Some(program) = build_as(true) else { return };
    let Some(card) = card_with_sound(&root.join("tests/data/margin.264"), 30_000) else { return };
    let mut m = started(&image, &program, Some(card));
    m.cpu.io.navi.as_mut().unwrap().sdhi.undetected[0] = true;
    m.speaker = Some(Vec::new());
    m.trace_serial = std::env::var_os("RNSE_AASTOCK_SERIAL").is_some();
    let ms = m.cycles_per_ms();
    // The stock software's start, on its tuner: the amplifier is left
    // to it for that long, phone or not.
    assert_eq!(m.run(12_000 * ms), Stop::Budget, "{:?}", m.cpu.fault);
    assert_eq!(m.radio.source, 3, "the tuner while the stock software starts");
    for _ in 0..700 {
        if console(&m).contains("the phone's sound has the amplifier") {
            break;
        }
        assert_eq!(m.run(100 * ms), Stop::Budget, "{:?}: {}", m.cpu.fault, console(&m));
    }
    assert_eq!(m.run(8_000 * ms), Stop::Budget, "{:?}", m.cpu.fault);
    let text = console(&m);
    assert!(text.contains("the phone's sound has the amplifier (it had source 3, volume 7)"), "{}", text);
    assert!(!text.contains("the amplifier asked back"), "the stock software asked for its own source again: {}", text);
    assert_eq!(m.radio.source, Radio::SOURCE_DECODER, "{}", text);
    let heard = m.speaker.take().unwrap();
    let right: Vec<i16> = heard.iter().skip(1).step_by(2).copied().collect();
    // (Half a minute of tone from the bridge, of which the amplifier
    // plays what comes once it has been asked, at the stock software's
    // volume: quiet.)
    let loudest = right.iter().map(|v| v.unsigned_abs()).max().unwrap_or(0);
    assert!(loudest > 40, "no tone ({} samples, the loudest {}): {}", right.len(), loudest, text);
    let from = right.iter().position(|v| v.unsigned_abs() > loudest / 2).unwrap();
    let tone = &right[from..(from + 88_200).min(right.len())];
    assert!(tone.len() >= 44_100, "only {} samples of the tone: {}", tone.len(), text);
    // The stock software must not be made to set its planes anew while
    // the phone's sound has the amplifier (on a bench 193 it did, every
    // five seconds, and its screens flashed through: 2026-11-29): the
    // order of the planes stays as aastock put it for half a minute.
    {
        let mut changes = Vec::new();
        for i in 0..30_000u32 {
            assert_eq!(m.run(ms), Stop::Budget, "{:?}", m.cpu.fault);
            let dppr = m.cpu.io.navi.as_ref().unwrap().du32(0x18);
            if dppr & 15 != 0xb {
                changes.push((i, dppr));
            }
        }
        assert!(changes.is_empty(), "the stock software put its own planes in front {} times: {:08x?}", changes.len(), &changes[..changes.len().min(12)]);
    }
    // And the stock software's volume knob is the phone's too.
    assert!(m.panel_knob("volume", 5));
    assert_eq!(m.run(2_000 * ms), Stop::Budget, "{:?}", m.cpu.fault);
    assert_eq!((m.radio.source, m.radio.volume), (Radio::SOURCE_DECODER, 12), "the knob's volume, the phone's sound still");
    let pitches: Vec<u32> = tone.chunks(22_050).map(|c| 2 * c.windows(2).filter(|w| w[0] < 0 && w[1] >= 0).count() as u32).collect();
    // (The card here gives the sound as fast as it is read, and what
    // comes before the amplifier is the phone's is not played: the end
    // of the tone is heard, of which one whole half second at least.)
    assert!(pitches.iter().any(|p| p.abs_diff(1000) <= 8), "1 kHz for half a second: {:?}", pitches);
    // The stock screens back: the tuner again.
    press(&mut m, "MEDIA", 1_700);
    assert_eq!(m.run(3_000 * ms), Stop::Budget, "{:?}", m.cpu.fault);
    let text = console(&m);
    assert!(text.contains("aastock: the amplifier back at source 3"), "{}", text);
    assert_eq!(m.radio.source, 3, "{}", text);
    assert!(!text.contains("malloc error"), "{}", text);
}

/// The steering wheel's keys with Android Auto in front: the car's
/// message 0x5C3, which the stock software takes with its own mailbox,
/// read where that mailbox has it and sent to the phone; nothing of it
/// while the stock software's screens are in front.
#[test]
fn the_steering_wheel_s_keys_beside_the_stock_software() {
    use rnse::dev::hcan::Frame;
    let Some(image) = disc() else { return };
    if !fw::load_variants(&image).unwrap().iter().any(|v| v.name == variant().as_str() && v.module("OSM").is_some_and(|m| stock(&m.version).is_some())) {
        return;
    }
    let root = std::path::Path::new(env!("CARGO_MANIFEST_DIR"));
    let Some(program) = build_as(true) else { return };
    let Some(card) = card(&root.join("tests/data/margin.264")) else { return };
    let mut m = started(&image, &program, Some(card));
    m.cpu.io.navi.as_mut().unwrap().sdhi.undetected[0] = true;
    let ms = m.cycles_per_ms();
    for _ in 0..600 {
        if console(&m).contains("aastock: Android Auto in front") {
            break;
        }
        assert_eq!(m.run(100 * ms), Stop::Budget, "{:?}: {}", m.cpu.fault, console(&m));
    }
    assert_eq!(m.run(25_000 * ms), Stop::Budget, "{:?}", m.cpu.fault);
    let keys = |m: &Machine, from: usize| -> Vec<u32> {
        String::from_utf8_lossy(&m.console[from..]).lines().filter_map(|l| l.split("aaviewer: input ").nth(1))
            .map(|c| u32::from_str_radix(c.trim(), 16).unwrap() & 0x3ff).filter(|w| w & 0x300 == 0).collect()
    };
    let at = m.console.len();
    // Seek up (the faceplate's NEXT), let go; the thumbwheel's next
    // track; the voice key of the other set.
    for frame in [[0x39u8, 0x04], [0x39, 0x00], [0x39, 0x0b], [0x39, 0x00], [0x3a, 0x1a], [0x3a, 0x00]] {
        m.can_send_cyclic(Frame::new(0x5c3, &frame), 100);
        assert_eq!(m.run(400 * ms), Stop::Budget, "{:?}: {}", m.cpu.fault, console(&m));
    }
    assert_eq!(m.run(500 * ms), Stop::Budget);
    let got = keys(&m, at);
    assert_eq!(got.len(), 6, "three keys down and up: {:x?}: {}", got, console(&m));
    assert!(got.chunks(2).all(|c| c[0] == (c[1] | 1) && c[1] & 1 == 0), "{:x?}", got);
    assert_eq!(got[0], got[2], "seek up and the thumbwheel's next are the same key for the phone: {:x?}", got);
    assert_ne!(got[4], got[0], "the voice key is another: {:x?}", got);
    // With the stock software's screens in front the wheel is its own.
    press(&mut m, "MEDIA", 1_700);
    assert_eq!(m.run(2_000 * ms), Stop::Budget, "{:?}", m.cpu.fault);
    let at = m.console.len();
    for frame in [[0x39u8, 0x0b], [0x39, 0x00]] {
        m.can_send_cyclic(Frame::new(0x5c3, &frame), 100);
        assert_eq!(m.run(400 * ms), Stop::Budget, "{:?}", m.cpu.fault);
    }
    assert!(keys(&m, at).is_empty(), "a key for the phone with the stock screens in front: {:x?}", keys(&m, at));
}

/// The SD host shared.  A card with an MP3 file in one slot is the
/// stock software's, the bridge wired to the other is ours, and both
/// are behind one host: the stock software plays the file (the two
/// tones of rnse's tests/data/tones.mp3, each where it belongs, without
/// a gap) while the viewer goes on reading the bridge, each in its turn
/// under the stock driver's own lock.
#[test]
fn mp3_plays_while_the_bridge_is_read() {
    let Some(image) = disc() else { return };
    if !fw::load_variants(&image).unwrap().iter().any(|v| v.name == variant().as_str() && v.module("OSM").is_some_and(|m| stock(&m.version).is_some())) {
        return;
    }
    let root = std::path::Path::new(env!("CARGO_MANIFEST_DIR"));
    let Some(program) = build_as(true) else { return };
    let Some(card) = card(&root.join("tests/data/margin.264")) else { return };
    let song = std::fs::read(root.join("tests/data/tones.mp3")).unwrap();
    let music = rnse::fat::card("MUSIC", &[rnse::fat::Entry::file("TONES.MP3", song)], None).unwrap();

    // (The slots the other way round from a unit, where the bridge is
    // at slot 2: the emulated stock software does not get a card in
    // the emulator's second slot started, with or without this
    // program, and the viewer looks for the bridge in both.)
    let mut m = started(&image, &program, Some(music));
    {
        let host = &mut m.cpu.io.navi.as_mut().unwrap().sdhi;
        host.cards[1] = Some(rnse::dev::sdhi::Card::from_bytes(card).unwrap());
        host.undetected[1] = true;
    }
    let ms = m.cycles_per_ms();
    assert_eq!(m.run(30_000 * ms), Stop::Budget, "{:?}", m.cpu.fault);
    assert_eq!(crcs(&m).len(), 12, "the phone's pictures: {}", console(&m));
    assert!(console(&m).contains("aastock: Android Auto in front"), "{}", console(&m));
    let reads = |m: &Machine| m.cpu.io.navi.as_ref().unwrap().sdhi.commands.iter().filter(|c| c.0 == 18).count();

    // The stock screens in front, and its player started on the card.
    press(&mut m, "MEDIA", 1_700);
    assert_eq!(m.run(2_000 * ms), Stop::Budget, "{:?}", m.cpu.fault);
    for (key, wait) in [("MEDIA", 3_000), ("SOFT_TR", 3_000)] {
        press(&mut m, key, 200);
        assert_eq!(m.run(wait * ms), Stop::Budget, "{:?}", m.cpu.fault);
    }
    assert!(m.panel_knob("main", 1));
    assert_eq!(m.run(1_500 * ms), Stop::Budget, "{:?}", m.cpu.fault);
    press(&mut m, "SELECT", 200);
    for _ in 0..60 {
        assert_eq!(m.run(250 * ms), Stop::Budget, "{:?}", m.cpu.fault);
        if m.cpu.io.navi.as_ref().unwrap().audio.running {
            break;
        }
    }
    assert_eq!(m.run(1_000 * ms), Stop::Budget, "{:?}", m.cpu.fault);
    if let Some(path) = std::env::var_os("RNSE_AASTOCK_SHOT") {
        let (w, h, rgb) = m.render();
        std::fs::write(path, rnse::png::encode_rgb(w, h, &rgb)).unwrap();
    }
    let text = console(&m);
    assert!(text.contains("finf.filename=[TONES.MP3]"), "not playing:\n{}", text);
    assert!(m.cpu.io.navi.as_ref().unwrap().audio.running, "nothing is being sent to the sound interface");

    let before = reads(&m);
    m.speaker = Some(Vec::new());
    assert_eq!(m.run(2_000 * ms), Stop::Budget, "{:?}", m.cpu.fault);
    let heard = m.speaker.take().unwrap();
    assert!(reads(&m) > before + 20, "the bridge was read {} times in the two seconds", reads(&m) - before);
    let seconds = heard.len() as f64 / 88_200.0;
    assert!((1.95..=2.05).contains(&seconds), "{} s of sound", seconds);
    let heard = &heard[8820..];
    let seconds = heard.len() as f64 / 88_200.0;
    for (channel, want) in [(0, 440.0), (1, 880.0)] {
        let side: Vec<i16> = heard.chunks(2).map(|p| p[channel]).collect();
        let loudest = side.iter().map(|s| s.unsigned_abs()).max().unwrap_or(0);
        assert!(loudest > 30, "channel {} is silent (its loudest sample {})", channel, loudest);
        let crossings = side.windows(2).filter(|w| (w[0] < 0) != (w[1] < 0)).count() as f64;
        let hz = crossings / 2.0 / seconds;
        assert!((hz - want).abs() < want * 0.02, "channel {}: {} Hz, not {}", channel, hz, want);
    }
    let text = console(&m);
    assert!(!text.contains("SDC_ERROR") && !text.contains("malloc error"), "{}", text);
}

/// The same build without a bridge: MEDIA held puts the viewer's
/// screen (its text, waiting for a bridge) in front of the stock
/// software's and held again takes it away; in between the stock
/// software is shown no key and its screen is as it was; afterwards
/// its keys are its own again, a short MEDIA included.
#[test]
fn beside_long_media_toggles_and_the_keys_stay_out() {
    let Some(image) = disc() else { return };
    if !fw::load_variants(&image).unwrap().iter().any(|v| v.name == variant().as_str() && v.module("OSM").is_some_and(|m| stock(&m.version).is_some())) {
        return;
    }
    let Some(program) = build_as(true) else { return };
    let mut m = started(&image, &program, None);
    let ms = m.cycles_per_ms();
    assert_eq!(m.run(30_000 * ms), Stop::Budget, "{:?}", m.cpu.fault);
    let stock = m.render().2;
    // The viewer's screen: white text on black.
    let ours = |m: &mut Machine| {
        let p = m.render().2;
        let white = p.chunks(3).filter(|c| c.iter().all(|&v| v > 0xf0)).count();
        let black = p.chunks(3).filter(|c| c.iter().all(|&v| v < 0x10)).count();
        white > 500 && white + black == 800 * 480
    };
    assert!(!ours(&mut m));

    press(&mut m, "MEDIA", 1_700);
    assert_eq!(m.run(1_000 * ms), Stop::Budget, "{:?}", m.cpu.fault);
    assert!(console(&m).contains("aastock: Android Auto in front"), "{}", console(&m));
    if let Some(path) = std::env::var_os("RNSE_AASTOCK_SHOT") {
        let (w, h, rgb) = m.render();
        std::fs::write(path, rnse::png::encode_rgb(w, h, &rgb)).unwrap();
    }
    assert!(ours(&mut m), "the viewer's screen is not in front");

    // Keys and the select knob while it is in front: not the stock software's.
    for key in ["NEXT", "PREV", "SOFT_TL", "RETURN"] {
        press(&mut m, key, 300);
        assert_eq!(m.run(2_000 * ms), Stop::Budget, "{:?}", m.cpu.fault);
    }
    assert!(m.panel_knob("main", 3));
    assert_eq!(m.run(2_000 * ms), Stop::Budget, "{:?}", m.cpu.fault);
    assert!(ours(&mut m), "still in front");

    // A function key is the stock software's all the same: its screens
    // come back, with what the key does there (SETUP, its settings).
    press(&mut m, "SETUP", 300);
    assert_eq!(m.run(5_000 * ms), Stop::Budget, "{:?}", m.cpu.fault);
    assert!(console(&m).matches("aastock: the stock screens in front").count() == 1, "{}", console(&m));
    assert!(!ours(&mut m) && m.render().2 != stock, "SETUP did not bring the stock software's settings");
    press(&mut m, "RETURN", 300);
    assert_eq!(m.run(5_000 * ms), Stop::Budget, "{:?}", m.cpu.fault);
    press(&mut m, "MEDIA", 1_700);
    assert_eq!(m.run(1_000 * ms), Stop::Budget, "{:?}", m.cpu.fault);
    assert!(ours(&mut m), "in front again by MEDIA held");

    press(&mut m, "MEDIA", 1_700);
    assert_eq!(m.run(2_000 * ms), Stop::Budget, "{:?}", m.cpu.fault);
    assert!(console(&m).matches("aastock: the stock screens in front").count() == 2, "{}", console(&m));
    assert!(!ours(&mut m), "the stock screens are not in front");
    let before = m.render().2;

    press(&mut m, "MEDIA", 300);
    assert_eq!(m.run(5_000 * ms), Stop::Budget, "{:?}", m.cpu.fault);
    let media = m.render().2;
    assert!(media != before, "a short MEDIA afterwards is the stock software's");
    press(&mut m, "SETUP", 300);
    assert_eq!(m.run(5_000 * ms), Stop::Budget, "{:?}", m.cpu.fault);
    assert!(m.render().2 != media, "and so is SETUP after it");

    press(&mut m, "MEDIA", 1_700);
    assert_eq!(m.run(1_000 * ms), Stop::Budget, "{:?}", m.cpu.fault);
    assert!(ours(&mut m), "in front again");

    // The key that opens and closes the display is the stock software's
    // with Android Auto in front as without: the motor runs and the
    // display moves.
    let at = m.display_pos();
    press(&mut m, "EJECT", 300);
    let mut ran = false;
    for _ in 0..40 {
        assert_eq!(m.run(100 * ms), Stop::Budget, "{:?}", m.cpu.fault);
        ran |= m.display_motor() != 0;
    }
    assert!(ran && m.display_pos() != at, "the display key did nothing with Android Auto in front (position {} -> {})", at, m.display_pos());
    press(&mut m, "EJECT", 300);
    for _ in 0..80 {
        assert_eq!(m.run(100 * ms), Stop::Budget, "{:?}", m.cpu.fault);
    }
    assert_eq!(m.display_pos(), at, "and again: the display back where it was");
    assert!(ours(&mut m), "still in front");
    assert!(!console(&m).contains("malloc error"), "{}", console(&m));
}

/// The disc comes out with Android Auto in front, and a bridge that
/// dies gives the screen back.  The phone's picture is in front and a
/// disc is in the drive: the key that opens the display and the one
/// behind it that ejects the disc are the stock software's as they are
/// without the program (the display moves as far, the drive is told to
/// eject as often).  Then the bridge falls silent (its power, its
/// cable): within a few seconds the stock screens are in front again
/// and the stock software's keys are its own.
#[test]
fn stock_keys_and_eject_with_aa_in_front() {
    let Some(image) = disc() else { return };
    if !fw::load_variants(&image).unwrap().iter().any(|v| v.name == variant().as_str() && v.module("OSM").is_some_and(|m| stock(&m.version).is_some())) {
        return;
    }
    let root = std::path::Path::new(env!("CARGO_MANIFEST_DIR"));
    let Some(program) = build_as(true) else { return };
    let Some(card) = card(&root.join("tests/data/margin.264")) else { return };

    // What the keys do: the display's travel and the drive's ejects.
    let keys = |m: &mut Machine| {
        let ms = m.cycles_per_ms();
        let at = m.display_pos();
        press(m, "EJECT", 300);
        assert_eq!(m.run(8_000 * ms), Stop::Budget, "{:?}", m.cpu.fault);
        let opened = m.display_pos() as i64 - at as i64;
        press(m, "CD_EJECT", 300);
        assert_eq!(m.run(8_000 * ms), Stop::Budget, "{:?}", m.cpu.fault);
        (opened, m.atapi().ejects)
    };

    // The stock software alone: the same program, no bridge, never in front.
    let mut alone = started(&image, &program, None);
    alone.atapi().load(image.clone());
    let ms = alone.cycles_per_ms();
    assert_eq!(alone.run(60_000 * ms), Stop::Budget, "{:?}", alone.cpu.fault);
    let stock = alone.render().2;
    assert_eq!(alone.atapi().ejects, 0, "ejected by itself");
    let want = keys(&mut alone);
    assert!(want.0 != 0 && want.1 >= 1, "the stock software alone: display {} and ejects {}", want.0, want.1);

    let mut m = started(&image, &program, Some(card));
    m.cpu.io.navi.as_mut().unwrap().sdhi.undetected[0] = true;
    m.atapi().load(image.clone());
    assert_eq!(m.run(60_000 * ms), Stop::Budget, "{:?}: {}", m.cpu.fault, console(&m));
    assert!(console(&m).contains("aastock: Android Auto in front"), "{}", console(&m));
    assert!(m.render().2 != stock, "the phone's picture is not on the screen");
    assert_eq!(m.atapi().ejects, 0, "ejected by itself");
    let got = keys(&mut m);
    println!("display and ejects: alone {:?}, Android Auto in front {:?}", want, got);
    assert_eq!(got, want, "the display's travel and the ejects, with Android Auto in front and without");
    assert!(!console(&m).contains("aastock: the stock screens in front"), "it left the front for a key: {}", console(&m));

    // The display closed again (the stock software's key), then the bridge gone.
    press(&mut m, "EJECT", 300);
    assert_eq!(m.run(8_000 * ms), Stop::Budget, "{:?}", m.cpu.fault);
    m.cpu.io.navi.as_mut().unwrap().sdhi.cards[0] = None;
    assert_eq!(m.run(8_000 * ms), Stop::Budget, "{:?}: {}", m.cpu.fault, console(&m));
    let text = console(&m);
    assert!(text.contains("aastock: nothing from the bridge"), "{}", text);
    assert!(text.contains("aastock: the stock screens in front"), "{}", text);
    let back = m.render().2;
    press(&mut m, "SETUP", 300);
    assert_eq!(m.run(5_000 * ms), Stop::Budget, "{:?}", m.cpu.fault);
    assert!(m.render().2 != back, "SETUP after the bridge went is the stock software's");
    assert!(!console(&m).contains("malloc error"), "{}", console(&m));
}

/// Navigation with the program's RAM gone from the stock software's
/// heap.  aastock claims its 8 MiB from the boot ROM's pool before the
/// OS makes its heap of the rest; the stock software with a map DVD
/// (`RNSE_NAV_DISC`, as rnse's tests/disc.rs `navigation_shows_the_map`
/// takes it; `RNSE_SERIAL` for a disc tied to a unit) must still read
/// the disc and draw its map, with the viewer decoding the phone's
/// pictures beside it, and no allocation of its own may fail.
#[test]
fn navigation_draws_its_map_beside_android_auto() {
    let Some(image) = disc() else { return };
    let Some(nav) = std::env::var_os("RNSE_NAV_DISC") else { return };
    if !fw::load_variants(&image).unwrap().iter().any(|v| v.name == variant().as_str() && v.module("OSM").is_some_and(|m| stock(&m.version).is_some())) {
        return;
    }
    let root = std::path::Path::new(env!("CARGO_MANIFEST_DIR"));
    let Some(program) = build_as(true) else { return };
    let Some(card) = card(&root.join("tests/data/margin.264")) else { return };
    let want = std::fs::read_to_string(root.join("tests/data/margin.crc")).unwrap().lines().filter(|l| !l.trim().is_empty()).count();

    let new = fw::staged_disc(&image, variant().as_str(), &program).unwrap();
    let variants = fw::load_variants(&new).unwrap();
    let v = variants.iter().find(|v| v.name == variant().as_str()).unwrap();
    let index = fw::IndexInfo::from_disc(&new, variant().as_str()).unwrap();
    let mut m = Machine::for_model(Model::Rnse193);
    m.echo_console = false;
    m.install_boot_stub(variant().as_str());
    m.install(v, &index);
    if let Ok(serial) = std::env::var("RNSE_SERIAL") {
        m.set_serial(&serial).unwrap();
    }
    assert!(m.insert_card(0, rnse::dev::sdhi::Card::from_bytes(card).unwrap()));
    m.cpu.io.navi.as_mut().unwrap().sdhi.undetected[0] = true;
    m.atapi().load_disc(rnse::dev::atapi::Disc::open(nav.to_str().unwrap()).expect("RNSE_NAV_DISC is not readable"));
    m.hook_debug_output(v, false);
    m.set_ignition(true);
    m.start_os(v).unwrap();
    let ms = m.cycles_per_ms();
    assert_eq!(m.run(60_000 * ms), Stop::Budget, "{:?}", m.cpu.fault);
    let text = console(&m);
    assert!(text.contains("DISCTYPE:CDDISC_MAP"), "the application did not take the disc for a map disc (RNSE_SERIAL?)");
    assert!(text.contains("aastock: Android Auto in front"), "{}", text);
    assert_eq!(crcs(&m).len(), want, "the viewer's pictures beside the navigation");

    // Back to the stock screens, and to the map.
    press(&mut m, "MEDIA", 1_700);
    assert_eq!(m.run(2_000 * ms), Stop::Budget, "{:?}", m.cpu.fault);
    for key in ["NAV", "SOFT_BR"] {
        press(&mut m, key, 200);
        assert_eq!(m.run(8_000 * ms), Stop::Budget, "{:?}", m.cpu.fault);
    }
    assert_eq!(m.run(20_000 * ms), Stop::Budget, "{:?}", m.cpu.fault);
    if let Some(path) = std::env::var_os("RNSE_AASTOCK_SHOT") {
        let (w, h, rgb) = m.render();
        std::fs::write(path, rnse::png::encode_rgb(w, h, &rgb)).unwrap();
    }
    let picture = m.render().2;
    let light = picture.chunks(3).filter(|p| p.iter().all(|&c| c > 0xc0)).count();
    assert!(light > 150_000, "only {} light pixels: this is not the map", light);
    let text = console(&m);
    assert!(!text.contains("malloc error"), "an allocation of the stock software's failed");
    for line in text.lines().filter(|l| l.to_ascii_lowercase().contains("malloc") || l.to_ascii_lowercase().contains("heap")).take(20) {
        println!("{}", line);
    }
}

/// Who is in front, and when.  The phone's first picture brings
/// Android Auto in front by itself; sent away with MEDIA held it stays
/// away for as long as that phone's session lasts, and MEDIA held
/// brings it back; a phone that leaves the bridge takes it from the
/// front, and the stock software has its screen and keys.
#[test]
fn the_phone_brings_android_auto_in_front_once_and_takes_it_away() {
    let Some(image) = disc() else { return };
    if !fw::load_variants(&image).unwrap().iter().any(|v| v.name == variant().as_str() && v.module("OSM").is_some_and(|m| stock(&m.version).is_some())) {
        return;
    }
    let root = std::path::Path::new(env!("CARGO_MANIFEST_DIR"));
    let Some(program) = build_as(true) else { return };
    let Some(card) = card(&root.join("tests/data/margin.264")) else { return };
    let mut m = started(&image, &program, Some(card));
    m.cpu.io.navi.as_mut().unwrap().sdhi.undetected[0] = true;
    let ms = m.cycles_per_ms();
    let count = |m: &Machine, what: &str| console(m).matches(what).count();
    assert_eq!(m.run(45_000 * ms), Stop::Budget, "{:?}: {}", m.cpu.fault, console(&m));
    assert_eq!(count(&m, "aastock: Android Auto in front"), 1, "{}", console(&m));
    assert_eq!(count(&m, "aastock: a phone at the bridge"), 1, "{}", console(&m));

    // Sent away: the stock screens stay, the phone still there.
    press(&mut m, "MEDIA", 1_700);
    assert_eq!(m.run(15_000 * ms), Stop::Budget, "{:?}", m.cpu.fault);
    assert_eq!(count(&m, "aastock: the stock screens in front"), 1, "{}", console(&m));
    assert_eq!(count(&m, "aastock: Android Auto in front"), 1, "it came back by itself: {}", console(&m));

    // Brought back by hand; then the phone leaves.
    press(&mut m, "MEDIA", 1_700);
    assert_eq!(m.run(2_000 * ms), Stop::Budget, "{:?}", m.cpu.fault);
    assert_eq!(count(&m, "aastock: Android Auto in front"), 2, "{}", console(&m));
    phone_in_slot(&mut m, false);
    assert_eq!(m.run(6_000 * ms), Stop::Budget, "{:?}", m.cpu.fault);
    assert_eq!(count(&m, "aastock: no phone at the bridge"), 1, "{}", console(&m));
    assert_eq!(count(&m, "aastock: the stock screens in front"), 2, "{}", console(&m));
    let back = m.render().2;
    press(&mut m, "SETUP", 300);
    assert_eq!(m.run(5_000 * ms), Stop::Budget, "{:?}", m.cpu.fault);
    assert!(m.render().2 != back, "SETUP with the phone gone is the stock software's");
}
