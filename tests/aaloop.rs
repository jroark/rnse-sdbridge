//! The two discs of the first trial on a unit of a longer `APFM`
//! (`rnse staged`), made from the disc of the software the unit has:
//! one that installs that software with a program behind `APFM` that
//! does nothing (its functions for the three stages return), and the
//! way back, the unit's software as it was under a higher index.  A
//! bench 193 repeated the installation of a disc of this kind every
//! minute and a half (2026-11-23, the diagnostic resident), which the
//! emulator has not shown; this disc is the least that differs from an
//! update a unit is known to take, a re-indexed disc with a module
//! changed in place.
//!
//!     RNSE_UNIT_DISC=/path/the-units-software.iso [RNSE_AALOOP_OUT=dir] \
//!         cargo test --release --test aaloop -- --nocapture
//!
//! Needs `RNSE_UNIT_DISC` (an update disc with V575 software 10AA:
//! firmware, never committed); without it the test returns at once and
//! passes, which proves nothing.  With `RNSE_AALOOP_OUT` the two images
//! are written there (firmware as well: outside the repository or in
//! its ignored `out/`).  Nothing here is permission to burn or install
//! either on a unit.

use rnse::board::Model;
use rnse::fw;
use rnse::machine::Machine;
use rnse::sh4::cpu::Stop;

const THERE: &str = "0600";
const BACK: &str = "0610";

fn console(m: &Machine) -> String {
    String::from_utf8_lossy(&m.console).into_owned()
}

/// The program that does nothing: the mark, the address it lies at, a
/// function for each stage, no patches, and the function (rts, nop).
fn nothing(image: &[u8]) -> Vec<u8> {
    let variants = fw::load_variants(image).unwrap();
    let apfm = variants.iter().find(|v| v.name == "V575").unwrap().module("APFM").unwrap();
    let (load, at) = fw::staged_place(&apfm.data).unwrap();
    let here = load + at as u32;
    let mut p = b"RNST".to_vec();
    p.extend_from_slice(&here.to_be_bytes());
    for _ in 0..3 {
        p.extend_from_slice(&(here + 0x18).to_be_bytes());
    }
    p.extend_from_slice(&0u32.to_be_bytes());
    p.extend_from_slice(&[0x00, 0x0b, 0x00, 0x09]);
    p
}

/// The unit as a unit is (arbitrary RAM, the caches modelled) with the
/// software of `image`, or with `flash`, and a disc in the drive.
fn machine(image: &[u8], flash: Option<Vec<u8>>, disc: Option<&[u8]>) -> Machine {
    let variants = fw::load_variants(image).unwrap();
    let v = variants.iter().find(|v| v.name == "V575").unwrap();
    let index = fw::IndexInfo::from_disc(image, "V575").unwrap();
    let mut m = Machine::for_model(Model::Rnse193);
    m.echo_console = false;
    m.scramble_ram();
    m.cache_model();
    m.install_boot_stub("V575");
    match flash {
        Some(flash) => {
            m.board.flash = flash;
            m.radio.version.copy_from_slice(index.audver.as_bytes());
            if let Ok(v) = std::env::var("RNSE_AALOOP_RADIO") {
                m.radio.version.copy_from_slice(v.as_bytes());
            }
        }
        None => m.install(v, &index),
    }
    if let Some(disc) = disc {
        m.atapi().load(disc.to_vec());
    }
    m.set_ignition(true);
    m.start_os(v).unwrap();
    let osm = v.module("OSM").unwrap();
    m.hook_printf(Machine::known_printf(&osm.version).or_else(|| Machine::find_printf(osm)).expect("printf address of this OS"));
    let ldm = v.module("LDM").unwrap();
    m.hook_printf_also(Machine::known_printf(&ldm.version).expect("printf address of this loader"));
    let apm = v.module("APM").unwrap();
    if let Some(app) = Machine::known_app_printf(&apm.version).or_else(|| Machine::find_printf(apm)) {
        m.hook_printf_also(app);
    }
    m
}

