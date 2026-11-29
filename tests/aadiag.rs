//! The diagnostic resident in the stock software of the 193
//! (`aastock/diag.c`, `DIAG=1 aastock/build.sh`): packed behind the
//! stock module APFM (`rnse staged`), installed by the stock software's
//! own update from the disc, asked over CAN while the stock software
//! runs, and taken out again by an update from a stock disc.
//!
//!     RNSE_DISC=/path/NA_FW_0320_0350.iso cargo test --release --test aadiag -- --nocapture
//!
//! Needs `RNSE_DISC` (an update disc with V575 software 0320: firmware,
//! never committed) and an SH-4 GCC; without them the tests return at
//! once and pass, which proves nothing.

use rnse::board::Model;
use rnse::dev::hcan::Frame;
use rnse::fw;
use rnse::machine::Machine;
use rnse::sh4::cpu::Stop;

fn disc() -> Option<Vec<u8>> {
    let image = std::fs::read(std::env::var_os("RNSE_DISC")?).ok()?;
    fw::load_variants(&image).ok()?.iter().any(|v| v.name == "V575" && v.module("OSM").is_some_and(|m| m.version == "V57510AA" || m.version == "V5751050")).then_some(image)
}

fn build() -> Option<Vec<u8>> {
    static BUILT: std::sync::OnceLock<Option<Vec<u8>>> = std::sync::OnceLock::new();
    BUILT.get_or_init(|| {
        let here = std::path::Path::new(env!("CARGO_MANIFEST_DIR"));
        let out = std::process::Command::new("sh").arg(here.join("aastock/build.sh")).env("DIAG", "1").output().ok()?;
        if !out.status.success() {
            let text = String::from_utf8_lossy(&out.stderr);
            assert!(text.contains("gcc: not found") || text.contains("gcc: command not found"), "aastock/build.sh: {}", text);
            return None;
        }
        Some(std::fs::read(here.join("aastock/out/aadiag.bin")).unwrap())
    }).clone()
}

fn console(m: &Machine) -> String {
    String::from_utf8_lossy(&m.console).into_owned()
}

/// A machine with the stock software of `image` (or what is in `flash`)
/// and `disc` in the drive, started as the boot ROM starts it.
fn machine(image: &[u8], flash: Option<Vec<u8>>, disc: Option<Vec<u8>>) -> Machine {
    let variants = fw::load_variants(image).unwrap();
    let v = variants.iter().find(|v| v.name == "V575").unwrap();
    let index = fw::IndexInfo::from_disc(image, "V575").unwrap();
    let mut m = Machine::for_model(Model::Rnse193);
    m.echo_console = std::env::var_os("RNSE_LINK_ECHO").is_some();
    // As a unit: arbitrary data in RAM, and the CPU's caches modelled.
    m.scramble_ram();
    m.cache_model();
    m.install_boot_stub("V575");
    match flash {
        Some(flash) => {
            m.board.flash = flash;
            // The radio processor has the software that goes with the
            // set, as `install` gives it: with an older one the stock
            // application starts to renew it from the disc.
            m.radio.version.copy_from_slice(index.audver.as_bytes());
        }
        None => m.install(v, &index),
    }
    if let Some(disc) = disc {
        m.atapi().load(disc);
    }
    m.set_ignition(true);
    m.start_os(v).unwrap();
    let osm = v.module("OSM").unwrap();
    m.hook_printf(Machine::known_printf(&osm.version).or_else(|| Machine::find_printf(osm)).unwrap());
    m
}

/// A request, and its answers: the frames on 0x7F3 with its sequence
/// number and those on 0x7F9, until `answers` of the first have come.
fn ask(m: &mut Machine, seq: u8, op: u8, rest: [u8; 6], answers: usize) -> (Vec<[u8; 8]>, Vec<[u8; 8]>) {
    let ms = m.cycles_per_ms();
    m.can().tx.retain(|f| f.id != 0x7f3 && f.id != 0x7f9);
    let mut d = [seq, op, 0, 0, 0, 0, 0, 0];
    d[2..].copy_from_slice(&rest);
    m.can_frame(Frame::new(0x7f2, &d));
    let got = |m: &mut Machine, id: u16| -> Vec<[u8; 8]> { m.can().tx.iter().filter(|f| f.id == id && f.len == 8).map(|f| f.data).collect() };
    for _ in 0..400 {
        assert_eq!(m.run(10 * ms), Stop::Budget, "{:?}", m.cpu.fault);
        if got(m, 0x7f3).iter().filter(|a| a[0] == seq).count() >= answers {
            break;
        }
    }
    (got(m, 0x7f3).into_iter().filter(|a| a[0] == seq).collect(), got(m, 0x7f9))
}

