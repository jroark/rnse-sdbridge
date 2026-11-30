//! The bridge's end-to-end tests: its 192 programs started the way a
//! unit starts them (the SD loader, put on an update disc in the loader's
//! place and started by the stock software) and run on the emulator.
//!
//!     RNSE_DISC=/path/to/disc.iso cargo test --release -p rnse-sdbridge -- --nocapture
//!
//! They need `RNSE_DISC`, an image of an update CD (firmware, never in a
//! repository), and an SH-4 GCC on the PATH (the kit's
//! `tools/sh4-docker` has one in a container); without either they
//! return early and pass, which proves nothing.  The kit is `RNSE_SDK`,
//! or a checkout of rnse-sdk beside this
//! repository (`../rnse-sdk`).  The helpers are copies of
//! rnse's `tests/disc.rs`, taking a program of this repository by path.

use rnse::fw;
use rnse::machine::Machine;
use rnse::sh4::cpu::Stop;

/// The kit: RNSE_SDK, or ../rnse-sdk.
fn kit() -> std::path::PathBuf {
    std::env::var_os("RNSE_SDK").map(std::path::PathBuf::from)
        .unwrap_or_else(|| std::path::Path::new(env!("CARGO_MANIFEST_DIR")).join("../rnse-sdk"))
}

/// A program of this repository, as build.sh takes it (a path).
fn own(program: &str) -> String {
    std::path::Path::new(env!("CARGO_MANIFEST_DIR")).join(program).to_string_lossy().into_owned()
}

/// What build.sh names a program's output after: its last component.
fn output_name(example: &str) -> &str {
    example.rsplit('/').next().unwrap()
}

fn disc() -> Option<Vec<u8>> {
    let path = std::env::var_os("RNSE_DISC")?;
    Some(std::fs::read(path).expect("RNSE_DISC is not readable"))
}

/// A program written from scratch (sdk/examples/hello), built with an
/// SH-4 GCC if there is one, put in the loader's place on the disc and
/// started the way the boot ROM starts the loader: it brings the board
/// up, prints on the debug serial port, draws and keeps time, on both
/// units.
/// Build an SDK example for a unit, put it in the loader's place and
/// start it.  None when there is no cross compiler or the disc has no
/// software for that unit.
fn sdk_example(image: &[u8], model: rnse::board::Model, example: &str) -> Option<(Machine, String, Vec<u8>)> {
    use rnse::board::Model;
    let sdk = kit();
    let unit = if model == Model::Rnse192 { "192" } else { "193" };
    let variants = fw::load_variants(image).unwrap();
    let v = variants.iter().find(|v| Model::for_variant(&v.name) == Some(model))?;
    // Builds of the same example for the two tests that use it must
    // not run into each other.
    static BUILD: std::sync::Mutex<()> = std::sync::Mutex::new(());
    let built = {
        let _lock = BUILD.lock().unwrap();
        std::process::Command::new("sh").arg(sdk.join("build.sh")).args([unit, example]).output()
    };
    match built {
        Ok(out) if out.status.success() => {}
        Ok(out) => {
            // No cross compiler here: nothing to test.  A compiler that
            // is there and fails (a program that no longer fits, say)
            // is a failure, not a skip.
            let text = String::from_utf8_lossy(&out.stderr);
            assert!(text.contains("gcc: not found") || text.contains("gcc: command not found"),
                "{} for the {}: the build failed: {}", example, unit, text);
            return None;
        }
        Err(_) => return None,
    }
    let program = std::fs::read(sdk.join(format!("out/{}-{}.bin", output_name(example), unit))).unwrap();
    let (custom, places) = fw::custom_loader(image, &v.name, &program).unwrap();
    assert_eq!(places.len(), 2, "{}: the loader is on the disc in the container and as a file: {:?}", v.name, places);
    let variants = fw::load_variants(&custom).unwrap();
    let v = variants.iter().find(|x| x.name == v.name).unwrap();
    let ldm = v.module("LDM").unwrap();
    assert!(ldm.checksum_ok());

    let mut m = Machine::for_model(model);
    m.echo_console = false;
    // Whatever was in memory before: not zeroes.
    m.scramble_ram();
    m.install_boot_stub(&v.name);
    m.atapi().load(custom.clone());
    m.start_loader(ldm, [0; 3]);
    // As unforgiving as the emulator gets (`--strict`).
    m.busy_start();
    m.watchdog_always = true;
    m.cache_model();
    Some((m, v.name.clone(), custom))
}

/// An SDK example on a disc with a higher software index than the
/// installed one, and the installed (stock) software run until its
/// application has checked the disc, copied the program to RAM and is
/// about to call its first entry point.  That is how a real unit would
/// come to run it.  None when there is no cross compiler or the disc
/// has no software for the unit.
fn started_by_stock_software(image: &[u8], model: rnse::board::Model, example: &str) -> Option<(Machine, String, Vec<u8>)> {
    started_by_stock_software_with(image, model, example, None)
}