/// The stock software's own update with `disc`: the flash it leaves.
fn update(from: &[u8], flash: Option<Vec<u8>>, disc: &[u8]) -> Vec<u8> {
    let mut m = machine(from, flash, Some(disc));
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
}

/// Every module of the disc's V575 is in flash as the disc has it.
fn installed(flash: &[u8], disc: &[u8]) {
    for module in &fw::load_variants(disc).unwrap().iter().find(|v| v.name == "V575").unwrap().modules {
        if module.kind != "LDR" {
            let a = module.phys_addr() as usize;
            assert!(flash[a..a + module.size as usize] == module.data[..module.size as usize], "module {} in flash is not the disc's", module.name);
        }
    }
}

/// The unit started with its own disc still in the drive, for two and
/// a half minutes: no update, the two indexes equal, and the screen.
fn left_in(image: &[u8], flash: Vec<u8>, index: &str) -> Vec<u8> {
    let mut m = machine(image, Some(flash), Some(image));
    let ms = m.cycles_per_ms();
    let secs: u32 = std::env::var("RNSE_AALOOP_SECS").ok().and_then(|s| s.parse().ok()).unwrap_or(150);
    for s in 0..secs {
        assert_eq!(m.run(1_000 * ms), Stop::Budget, "after {} s: {:?}\n{}", s, m.cpu.fault, { let t = console(&m); t[t.len().saturating_sub(2500)..].to_string() });
    }
    let text = console(&m);
    assert!(!text.contains("FLASH ERASE") && !m.reset_requested, "the disc is taken for an update again");
    assert!(text.contains(&format!("ON ROM IDX = {}", index)) && text.contains(&format!("ON DISC IDX = {}", index)), "the two indexes as the stock software reads them");
    assert!(!text.contains("AUD_BUFFUP"), "the stock software starts to renew the radio processor's software");
    assert_eq!(m.atapi().ejects, 0);
    m.render().2
}

#[test]
fn a_longer_apfm_that_does_nothing_and_the_way_back() {
    let Some(path) = std::env::var_os("RNSE_UNIT_DISC") else { return };
    let unit = std::fs::read(path).expect("RNSE_UNIT_DISC is not readable");
    let variants = fw::load_variants(&unit).unwrap();
    let v = variants.iter().find(|v| v.name == "V575").expect("RNSE_UNIT_DISC has no V575");
    let os = v.module("OSM").unwrap().version.clone();
    assert!(os == "V57510AA" || os == "V5751050", "the unit's software is neither 10AA nor 1050: {}", os);
    println!("the unit's software: {}", os);
    let was = fw::IndexInfo::from_disc(&unit, "V575").unwrap().sofidx.clone();
    println!("the unit's software: index {}", was);

    let mut there = fw::staged_disc(&unit, "V575", &nothing(&unit)).unwrap();
    assert_eq!(fw::set_disc_index(&mut there, "V575", THERE).unwrap(), was);
    let mut back = unit.clone();
    assert_eq!(fw::set_disc_index(&mut back, "V575", BACK).unwrap(), was);
    // What differs between the unit's software and the trial's: APFM, and nothing else.
    let tv = fw::load_variants(&there).unwrap();
    let tv = tv.iter().find(|v| v.name == "V575").unwrap();
    for module in &v.modules {
        let new = tv.module(&module.name).unwrap();
        if module.name == "APFM" {
            println!("APFM: {:#x} bytes, {:#x} on the trial's disc", module.size, new.size);
            assert!(new.size > module.size);
        } else {
            assert!(new.data == module.data, "module {} differs", module.name);
        }
    }
    if let Some(dir) = std::env::var_os("RNSE_AALOOP_OUT") {
        let dir = std::path::PathBuf::from(dir);
        std::fs::create_dir_all(&dir).unwrap();
        std::fs::write(dir.join(format!("trial-a-v575-{}.iso", THERE)), &there).unwrap();
        std::fs::write(dir.join(format!("way-back-v575-{}.iso", BACK)), &back).unwrap();
    }

    // The unit's own screen after two and a half minutes with its own disc in the drive.
    let stock = {
        let mut m = machine(&unit, None, Some(&unit));
        let ms = m.cycles_per_ms();
        assert_eq!(m.run(150_000 * ms), Stop::Budget, "{:?}", m.cpu.fault);
        m.render().2
    };

    // There: installed by the unit's software, the disc left in, a cold start.
    let with = update(&unit, None, &there);
    installed(&with, &there);
    let screen = left_in(&there, with.clone(), THERE);
    assert!(screen == stock, "the screen with the longer APFM is not the unit's own");

    // And back: the way-back disc taken by that software, the same checks.
    let without = update(&there, Some(with), &back);
    installed(&without, &back);
    let (load, at) = fw::staged_place(&v.module("APFM").unwrap().data).unwrap();
    let a = (load & 0x1fff_ffff) as usize + at;
    assert!(without[a..a + 0x100].iter().all(|&b| b == 0xff), "the program's place in flash is not erased");
    let screen = left_in(&back, without, BACK);
    assert!(screen == stock, "the screen after the way back is not the unit's own");
}