fn value(a: &[u8; 8]) -> u32 {
    u32::from_be_bytes([a[2], a[3], a[4], a[5]])
}

fn address(op_address: u32, x: u8, y: u8) -> [u8; 6] {
    let a = op_address.to_be_bytes();
    [a[0], a[1], a[2], a[3], x, y]
}

fn press(m: &mut Machine, key: &str, ms: u64) {
    assert!(m.panel_key(key, true));
    assert_eq!(m.run(ms * m.cycles_per_ms()), Stop::Budget, "{:?}", m.cpu.fault);
    assert!(m.panel_key(key, false));
}

/// The resident answers while the stock software runs as it does
/// without it: what it is, memory and registers read, a block of the
/// flash with its CRC (an answer of many frames), a write to RAM, a
/// write to the flash refused; the stock software's screens, keys,
/// display key and its own CAN frames as ever; and OFF takes it out.
#[test]
fn diag_answers_beside_the_stock_software() {
    let Some(image) = disc() else { return };
    let Some(program) = build() else { return };
    let new = fw::staged_disc(&image, "V575", &program).unwrap();
    assert!(fw::staged_patches(&program).unwrap().is_empty(), "the diagnostic program changes no word of the stock software");
    let mut m = machine(&new, None, None);
    let mut stock = machine(&image, None, None);
    let ms = m.cycles_per_ms();
    for m in [&mut m, &mut stock] {
        assert_eq!(m.run(30_000 * ms), Stop::Budget, "{:?}", m.cpu.fault);
    }
    assert!(m.render().2 == stock.render().2, "the screen with the resident and without");
    assert!(m.can().tx.iter().any(|f| f.id == 0x7f8 && f.data[0] == 0xb3 && f.data[1] == 4), "no record of its start");
    assert!(m.can().tx.iter().any(|f| f.id == 0x7f8 && f.data[0] == 0xb2), "no record of its clock");

    // What it is.
    let (a, _) = ask(&mut m, 1, 0x05, [0, 0, 0, 0, 0, 0], 1);
    assert_eq!((a.len(), a[0][1], value(&a[0])), (1, 0, 4), "INFO 0: {:02x?}", a);
    let (a, _) = ask(&mut m, 2, 0x05, [6, 0, 0, 0, 0, 0], 1);
    assert_eq!((a[0][1], value(&a[0])), (0, 3), "INFO 6: {:02x?}", a);
    // Three long words of the OS module's header: " V57510AA\r\n".
    let (a, _) = ask(&mut m, 3, 0x01, address(0x8040_0204, 4, 3), 3);
    let words: Vec<u8> = a.iter().flat_map(|a| a[2..6].to_vec()).collect();
    let os = fw::load_variants(&image).unwrap().iter().find(|v| v.name == "V575").unwrap().module("OSM").unwrap().version.clone();
    assert_eq!(&words[..], format!("\r\n{}\r\n", os).as_bytes(), "READ: {:02x?}", a);
    // The module's first 256 bytes as a block: 52 frames and the CRC.
    let variants = fw::load_variants(&image).unwrap();
    let os = variants.iter().find(|v| v.name == "V575").unwrap().module("OSM").unwrap();
    let (a, bytes) = ask(&mut m, 4, 0x04, address(0x8040_0200, 1, 0), 1);
    let mut block = vec![0u8; 0x104];
    for f in &bytes {
        let at = (f[0] as usize) << 16 | (f[1] as usize) << 8 | f[2] as usize;
        block[at..at + 5].copy_from_slice(&f[3..8]);
    }
    assert_eq!(bytes.len(), 52, "the block's frames");
    assert_eq!(&block[..0x100], &os.data[..0x100], "the block");
    assert_eq!((a[0][1], value(&a[0])), (0, fw::crc32(&os.data[..0x100])), "the block's CRC: {:02x?}", a);
    // A long word of RAM written and read back (in the resident's own
    // RAM, past what it uses), and the flash refused.
    let scratch = 0x8ca6_6000u32;
    let (a, _) = ask(&mut m, 5, 0x02, address(0x1234_5678, 0, 0), 1);
    assert_eq!(a[0][1], 0, "ARG: {:02x?}", a);
    let (a, _) = ask(&mut m, 6, 0x03, address(scratch, 4, 0), 1);
    assert_eq!(a[0][1], 0, "WRITE: {:02x?}", a);
    let (a, _) = ask(&mut m, 7, 0x01, address(scratch, 4, 1), 1);
    assert_eq!(value(&a[0]), 0x1234_5678, "read back: {:02x?}", a);
    let (a, _) = ask(&mut m, 8, 0x03, address(0x8040_0200, 4, 0), 1);
    assert_eq!(a[0][1], 2, "a write to the flash is refused: {:02x?}", a);
    let (a, _) = ask(&mut m, 9, 0x03, address(0xb800_0000, 4, 0), 1);
    assert_eq!(a[0][1], 2, "a write to the battery-backed memory is refused: {:02x?}", a);
    let (a, _) = ask(&mut m, 10, 0x05, [9, 0, 0, 0, 0, 0], 1);
    let given_up = value(&a[0]);
    let (a, _) = ask(&mut m, 14, 0x05, [12, 0, 0, 0, 0, 0], 1);
    println!("frames given up {}, the mailboxes set up {} times", given_up, value(&a[0]));
    // (One at most: the record of its start, when that comes before
    // the stock software has the controller on the bus.)
    assert!(given_up <= 1, "frames given up: {}", given_up);
    let (a, _) = ask(&mut m, 11, 0x05, [5, 0, 0, 0, 0, 0], 1);
    assert_eq!(value(&a[0]), 0, "requests lost");

    // The stock software meanwhile: its screens for the same keys, its
    // own frames on the bus, the display's key.
    for key in ["SETUP", "RETURN", "MEDIA", "RADIO"] {
        for m in [&mut m, &mut stock] {
            press(m, key, 300);
            assert_eq!(m.run(5_000 * ms), Stop::Budget, "{:?}", m.cpu.fault);
        }
        assert!(m.render().2 == stock.render().2, "the screen after {} with the resident and without", key);
    }
    let own = |m: &mut Machine| m.can().tx.iter().filter(|f| f.id == 0x661).count();
    let (with, without) = (own(&mut m), own(&mut stock));
    assert!(with > 10 && with.abs_diff(without) <= 2, "the stock software's frame 0x661: {} with the resident, {} without", with, without);
    let at = m.display_pos();
    press(&mut m, "EJECT", 300);
    assert_eq!(m.run(4_000 * ms), Stop::Budget, "{:?}", m.cpu.fault);
    assert!(m.display_pos() != at, "the display key did nothing");

    // OFF: no answer after it, and the stock software goes on.
    let (a, _) = ask(&mut m, 12, 0x10, *b"OFF!\0\0", 1);
    assert_eq!(a[0][1], 0, "OFF: {:02x?}", a);
    assert_eq!(m.run(500 * ms), Stop::Budget, "{:?}", m.cpu.fault);
    m.can().tx.clear();
    m.can_frame(Frame::new(0x7f2, &[13, 0x05, 0, 0, 0, 0, 0, 0]));
    assert_eq!(m.run(3_000 * ms), Stop::Budget, "{:?}", m.cpu.fault);
    assert!(!m.can().tx.iter().any(|f| (0x7f3..=0x7f9).contains(&f.id)), "it answered after OFF");
    assert!(m.can().tx.iter().any(|f| f.id == 0x661), "the stock software's frames stopped");
    assert!(!console(&m).contains("malloc error"), "{}", console(&m));
}