/// The same, with the disc in the drive from the start (None) or put
/// in after so many milliseconds, as someone would do it.
fn started_by_stock_software_with(image: &[u8], model: rnse::board::Model, example: &str, insert_at: Option<u64>) -> Option<(Machine, String, Vec<u8>)> {
    use rnse::board::Model;
    let sdk = kit();
    let variants = fw::load_variants(image).unwrap();
    let v = variants.iter().find(|v| Model::for_variant(&v.name) == Some(model))?;
    sdk_example(image, model, example)?;
    let unit = if model == Model::Rnse192 { "192" } else { "193" };
    let program = std::fs::read(sdk.join(format!("out/{}-{}.bin", output_name(example), unit))).unwrap();
    let (mut custom, _) = fw::custom_loader(image, &v.name, &program).unwrap();
    // The disc's index, its two middle digits one up: those are what
    // the application compares.
    let index = fw::IndexInfo::from_disc(image, &v.name).unwrap();
    let middle: u32 = index.sofidx[1..3].parse().unwrap();
    let higher = format!("{}{:02}{}", &index.sofidx[..1], middle + 1, &index.sofidx[3..]);
    assert_eq!(fw::set_disc_index(&mut custom, &v.name, &higher).unwrap(), index.sofidx);

    // The stock software's own start of a loader can fail: on the
    // European 192 the copy of the loader goes over a variable of the
    // module APFM, whose timer handler (every 100 ms) then meets an
    // address error if it runs in the 15 ms before the loader has
    // taken the unit over (docs/boot-rom.md).  Whether it does is a
    // matter of timing, which on a real unit the drive makes vary and
    // which here is the same in every run.  So the start is tried at
    // the nominal ratio of CPU speed to timers and, when exactly that
    // happens, at the two next to it.
    let apfm = v.module("APFM").map(|a| a.load_addr | 0x8000_0000..(a.load_addr | 0x8000_0000) + a.size);
    let nominal = if model == Model::Rnse192 { 4 } else { 8 };
    let mut started = None;
    for ratio in [nominal, nominal + 1, nominal - 1] {
        let mut m = Machine::for_model(model);
        m.set_cpu_ratio(ratio);
        m.echo_console = false;
        // The CPU's caches are modelled all the way: the stock software has
        // to live with them as on a real unit, and so has the program.
        m.scramble_ram();
        m.cache_model();
        m.install_boot_stub(&v.name);
        m.install(v, &index);
        if insert_at.is_none() {
            m.atapi().load(custom.clone());
        }
        m.start_os(v).unwrap();
        m.set_ignition(true);
        let ms = m.cycles_per_ms();
        let entry = fw::load_variants(&custom).unwrap().iter().find(|x| x.name == v.name).unwrap().module("LDM").unwrap().entries[0];
        m.cpu.breakpoints.push(entry);
        let mut stop = Stop::Budget;
        if let Some(at) = insert_at {
            stop = m.run(at * ms);
            assert_eq!(stop, Stop::Budget, "{}: {:?}", v.name, m.cpu.fault);
            m.atapi().insert(Some(custom.clone()));
        }
        for _ in 0..40 {
            if stop != Stop::Budget {
                break;
            }
            stop = m.run(1_000 * ms);
        }
        let collision = stop == Stop::Fault && m.cpu.fault.as_deref().is_some_and(|f| {
            let spc = f.split("SPC=").nth(1).and_then(|t| u32::from_str_radix(&t[..8.min(t.len())], 16).ok());
            f.contains("EXPEVT=0e0") && spc.zip(apfm.clone()).is_some_and(|(spc, range)| range.contains(&spc))
        });
        if collision {
            eprintln!("{}: at CPU ratio {} the stock software's start of the loader collides with its own timer handler", v.name, ratio);
            continue;
        }
        assert_eq!(stop, Stop::Breakpoint, "{}: the installed software did not start the program: {:?}", v.name, m.cpu.fault);
        started = Some(m);
        break;
    }
    let mut m = started.unwrap_or_else(|| panic!("{}: the stock software's start of the loader failed at every speed tried", v.name));
    m.cpu.breakpoints.clear();
    Some((m, v.name.clone(), custom))
}

/// Run until the log has `what` after `from`, in steps of five seconds.
fn until(m: &mut Machine, from: usize, what: &str, seconds: u64) -> Option<usize> {
    let ms = m.cycles_per_ms();
    for _ in 0..seconds / 5 {
        assert_eq!(m.run(5_000 * ms), Stop::Budget, "{:?}", m.cpu.fault);
        let text = String::from_utf8_lossy(&m.console);
        if let Some(at) = text.get(from..).and_then(|t| t.find(what)) {
            return Some(from + at);
        }
    }
    None
}