/// What the stock software writes to its flash by itself in the first
/// minutes after an update, with no disc: the count and the places.
#[test]
fn what_stock_writes_to_flash_after_an_update() {
    let Ok(path) = std::env::var("RNSE_UNIT_DISC") else { return };
    let image = std::fs::read(path).unwrap();
    let mut back = image.clone();
    fw::set_disc_index(&mut back, "V575", BACK).unwrap();
    let flash = update(&image, None, &back);
    let mut m = machine(&back, Some(flash.clone()), None);
    let ms = m.cycles_per_ms();
    let secs: u32 = std::env::var("RNSE_AALOOP_SECS").ok().and_then(|s| s.parse().ok()).unwrap_or(420);
    let (mut e, mut p) = (m.board.flash_ctl.erased_sectors, m.board.flash_ctl.programmed_words);
    for s in 0..secs {
        let stop = m.run(1_000 * ms);
        let (e1, p1) = (m.board.flash_ctl.erased_sectors, m.board.flash_ctl.programmed_words);
        if e1 != e || p1 != p {
            println!("second {}: {} sectors erased, {} words programmed", s, e1 - e, p1 - p);
            e = e1;
            p = p1;
        }
        if stop != Stop::Budget {
            println!("second {}: stopped {:?} reset {} {:?}", s, stop, m.reset_requested, m.cpu.fault);
            break;
        }
    }
    let mut runs: Vec<(usize, usize)> = Vec::new();
    for i in 0..flash.len() {
        if flash[i] != m.board.flash[i] {
            match runs.last_mut() {
                Some(r) if i - r.1 < 0x100 => r.1 = i,
                _ => runs.push((i, i)),
            }
        }
    }
    for r in &runs {
        println!("flash differs {:08x}-{:08x}", r.0, r.1);
    }
    let text = console(&m);
    println!("{}", &text[text.len().saturating_sub(1500)..]);
}

/// The discs of a run on a unit, in the order they go in
/// (`RNSE_AALOOP_CHAIN`, paths with `:` between them): the first is
/// what the unit has, each next one is taken by the stock software's
/// own update from the flash the one before left, is in flash as the
/// disc has it, and is not taken again when left in the drive.
#[test]
fn the_discs_of_a_run_in_their_order() {
    let Ok(chain) = std::env::var("RNSE_AALOOP_CHAIN") else { return };
    let discs: Vec<Vec<u8>> = chain.split(':').map(|p| std::fs::read(p).unwrap_or_else(|e| panic!("{}: {}", p, e))).collect();
    let mut flash: Option<Vec<u8>> = None;
    for pair in discs.windows(2) {
        let index = fw::IndexInfo::from_disc(&pair[1], "V575").unwrap().sofidx.clone();
        let new = update(&pair[0], flash.take(), &pair[1]);
        installed(&new, &pair[1]);
        left_in(&pair[1], new.clone(), &index);
        println!("index {}: installed, and left alone with its disc in", index);
        flash = Some(new);
    }
}