/// The whole way there and back, each step the stock software's own
/// update: the stock software (index 0320) with the diagnostic disc
/// (0330) in the drive starts that disc's loader, which installs it;
/// the unit starts with the resident, which answers; with a stock disc
/// of a higher index (0340) in the drive the same happens again, and
/// the flash has the stock modules, byte for byte, and no resident.
#[test]
fn diag_is_installed_and_taken_out_by_the_stock_update() {
    let Some(image) = disc() else { return };
    let Some(program) = build() else { return };
    let mut there = fw::staged_disc(&image, "V575", &program).unwrap();
    let was = fw::IndexInfo::from_disc(&image, "V575").unwrap().sofidx.clone();
    assert_eq!(fw::set_disc_index(&mut there, "V575", "0330").unwrap(), was);
    let mut back = image.clone();
    assert_eq!(fw::set_disc_index(&mut back, "V575", "0340").unwrap(), was);

    // An update: the unit as it is, the disc in the drive, until the
    // loader has finished and lets the watchdog start the unit again.
    let update = |from: &[u8], flash: Option<Vec<u8>>, disc: &[u8]| -> Vec<u8> {
        let mut m = machine(from, flash, Some(disc.to_vec()));
        let ldm = fw::load_variants(disc).unwrap().into_iter().find(|v| v.name == "V575").unwrap().module("LDM").unwrap().clone();
        m.hook_printf_also(Machine::known_printf(&ldm.version).expect("printf address of this loader"));
        let ms = m.cycles_per_ms();
        let mut stop = Stop::Budget;
        for _ in 0..600 {
            stop = m.run(1_000 * ms);
            if stop != Stop::Budget {
                break;
            }
        }
        let text = console(&m);
        assert!(stop == Stop::Fault && m.reset_requested && text.contains("[FINISH]"), "the update did not run to its end ({:?}, {:?}):\n{}", stop, m.cpu.fault, &text[text.len().saturating_sub(3000)..]);
        m.board.flash.clone()
    };
    let installed = |flash: &[u8], disc: &[u8]| {
        for module in &fw::load_variants(disc).unwrap().iter().find(|v| v.name == "V575").unwrap().modules {
            if module.kind != "LDR" {
                let a = module.phys_addr() as usize;
                assert!(flash[a..a + module.size as usize] == module.data[..module.size as usize], "module {} in flash is not the disc's", module.name);
            }
        }
    };

    let with = update(&image, None, &there);
    installed(&with, &there);
    let mut m = machine(&there, Some(with.clone()), None);
    let ms = m.cycles_per_ms();
    assert_eq!(m.run(20_000 * ms), Stop::Budget, "{:?}", m.cpu.fault);
    assert!(m.can().tx.iter().any(|f| f.id == 0x7f8 && f.data[0] == 0xb3 && f.data[1] == 4), "no record of the installed resident's start");
    let (a, _) = ask(&mut m, 1, 0x05, [6, 0, 0, 0, 0, 0], 1);
    assert_eq!((a.len(), value(&a[0])), (1, 3), "INFO 6 from the installed resident: {:02x?}", a);

    let without = update(&there, Some(with), &back);
    installed(&without, &back);
    let a = 0x00b0_0000 + 0x6000;
    assert!(without[a..a + program.len()].iter().all(|&b| b == 0xff), "the resident's place in flash is not erased");
    let mut m = machine(&back, Some(without), None);
    assert_eq!(m.run(30_000 * ms), Stop::Budget, "{:?}", m.cpu.fault);
    assert!(!m.can().tx.iter().any(|f| (0x7f3..=0x7f9).contains(&f.id)), "something of the resident is still sending");
    m.can_frame(Frame::new(0x7f2, &[1, 0x05, 0, 0, 0, 0, 0, 0]));
    assert_eq!(m.run(2_000 * ms), Stop::Budget, "{:?}", m.cpu.fault);
    assert!(!m.can().tx.iter().any(|f| (0x7f3..=0x7f9).contains(&f.id)), "a request was answered after the way back");
    let mut stock = machine(&image, None, None);
    assert_eq!(stock.run(30_000 * ms), Stop::Budget, "{:?}", stock.cpu.fault);
    assert!(m.render().2 == stock.render().2, "the screen after the way back and the stock software's");
}