/// Android Auto's video on the 192 (sdk/examples/h264bench): the
/// stock software starts the SD loader, the loader the benchmark, which
/// decodes an H.264 stream from the card as a phone would send it
/// (tests/data/margin.264: twelve synthetic frames of 800x480 made by
/// tools/aa-streams.sh) and finds every frame as ffmpeg decodes it
/// (margin.crc, the CRC-32s ffmpeg's frames have), twice: with the
/// caches as the stock software leaves them and the decoder as it came,
/// and with the caches set up anew (`cache_setup`: index modes off, P1
/// copy-back) and the decoder's direct copy, under the modelled caches.
#[test]
fn sdk_decodes_h264_from_a_card() {
    use rnse::board::Model;
    let Some(image) = disc() else { return };
    let sdk = kit();
    let Some((mut m, name, _)) = started_by_stock_software(&image, Model::Rnse192, "sdboot") else { return };
    if sdk_example(&image, Model::Rnse192, &own("h264bench")).is_none() { return }
    let bench = std::fs::read(sdk.join("out/h264bench-192.bin")).unwrap();
    let entries = vec![
        rnse::fat::Entry::file("RNSE.BIN", bench),
        rnse::fat::Entry::file("MARGIN.264", include_bytes!("data/margin.264").to_vec()),
        rnse::fat::Entry::file("MARGIN.CRC", include_bytes!("data/margin.crc").to_vec()),
    ];
    let card = rnse::fat::card("VIDEO", &entries, None).unwrap();
    assert!(m.insert_card(0, rnse::dev::sdhi::Card::from_bytes(card).unwrap()));
    let flash = m.board.flash.clone();
    let ms = m.cycles_per_ms();
    m.cpu.breakpoints.clear();
    let text = loop {
        assert_eq!(m.run(1_000 * ms), Stop::Budget, "{}: {:?}", name, m.cpu.fault);
        let text = String::from_utf8_lossy(&m.console).into_owned();
        if text.contains("DONE.") || m.cpu.cycles > 120_000 * ms {
            break text;
        }
    };
    let tail = &text[text.len().saturating_sub(1200)..];
    assert!(text.contains("rnse sdk: h264bench"), "{}: {:?}", name, tail);
    // Each frame's line is the CRC-32 of the frames up to it, which is
    // what each line of the .CRC file has.
    let want: Vec<&str> = std::str::from_utf8(include_bytes!("data/margin.crc")).unwrap().lines().collect();
    assert_eq!(want.len(), 12);
    for crc in &want {
        assert_eq!(text.matches(&format!("{} ", crc)).count(), 2, "{}: frame CRC {} not seen once a pass: {:?}", name, crc, tail);
    }
    let rows: Vec<&str> = text.lines().filter(|l| l.contains("MARGIN ") && (l.starts_with("STOCK ") || l.starts_with("COPY+CB+NOIX "))).collect();
    assert_eq!(rows.len(), 2, "{}: {:?}", name, tail);
    for row in rows {
        assert!(row.ends_with(" OK"), "{}: {}", name, row);
    }
    assert!(!text.contains("unexpected"), "{}: {:?}", name, tail);
    // And back to the SD loader, with the caches as the program found
    // them and the flash as it was.
    let at = text.find("DONE.").unwrap();
    until(&mut m, at, "TEST RETURNED: 0", 90).unwrap_or_else(|| panic!("{}: not back at the loader: {:?}", name, String::from_utf8_lossy(&m.console[at..])));
    assert_eq!(m.board.flash, flash, "{}", name);
    let cache = &m.cpu.cache.trouble;
    assert_eq!((cache.stale_fetches, cache.dirty_discarded), (0, 0), "{}: {:?}", name, cache);
}

/// The slot benchmark (`sdk/examples/linkbench`) as it was run on a unit
/// on 2026-11-16: the SD loader started by the stock software, a card
/// with LINKTEST.BIN in the first slot (there the RP2040 bridge) and the
/// benchmark as LINKBENC.BIN in the second.  The stock way runs first,
/// then the benchmark's own card processor program takes over from the
/// stock one with its pins (which tests/linkbench.rs, with no stock
/// software, never does).
#[test]
fn link_benchmark_from_the_sd_loader() {
    use rnse::board::Model;
    let Some(image) = disc() else { return };
    let sdk = kit();
    let Some((mut m, name, _)) = started_by_stock_software(&image, Model::Rnse192, "sdboot") else { return };
    if sdk_example(&image, Model::Rnse192, &own("linkbench")).is_none() { return }
    let bench = std::fs::read(sdk.join("out/linkbench-192.bin")).unwrap();
    let ms = m.cycles_per_ms();
    m.cpu.breakpoints.clear();
    assert_eq!(m.run(2000 * ms), Stop::Budget);
    // LINKTEST.BIN as tools/linktest.py writes it.
    let file: Vec<u8> = (0..(2u32 << 20) / 4).flat_map(|j| {
        let mut x = j.wrapping_add(1).wrapping_mul(0x9e37_79b1);
        x ^= x >> 16;
        x = x.wrapping_mul(0x85eb_ca6b);
        x ^= x >> 13;
        x.to_be_bytes()
    }).collect();
    let link = rnse::fat::card("LINK", &[rnse::fat::Entry::file("LINKTEST.BIN", file)], None).unwrap();
    // An old card, as the 32 MB one tried on a unit: no answer to CMD8,
    // busy for a few rounds of ACMD41.
    m.board.media.old_cards = true;
    assert!(m.insert_card(0, rnse::dev::sdhi::Card::from_bytes(link).unwrap()));
    m.board.media.old_cards = false;
    assert_eq!(m.run(2000 * ms), Stop::Budget);
    let card = rnse::fat::card("RNSE", &[rnse::fat::Entry::file("LINKBENC.BIN", bench.clone())], None).unwrap();
    let at = m.console.len();
    // The only program on the card: the loader starts it by itself.
    assert!(m.insert_card(1, rnse::dev::sdhi::Card::from_bytes(card).unwrap()));
    let started = until(&mut m, at, "rnse sdk: linkbench", 30).unwrap_or_else(|| panic!("{}: {}", name, String::from_utf8_lossy(&m.console[at..])));
    until(&mut m, started, "DONE.", 400).unwrap_or_else(|| panic!("{}: {}", name, String::from_utf8_lossy(&m.console[started..])));
    let text = String::from_utf8_lossy(&m.console[started..]).into_owned();
    println!("{}", text);
    assert!(text.contains("SLOT 1, STOCK PROGRAM"), "{}: {}", name, text);
    assert!(text.contains("CARD STARTED") && !text.contains("OWN PROGRAM: STEP"), "{}: {}", name, text);
    let summary = &text[text.find("LINKBENCH 1: KB/S").unwrap()..];
    // (Not the comparison for a unit with commands started the old way,
    // "OLD", which on a unit and here gets no response interrupt.)
    for line in summary.lines().filter(|l| l.contains(" KB/S ") && !l.contains(" OLD ")) {
        assert!(line.contains(" B0 T0 L0") && !line.contains("FAIL"), "{}: {}", name, line);
    }
    assert!(!summary.contains("NOT RUN"), "{}: {}", name, summary);
    // The card in the other slot has the program: the results go through
    // it (as through the RP2040 bridge, whose log has them), and the
    // program waits for a new one there and runs it (a bridge gets it
    // over USB from sdbridge/link.py; here the card is changed).
    assert!(text.contains("SLOT 2: LINKBENC.BIN ") && text.contains("RESULTS THROUGH THE OTHER CARD"), "{}: {}", name, text);
    until(&mut m, started, "WAITING FOR A NEW LINKBENC.BIN IN SLOT 2", 60).unwrap_or_else(|| panic!("{}: {}", name, String::from_utf8_lossy(&m.console[started..])));
    assert_eq!(m.run(5000 * ms), Stop::Budget);
    assert!(!String::from_utf8_lossy(&m.console[started..]).contains("A NEW ONE"));
    let mut newer = bench;
    newer.extend_from_slice(&[0; 4]);
    let card = rnse::fat::card("RNSE", &[rnse::fat::Entry::file("LINKBENC.BIN", newer)], None).unwrap();
    m.eject_card(1);
    assert!(m.insert_card(1, rnse::dev::sdhi::Card::from_bytes(card).unwrap()));
    let again = until(&mut m, started, "A NEW ONE: STARTING IT", 60).unwrap_or_else(|| panic!("{}: {}", name, String::from_utf8_lossy(&m.console[started..])));
    let again = until(&mut m, again, "rnse sdk: linkbench", 30).unwrap_or_else(|| panic!("{}: {}", name, String::from_utf8_lossy(&m.console[again..])));
    until(&mut m, again, "RESULTS THERE", 60).unwrap_or_else(|| panic!("{}: {}", name, String::from_utf8_lossy(&m.console[again..])));
}