/// The disc comes out.  With the resident in the stock software and a
/// disc in the drive, the display opens for its key and the key behind
/// it ejects the disc, as without the resident.
#[test]
fn disc_ejects_with_the_resident() {
    let Some(image) = disc() else { return };
    let Some(program) = build() else { return };
    let new = fw::staged_disc(&image, "V575", &program).unwrap();
    let mut ejects = Vec::new();
    for from in [&new, &image] {
        let mut m = machine(from, None, None);
        // (The disc the software came from: its index is the unit's, so
        // it is no update.)
        m.atapi().load(from.clone());
        let ms = m.cycles_per_ms();
        assert_eq!(m.run(60_000 * ms), Stop::Budget, "{:?}", m.cpu.fault);
        assert_eq!(m.atapi().ejects, 0, "ejected by itself");
        // The key is behind the display: that opens first.
        let at = m.display_pos();
        press(&mut m, "EJECT", 300);
        assert_eq!(m.run(8_000 * ms), Stop::Budget, "{:?}", m.cpu.fault);
        let opened = m.display_pos() != at;
        press(&mut m, "CD_EJECT", 300);
        assert_eq!(m.run(8_000 * ms), Stop::Budget, "{:?}", m.cpu.fault);
        println!("display {} -> {}, ejects {}", at, m.display_pos(), m.atapi().ejects);
        ejects.push((opened, m.atapi().ejects));
    }
    assert_eq!(ejects[0], ejects[1], "the display opened and the ejects, with the resident and without");
    assert!(ejects[0].0 && ejects[0].1 >= 1, "the display opened and the ejects: {:?}", ejects[0]);
}