/// The phone's video on the 192 as a unit runs it (sdbridge/,
/// SDLINK.UF2; sdk/examples/aaview and aaviewer): the SD loader started by
/// the stock software, the bridge in the second slot (its card made up by
/// the bridge's own code, sdbridge/tests/host.c, with tests/data/margin.264
/// laid into AALINK.BIN as a phone's messages), a card in the first with
/// AAVIEW.BIN and AAVIEWER.IMG.  The loader starts AAVIEW.BIN, that loads
/// the viewer and enters it, the viewer finds the bridge through the
/// stock card program, takes the slot over with its own, decodes every
/// picture, each frame's CRC-32 as ffmpeg's (the viewer built with
/// -DAA_CRC), and plays the stream's sound (a tone) on the other card
/// processor.  RETURN held goes back to the loader.  Needs a host C
/// compiler as well (tests/aaviewer.rs has the viewer with no firmware).
#[test]
fn android_auto_viewer_from_the_sd_loader() {
    use rnse::board::Model;
    let Some(image) = disc() else { return };
    let root = std::path::Path::new(env!("CARGO_MANIFEST_DIR"));
    let sdk = kit();
    let Some((mut m, name, _)) = started_by_stock_software(&image, Model::Rnse192, "sdboot") else { return };
    if sdk_example(&image, Model::Rnse192, &own("aaview")).is_none() { return }
    let first = std::fs::read(sdk.join("out/aaview-192.bin")).unwrap();
    let built = std::process::Command::new("sh").arg(sdk.join("build.sh")).arg("192").arg(own("aaviewer"))
        .env("EXTRA_CFLAGS", "-DAA_CRC").output().unwrap();
    assert!(built.status.success(), "{}", String::from_utf8_lossy(&built.stderr));
    let viewer = std::fs::read(sdk.join("out/aaviewer-192.bin")).unwrap();
    let _ = std::process::Command::new("sh").arg(sdk.join("build.sh")).arg("192").arg(own("aaviewer")).output();
    // The bridge's card, from its host test program.
    let dir = std::env::temp_dir().join(format!("rnse-aaview-{}", std::process::id()));
    std::fs::create_dir_all(&dir).unwrap();
    let tool = dir.join("host");
    let src = root.join("src");
    let Ok(cc) = std::process::Command::new("cc").args(["-O2", "-o"]).arg(&tool).arg(root.join("tests/host.c"))
        .arg(src.join("card.c")).arg(src.join("volume.c")).arg(src.join("crc.c")).arg(src.join("aap.c"))
        .arg(src.join("aastream.c")).output() else { return };
    assert!(cc.status.success(), "{}", String::from_utf8_lossy(&cc.stderr));
    let bridge_image = dir.join("bridge.img");
    // With 2 s of a 1 kHz tone as the phone's media sound.
    assert!(std::process::Command::new(&tool).arg(&bridge_image).arg(root.join("tests/data/margin.264")).arg("2000").status().unwrap().success());
    let bridge = std::fs::read(&bridge_image).unwrap();
    std::fs::remove_dir_all(&dir).ok();
    let want: Vec<String> = std::fs::read_to_string(root.join("tests/data/margin.crc")).unwrap()
        .lines().map(|l| l.trim().to_ascii_lowercase()).filter(|l| !l.is_empty()).collect();

    let ms = m.cycles_per_ms();
    m.cpu.breakpoints.clear();
    assert_eq!(m.run(2000 * ms), Stop::Budget);
    m.speaker = Some(Vec::new());
    assert!(m.insert_card(1, rnse::dev::sdhi::Card::from_bytes(bridge).unwrap()));
    assert_eq!(m.run(2000 * ms), Stop::Budget);
    let card = rnse::fat::card("RNSE", &[rnse::fat::Entry::file("AAVIEW.BIN", first), rnse::fat::Entry::file("AAVIEWER.IMG", viewer)], None).unwrap();
    let at = m.console.len();
    // The only program on the card: the loader starts it by itself.
    assert!(m.insert_card(0, rnse::dev::sdhi::Card::from_bytes(card).unwrap()));
    let started = until(&mut m, at, "rnse sdk: aaviewer", 60).unwrap_or_else(|| panic!("{}: {}", name, String::from_utf8_lossy(&m.console[at..])));
    let crcs = |m: &Machine| -> Vec<String> {
        String::from_utf8_lossy(&m.console[started..]).lines().filter_map(|l| l.strip_prefix("aaviewer: frame "))
            .filter_map(|l| l.split(" crc ").nth(1)).map(|c| c.trim().to_ascii_lowercase()).collect()
    };
    for _ in 0..1200 {
        if crcs(&m).len() >= want.len() {
            break;
        }
        assert_eq!(m.run(100 * ms), Stop::Budget, "{}: {:?}: {}", name, m.cpu.fault, String::from_utf8_lossy(&m.console[started..]));
    }
    // The sound: the tone heard through the amplifier's decoder input
    // (at the viewer's starting volume: quiet, but its pitch is there).
    assert_eq!(m.run(2500 * ms), Stop::Budget);
    let heard = m.speaker.take().unwrap();
    let right: Vec<i16> = heard.iter().skip(1).step_by(2).copied().collect();
    let pitches: Vec<u32> = right.chunks(22_050).map(|c| 2 * c.windows(2).filter(|w| w[0] < 0 && w[1] >= 0).count() as u32).collect();
    assert!(pitches.iter().filter(|p| p.abs_diff(1000) <= 8).count() >= 2, "{}: the tone: {:?}", name, pitches);
    let text = String::from_utf8_lossy(&m.console[started..]).into_owned();
    println!("{}", text);
    assert!(text.contains("BRIDGE IN SLOT 2"), "{}: {}", name, text);
    let got = crcs(&m);
    assert_eq!(got.len(), want.len(), "{}: {}", name, text);
    for (i, (g, w)) in got.iter().zip(want.iter()).enumerate() {
        assert_eq!(g.trim_start_matches('0'), w.trim_start_matches('0'), "{}: frame {}: {}", name, i, text);
    }
    // RETURN held: back to the loader, through aaview.
    let before = m.console.len();
    assert!(m.panel_key("RETURN", true));
    assert_eq!(m.run(2500 * ms), Stop::Budget);
    assert!(m.panel_key("RETURN", false));
    until(&mut m, before, "TEST ENDED BY HOLDING RETURN", 30).unwrap_or_else(|| panic!("{}: {}", name, String::from_utf8_lossy(&m.console[before..])));
}

/// The viewer as a disc's own program on the 193, as it goes into a car:
/// no loader, no card with a program, nothing pushed.  The stock software
/// (RNSE_DISC's V575, or that of RNSE_UNIT_DISC when the unit has other
/// software than the disc was made from) takes the disc, index 0990, for
/// an update and starts the viewer, built as for the car (no -DAA_CRC:
/// its reports are the CAN records).  The bridge's card is in the slot
/// the software calls SD2: found (0xd0 1), every picture shown (0xd5 0),
/// the screen not blank; the display key and CD EJECT answer; and with
/// the key out of the ignition lock for ten seconds it says so (0xda)
/// and restarts.
#[test]
fn android_auto_viewer_from_its_own_disc_on_the_193() {
    use rnse::board::Model;
    let Some(image) = disc() else { return };
    let root = std::path::Path::new(env!("CARGO_MANIFEST_DIR"));
    let sdk = kit();
    let variants = fw::load_variants(&image).unwrap();
    let Some(v) = variants.iter().find(|v| Model::for_variant(&v.name) == Some(Model::Rnse193)) else { return };
    let built = std::process::Command::new("sh").arg(sdk.join("build.sh")).arg("193").arg(own("aaviewer")).output().unwrap();
    if !built.status.success() {
        let text = String::from_utf8_lossy(&built.stderr);
        assert!(text.contains("gcc: not found") || text.contains("gcc: command not found"), "{}", text);
        return;
    }
    let program = std::fs::read(sdk.join("out/aaviewer-193.bin")).unwrap();
    let (mut custom, _) = fw::custom_loader(&image, &v.name, &program).unwrap();
    fw::set_disc_index(&mut custom, &v.name, "0990").unwrap();
    if let Some(path) = std::env::var_os("RNSE_AA_CAR_ISO") {
        std::fs::write(path, &custom).unwrap();
    }
    // The unit's own software.
    let unit_image = std::env::var_os("RNSE_UNIT_DISC").map(|p| std::fs::read(p).expect("RNSE_UNIT_DISC is not readable")).unwrap_or_else(|| image.clone());
    let unit_variants = fw::load_variants(&unit_image).unwrap();
    let installed = unit_variants.iter().find(|x| x.name == v.name).expect("RNSE_UNIT_DISC has no software for this unit");
    let index = fw::IndexInfo::from_disc(&unit_image, &v.name).unwrap();
    println!("installed: {} index {}", v.name, index.sofidx);
    // The bridge's card.
    let dir = std::env::temp_dir().join(format!("rnse-aacar-{}", std::process::id()));
    std::fs::create_dir_all(&dir).unwrap();
    let tool = dir.join("host");
    let src = root.join("src");
    let Ok(cc) = std::process::Command::new("cc").args(["-O2", "-o"]).arg(&tool).arg(root.join("tests/host.c"))
        .arg(src.join("card.c")).arg(src.join("volume.c")).arg(src.join("crc.c")).arg(src.join("aap.c"))
        .arg(src.join("aastream.c")).output() else { return };
    assert!(cc.status.success(), "{}", String::from_utf8_lossy(&cc.stderr));
    let bridge_image = dir.join("bridge.img");
    assert!(std::process::Command::new(&tool).arg(&bridge_image).arg(root.join("tests/data/margin.264")).arg("2000").status().unwrap().success());
    let bridge = std::fs::read(&bridge_image).unwrap();
    std::fs::remove_dir_all(&dir).ok();

    let mut m = Machine::for_model(Model::Rnse193);
    m.set_cpu_ratio(8);
    m.echo_console = false;
    m.scramble_ram();
    m.cache_model();
    m.install_boot_stub(&v.name);
    m.install(installed, &index);
    m.atapi().load(custom.clone());
    m.start_os(installed).unwrap();
    m.set_ignition(true);
    let ms = m.cycles_per_ms();
    let entry = fw::load_variants(&custom).unwrap().iter().find(|x| x.name == v.name).unwrap().module("LDM").unwrap().entries[0];
    m.cpu.breakpoints.push(entry);
    let mut stop = Stop::Budget;
    for _ in 0..60 {
        if stop != Stop::Budget {
            break;
        }
        stop = m.run(1_000 * ms);
    }
    assert_eq!(stop, Stop::Breakpoint, "the installed software ({}) did not start the disc's program: {:?}", index.sofidx, m.cpu.fault);
    m.cpu.breakpoints.clear();
    m.can().tx.clear();
    assert!(m.insert_card(0, rnse::dev::sdhi::Card::from_bytes(bridge).unwrap()));
    let records = |m: &mut Machine, test: u8, item: u8| -> Vec<u32> {
        m.can().tx.iter().filter(|f| f.id == 0x7f8 && f.len == 8 && f.data[0] == test && f.data[1] == item)
            .map(|f| u32::from_be_bytes([f.data[2], f.data[3], f.data[4], f.data[5]])).collect()
    };
    let mut shown = 0;
    for _ in 0..600 {
        assert_eq!(m.run(100 * ms), Stop::Budget, "{:?}", m.cpu.fault);
        shown = records(&mut m, 0xd5, 0).last().copied().unwrap_or(0);
        if shown >= 12 {
            break;
        }
    }
    assert_eq!(m.resets, 0, "the watchdog reset the unit");
    assert!(!records(&mut m, 0xd0, 1).is_empty(), "the bridge was not found");
    assert_eq!(shown, 12, "pictures shown");
    let (w, h, rgb) = m.render();
    assert_eq!((w, h), (800, 480));
    let first = [rgb[0], rgb[1], rgb[2]];
    assert!(rgb.chunks(3).any(|p| p != first), "a blank screen");
    if let Some(path) = std::env::var_os("RNSE_AA_CAR_SHOT") {
        std::fs::write(path, rnse::png::encode_rgb(w, h, &rgb)).unwrap();
    }
    // The display key opens the display; CD EJECT ejects the disc.
    let was = m.display_pos();
    assert!(m.panel_key("EJECT", true));
    assert_eq!(m.run(200 * ms), Stop::Budget);
    assert!(m.panel_key("EJECT", false));
    assert_eq!(m.run(3_000 * ms), Stop::Budget, "{:?}", m.cpu.fault);
    assert!(m.display_pos() <= 94, "the display did not open: {} then {}", was, m.display_pos());
    assert_eq!(m.display_motor(), 0, "the motor stops when open");
    let before = m.atapi().ejects;
    assert!(m.panel_key("CD_EJECT", true));
    assert_eq!(m.run(500 * ms), Stop::Budget);
    assert!(m.panel_key("CD_EJECT", false));
    assert_eq!(m.run(500 * ms), Stop::Budget, "{:?}", m.cpu.fault);
    let ejects = m.atapi().ejects;
    assert_eq!(ejects, before + 1, "CD EJECT did not eject the disc");
    // The key out.
    m.set_ignition(false);
    let mut restarted = false;
    for _ in 0..130 {
        restarted |= m.run(100 * ms) != Stop::Budget;
        if restarted || !records(&mut m, 0xda, 0).is_empty() {
            break;
        }
    }
    assert_eq!(records(&mut m, 0xda, 0), vec![10], "no hand-back with the key out");
}