/// After the installation, the disc still in the drive: is it taken
/// for an update again?  (A bench 193 did, three times and more,
/// 2026-11-23.)  The flash is the one the disc's loader leaves, and the
/// stock application's own log says how it compares the two.
#[test]
fn the_installed_disc_left_in_the_drive() {
    let Some(image) = disc() else { return };
    let Some(program) = build() else { return };
    let mut there = fw::staged_disc(&image, "V575", &program).unwrap();
    fw::set_disc_index(&mut there, "V575", "0330").unwrap();
    let variants = fw::load_variants(&there).unwrap();
    let v = variants.iter().find(|v| v.name == "V575").unwrap();
    let ldm = v.module("LDM").unwrap().clone();
    let apm = v.module("APM").unwrap();
    let app = Machine::known_app_printf(&apm.version).or_else(|| Machine::find_printf(apm));
    let is_10aa = apm.version == "V57510AA";
    let run = |name: &str, from: &[u8], flash: Option<Vec<u8>>, disc: &[u8], seconds: u32| -> (Machine, bool) {
        let mut m = machine(from, flash, Some(disc.to_vec()));
        m.hook_printf_also(Machine::known_printf(&ldm.version).unwrap());
        if let Some(app) = app {
            m.hook_printf_also(app);
        }
        // The printf of the part of the application that sees to the
        // radio processor's software (V57510AA).
        if is_10aa {
            m.hook_printf_also(0x829f_6542);
        }
        let ms = m.cycles_per_ms();
        let mut stop = Stop::Budget;
        for _ in 0..seconds {
            stop = m.run(1_000 * ms);
            if stop != Stop::Budget {
                break;
            }
        }
        let text = console(&m);
        let lines: Vec<&str> = text.lines().filter(|l| l.contains("IDX") || l.contains("VERUP") || l.contains("SIDX") || l.contains("MSG_") || l.contains("FLASH ERASE")
            || l.contains("aud_") || l.contains("AUD") || l.contains("ACN_") || l.contains("INDEX") || l.contains("Index") || l.contains("RCV:")).take(40).collect();
        println!("== {}: {:?}, reset {}\n{}", name, stop, m.reset_requested, lines.join("\n"));
        let peek = |a: u32, n: u32| -> String { (0..n).map(|i| m.peek8(a + i).unwrap_or(0)).map(|b| if (32..127).contains(&b) { b as char } else { '.' }).collect() };
        println!("   0ebf0040: {}\n   retries {:?}", peek(0x0ebf_0040, 0x50), m.peek8(0x0ebf_8b10));
        let again = text.contains("FLASH ERASE");
        (m, again)
    };
    // The installation itself, by the stock software and the disc's loader.
    let (m, erased) = run("stock 0320 with the 0330 disc", &image, None, &there, 600);
    assert!(erased && m.reset_requested, "the installation did not run");
    let flash = m.board.flash.clone();
    // (For comparison: the stock software with its own disc in the drive.)
    run("stock 0320 with its own disc", &image, None, &image, 150);
    // And the unit started again with the disc still in the drive.
    let (m, again) = run("the installed 0330 with its own disc", &there, Some(flash), &there, 150);
    assert!(!again, "the disc is taken for an update again");
    let text = console(&m);
    assert!(text.contains("ON ROM IDX = 0330") && text.contains("ON DISC IDX = 0330"), "the two indexes as the stock software reads them");
    assert!(!text.contains("AUD_BUFFUP"), "the stock software starts to renew the radio processor's software");
}