/// aastock/apfmwrite (asked for, for a bench 193): pushed to the SD
/// loader, it writes the module APFM it carries to the flash in the
/// place of the one that is there, and nothing else: every byte outside
/// the module's erase block is as before, the block is the new module
/// and 0xff behind it, and the stock software then starts with the new
/// module's program (aastock/diag.c answers on CAN).  With something
/// behind the module in its block it writes nothing at all.
#[test]
fn apfm_written_over_can_and_nothing_else() {
    use rnse::board::Model;
    use rnse::dev::hcan::Frame;
    let Some(stock) = disc() else { return };
    let here = std::path::Path::new(env!("CARGO_MANIFEST_DIR"));
    let variants = fw::load_variants(&stock).unwrap();
    let Some(v) = variants.iter().find(|v| v.name == "V575") else { return };
    // What is there: a program behind APFM that does nothing.
    let (load, at) = fw::staged_place(&v.module("APFM").unwrap().data).unwrap();
    let place = load + at as u32;
    let mut nothing = b"RNST".to_vec();
    nothing.extend_from_slice(&place.to_be_bytes());
    for _ in 0..3 {
        nothing.extend_from_slice(&(place + 0x18).to_be_bytes());
    }
    nothing.extend_from_slice(&0u32.to_be_bytes());
    nothing.extend_from_slice(&[0x00, 0x0b, 0x00, 0x09]);
    let old = fw::staged_disc(&stock, "V575", &nothing).unwrap();
    // What is to be there: the diagnostic resident.
    let built = std::process::Command::new("sh").arg(here.join("aastock/build.sh")).env("DIAG", "1").output().unwrap();
    if !built.status.success() {
        return;
    }
    let short = std::fs::read(here.join("aastock/out/aadiag.bin")).unwrap();
    // Once as it is (one block), once with 140 KiB behind it that
    // nothing reads (two blocks).
    for long in [false, true] {
    let mut diag = short.clone();
    if long {
        diag.extend((0..140 * 1024u32).map(|i| (i * 7 + 1) as u8));
    }
    let new = fw::staged_disc(&stock, "V575", &diag).unwrap();
    let module = {
        let nv = fw::load_variants(&new).unwrap();
        let m = nv.iter().find(|v| v.name == "V575").unwrap().module("APFM").unwrap().clone();
        m.data[..m.size as usize].to_vec()
    };
    let file = std::env::temp_dir().join(format!("apfmwrite-{}-APFM.BIN", std::process::id()));
    std::fs::write(&file, &module).unwrap();
    let built = std::process::Command::new("sh").arg(here.join("aastock/apfmwrite/build.sh")).arg(&file).env("RNSE_SDK", kit()).output().unwrap();
    std::fs::remove_file(&file).ok();
    assert!(built.status.success(), "aastock/apfmwrite/build.sh: {}", String::from_utf8_lossy(&built.stderr));
    let writer = std::fs::read(here.join("aastock/out/apfmwrite-193.bin")).unwrap();

    const BLOCK: usize = 0x00b0_0000;
    let blocks = module.len().div_ceil(0x2_0000);
    assert_eq!(blocks, if long { 2 } else { 1 });
    #[allow(non_snake_case)]
    let SIZE: usize = blocks * 0x2_0000;
    for spoiled in if long { vec![false] } else { vec![true, false] } {
        let card = rnse::fat::card("W", &[rnse::fat::Entry::file("RNSE.BIN", writer.clone())], None).unwrap();
        let Some((mut m, name, _)) = started_by_stock_software(&old, Model::Rnse193, "sdload193") else { return };
        let ms = m.cycles_per_ms();
        if spoiled {
            m.board.flash[BLOCK + 0x1_8000] = 0x5a;
        }
        let before = m.board.flash.clone();
        let erased = m.board.flash_ctl.erased_sectors;
        assert!(m.insert_card(0, rnse::dev::sdhi::Card::from_bytes(card).unwrap()));
        for _ in 0..40 {
            if m.can().tx.iter().any(|f| f.id == 0x7f8 && f.data[0] == 0x76 && f.data[1] >= 1) {
                break;
            }
            assert_eq!(m.run(500 * ms), Stop::Budget, "{}: {:?}", name, m.cpu.fault);
        }
        assert!(m.panel_key("SELECT", true));
        let mut waited = 0;
        while !m.can().tx.iter().any(|f| f.id == 0x7f8 && f.data[0] == 0xff && f.data[1] == 0xff) {
            match m.run(500 * ms) {
                Stop::Budget => {}
                Stop::Fault if m.cpu.fault.as_deref() == Some("reset requested") => {}
                Stop::Fault if m.cpu.fault.as_deref().is_some_and(|f| f.contains("stopped itself")) => break,
                other => panic!("{}: {:?} {:?}", name, other, m.cpu.fault),
            }
            waited += 1;
            assert!(waited < 240, "{}: no end: {:?}", name, m.cpu.fault);
        }
        let rec = |m: &mut Machine, test: u8, item: u8| m.can().tx.iter()
            .find(|f| f.id == 0x7f8 && f.data[0] == test && f.data[1] == item)
            .map(|f| (u32::from_be_bytes([f.data[2], f.data[3], f.data[4], f.data[5]]), u16::from_be_bytes([f.data[6], f.data[7]])));
        let flash = m.board.flash.clone();
        if spoiled {
            assert_eq!(rec(&mut m, 0xc1, 4).map(|r| r.0), Some((BLOCK + 0x1_8000) as u32), "the block is not erased behind the module: refused");
            assert!(rec(&mut m, 0xc2, 0).is_none() && flash == before, "something was written all the same");
            continue;
        }
        assert!(m.can().tx.iter().all(|f| !(f.id == 0x7f8 && f.data[0] == 0xc1)), "a check failed");
        assert_eq!(rec(&mut m, 0xc2, 1).map(|r| r.1), Some(0), "the block erased");
        assert_eq!(rec(&mut m, 0xc4, 0), Some((0, 0)), "every word reads as written");
        assert_eq!(rec(&mut m, 0xc5, 0).map(|r| r.1), Some(1), "the module's sum is its header's");
        assert!(flash[..BLOCK] == before[..BLOCK] && flash[BLOCK + SIZE..] == before[BLOCK + SIZE..], "the flash outside the module's block has changed");
        assert!(flash[BLOCK..BLOCK + module.len()] == module[..] && flash[BLOCK + module.len()..BLOCK + SIZE].iter().all(|&b| b == 0xff), "the block is not the new module");
        assert_eq!(m.board.flash_ctl.erased_sectors - erased, blocks as u64, "the module's blocks erased, and no other");

        // And the stock software with it: the resident answers.
        let index = fw::IndexInfo::from_disc(&stock, "V575").unwrap();
        let mut m = Machine::for_model(Model::Rnse193);
        m.echo_console = false;
        m.scramble_ram();
        m.cache_model();
        m.install_boot_stub("V575");
        m.board.flash = flash;
        m.radio.version.copy_from_slice(index.audver.as_bytes());
        m.set_ignition(true);
        m.start_os(v).unwrap();
        let ms = m.cycles_per_ms();
        assert_eq!(m.run(30_000 * ms), Stop::Budget, "{:?}", m.cpu.fault);
        m.can().tx.retain(|f| f.id != 0x7f3);
        m.can_frame(Frame::new(0x7f2, &[1, 5, 0, 0, 0, 0, 0, 0]));
        assert_eq!(m.run(1_000 * ms), Stop::Budget, "{:?}", m.cpu.fault);
        let answer = m.can().tx.iter().find(|f| f.id == 0x7f3 && f.data[0] == 1).map(|f| f.data);
        assert!(answer.is_some_and(|a| a[1] == 0 && a[5] >= 4), "the resident's answer: {:02x?}", answer);
    }
    }
}
