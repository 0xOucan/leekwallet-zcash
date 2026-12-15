//! `zecz`: LeekWallet Zcash development companion.
//!
//! A watch-only wallet for a hardware-wallet account (Orchard + P2PKH UFVK,
//! no Sapling). It builds PCZTs for the device to sign, proves them while
//! the device signs, applies the returned `.zsig`, and broadcasts.
//!
//! The work is done by the `zecz` library (zecz-core); this binary parses
//! arguments and prints what the library returns.

use std::fs;
use std::path::{Path, PathBuf};

use anyhow::{anyhow, bail, Context, Result};
use clap::{Parser, Subcommand, ValueEnum};

use zecz::device::{self, Device};
use zecz::keys::DevAccount;
use zecz::seed_card::{self, NewCard};
use zecz::soft_signer;
use zecz::wallet::{
    self, format_zec, parse_zec, AccountSpec, Addresses, FinishEvent, InitEvent, InitOutcome, SendRequest, SyncEvent,
};
use zecz::zsig::{self, Zsig};
use zecz::{Network, Profile, Wallet};

mod qr;

#[derive(Clone, Copy, Debug, ValueEnum)]
enum Net {
    Test,
    Main,
}

#[derive(Parser)]
#[command(name = "zecz", version, about = "LeekWallet Zcash development companion (watch-only wallet, PCZT builder, prover)")]
struct Cli {
    /// Zcash network.
    #[arg(long, global = true, value_enum, default_value = "test")]
    network: Net,
    /// Wallet data directory.
    #[arg(long, global = true, default_value = "./zecz-data")]
    data_dir: PathBuf,
    /// lightwalletd gRPC endpoint [default: https://testnet.zec.rocks:443 (test), https://zec.rocks:443 (main)]
    #[arg(long, global = true)]
    server: Option<String>,
    #[command(subcommand)]
    cmd: Cmd,
}

/// Showing the signer view as an animated ur:leek-pczt QR.
#[derive(clap::Args, Clone, Debug)]
struct QrShow {
    /// Show the signer view as an animated ur:leek-pczt QR in
    /// this terminal for the board's camera (implies --compact).
    #[arg(long)]
    qr: bool,
    /// Write a self-contained HTML page that loops the QR in a
    /// browser, for a terminal too small for the code (implies --compact).
    #[arg(long, value_name = "FILE")]
    qr_html: Option<PathBuf>,
    /// Largest UR fragment in bytes: smaller is fewer modules per code (easier
    /// for the board's camera) and more frames.
    #[arg(long, default_value_t = qr::DEFAULT_FRAGMENT, value_name = "BYTES")]
    qr_fragment: usize,
    /// Milliseconds each frame stays up.
    #[arg(long, default_value_t = qr::DEFAULT_INTERVAL_MS, value_name = "MS")]
    qr_interval: u64,
    /// The UR type of the loop: ours, or Keystone's ur:zcash-pczt (the same
    /// signer view in a CBOR map {1: bytes}), which the board also reads. The
    /// board answers ur:leek-zsig either way.
    #[arg(long, value_enum, default_value_t = QrType::LeekPczt)]
    qr_type: QrType,
}

/// The UR type `--qr-type` shows the signer view as.
#[derive(Clone, Copy, Debug, PartialEq, Eq, ValueEnum)]
enum QrType {
    /// ur:leek-pczt, a CBOR byte string.
    LeekPczt,
    /// ur:zcash-pczt, Keystone's CBOR map {1: bytes}.
    ZcashPczt,
}

impl QrType {
    fn encoder(self, view: &[u8], max_fragment: usize) -> Result<leek_ur::Encoder> {
        match self {
            QrType::LeekPczt => leek_ur::Encoder::leek_pczt(view, max_fragment),
            QrType::ZcashPczt => leek_ur::Encoder::zcash_pczt(view, max_fragment),
        }
        .map_err(|e| anyhow!("{e}"))
    }
}

/// How to reach the board: its USB serial port, or Bluetooth LE.
#[derive(Clone, Copy, Debug, PartialEq, Eq, ValueEnum)]
enum LinkKind {
    Usb,
    Ble,
}

/// The link options of every command that talks to the board.
#[derive(clap::Args, Clone, Debug, Default)]
struct LinkArgs {
    /// The link to the board: usb (needs --port) or ble (Bluetooth LE).
    /// Default: ble when --ble or --ble-addr is given, else usb.
    #[arg(long, value_enum)]
    link: Option<LinkKind>,
    /// Use Bluetooth LE (the same as --link ble). The board must be on its
    /// Bluetooth link: Settings → Link → Bluetooth.
    #[arg(long)]
    ble: bool,
    /// USB: the board's serial port (e.g. /dev/ttyACM0), or a zdev PTY.
    #[arg(long)]
    port: Option<String>,
    /// Bluetooth: the board's address, as `zecz device-scan` lists it.
    /// Needed only when more than one board is advertising; implies --ble.
    #[arg(long, value_name = "ADDR")]
    ble_addr: Option<String>,
    /// Bluetooth: how long to scan for boards, in seconds.
    #[arg(long, value_name = "SECS", default_value_t = DEFAULT_BLE_SCAN_SECS)]
    ble_scan: u64,
}

const DEFAULT_BLE_SCAN_SECS: u64 = 4;

/// A resolved link.
#[derive(Clone, Debug, PartialEq, Eq)]
enum Link {
    Usb(String),
    /// A board by address, or the only one advertising.
    Ble { addr: Option<String>, scan: std::time::Duration },
}

impl LinkArgs {
    fn resolve(&self) -> Result<Link> {
        let wants_ble = self.ble || self.ble_addr.is_some();
        if self.link == Some(LinkKind::Usb) && wants_ble {
            bail!("--link usb cannot be combined with --ble or --ble-addr");
        }
        if !(1..=60).contains(&self.ble_scan) {
            bail!("--ble-scan is 1 to 60 seconds");
        }
        if wants_ble || self.link == Some(LinkKind::Ble) {
            if self.port.is_some() {
                bail!("--port is the USB link; leave it out for Bluetooth (or drop --ble)");
            }
            let addr = self.ble_addr.as_deref().map(str::trim).filter(|a| !a.is_empty()).map(str::to_string);
            if self.ble_addr.is_some() && addr.is_none() {
                bail!("--ble-addr is empty; `zecz device-scan` lists the boards' addresses");
            }
            return Ok(Link::Ble { addr, scan: std::time::Duration::from_secs(self.ble_scan) });
        }
        match self.port.as_deref().map(str::trim) {
            Some(p) if !p.is_empty() => Ok(Link::Usb(p.to_string())),
            _ => bail!("choose the link to the board: --port /dev/ttyACM0 (USB) or --ble (Bluetooth)"),
        }
    }
}

impl QrShow {
    fn wanted(&self) -> bool {
        self.qr || self.qr_html.is_some()
    }
}

#[derive(Subcommand)]
enum Cmd {
    /// Create the wallet and import the device account (UFVK) as watch-only.
    Init {
        /// Unified full viewing key exported by the device (Orchard + P2PKH).
        #[arg(long)]
        ufvk: String,
        /// Account birthday height (first block that may contain its notes).
        #[arg(long)]
        birthday: u32,
        /// ZIP 32 seed fingerprint (32 bytes hex) of the device seed.
        #[arg(long)]
        seed_fingerprint: String,
        /// ZIP 32 account index.
        #[arg(long)]
        account_index: u32,
        #[arg(long, default_value = "leekwallet")]
        name: String,
    },
    /// DEV ONLY: derive the device account from a mnemonic and run `init`.
    InitDev {
        #[arg(long)]
        mnemonic: String,
        #[arg(long, default_value = "")]
        passphrase: String,
        #[arg(long, default_value_t = 0)]
        account: u32,
        #[arg(long)]
        birthday: u32,
        #[arg(long, default_value = "leekwallet-dev")]
        name: String,
    },
    /// Seal a seed phrase into a .zkv file for the device's SD card.
    /// Handles the phrase on this computer: use an offline machine for real
    /// funds. The file passphrase is read from ZECZ_ZKV_PASSPHRASE or stdin.
    ZkvNew {
        #[arg(long)]
        mnemonic: String,
        /// Output file; the device lists 8.3 names such as SEED1.ZKV.
        #[arg(long)]
        out: PathBuf,
        #[arg(long)]
        birthday: u32,
        #[arg(long, default_value_t = 0)]
        account: u32,
        #[arg(long, default_value = "")]
        label: String,
        #[arg(long, default_value_t = zecz::zkv::ITERATIONS_DEFAULT)]
        iterations: u32,
    },
    /// Open a .zkv file and show what the device will load from it (seed
    /// fingerprint, account, birthday, UFVK). Never prints the phrase.
    ZkvOpen {
        #[arg(long = "in")]
        input: PathBuf,
        /// BIP 39 passphrase applied on top, as on the device.
        #[arg(long, default_value = "")]
        passphrase: String,
    },
    /// Scan the chain through lightwalletd until the wallet is up to date.
    Sync {
        /// Blocks per scan batch.
        #[arg(long, default_value_t = 1000)]
        batch: u32,
    },
    /// Show the lightwalletd server's chain tip (handy for picking a birthday).
    Tip,
    /// Show balances.
    Balance,
    /// Show the default unified address and its transparent address.
    Address,
    /// Show the account's transactions, newest first.
    History {
        /// At most this many.
        #[arg(long, default_value_t = 50)]
        limit: u32,
    },
    /// Build an unsigned PCZT for the device.
    Send {
        /// Recipient (unified, Orchard-only unified, or transparent address).
        #[arg(long)]
        to: String,
        /// Amount in zatoshis (or ZEC with --zec).
        #[arg(long)]
        amount: String,
        /// Interpret --amount as ZEC.
        #[arg(long)]
        zec: bool,
        /// Memo text (shielded recipients only).
        #[arg(long)]
        memo: Option<String>,
        /// Where to write the signer view for the device.
        #[arg(long)]
        out: PathBuf,
        /// Write the compact signer view (v2 PCZT, about half the bytes and
        /// QR frames). The device rebuilds the fields it leaves out.
        #[arg(long)]
        compact: bool,
        #[command(flatten)]
        qr: QrShow,
    },
    /// Build an unsigned PCZT that moves every transparent coin of the
    /// account into its shielded pool (Ironwood from NU6.3).
    Shield {
        /// Where to write the signer view for the device.
        #[arg(long)]
        out: PathBuf,
        /// Write the compact signer view (v2 PCZT).
        #[arg(long)]
        compact: bool,
        #[command(flatten)]
        qr: QrShow,
    },
    /// Show an unsigned PCZT (from `send --out`) as an animated
    /// ur:leek-pczt QR, in the terminal (default) or as an HTML page.
    QrShow {
        #[arg(long = "in")]
        input: PathBuf,
        #[command(flatten)]
        qr: QrShow,
        /// For the camera bench: step through the presets (90/500, 90/350,
        /// 120/400, 150/350, 150/250, 200/300 by default), Enter when the
        /// board completes each, and print the time each took.
        #[arg(long)]
        sweep: bool,
        /// Presets for --sweep, as FRAGMENT/MS, comma separated.
        #[arg(long, value_name = "B/MS,...", requires = "sweep")]
        presets: Option<String>,
    },
    /// Read the board's animated ur:leek-zsig and write the
    /// .zsig for `finish --sigs`. From a webcam (build with --features
    /// qr-camera, Linux V4L2), or from a file of UR parts, one per line.
    QrScan {
        /// Where to write the .zsig.
        #[arg(long)]
        out: PathBuf,
        /// Read the parts from this file instead of a camera.
        #[arg(long, value_name = "PARTS.TXT")]
        from_file: Option<PathBuf>,
        /// The V4L2 camera.
        #[arg(long, default_value = "/dev/video0")]
        camera: PathBuf,
        /// Give up after this many seconds of scanning.
        #[arg(long, default_value_t = 180)]
        timeout: u64,
        /// The unsigned PCZT the board was shown: the .zsig must name its
        /// hash (checked again by `finish`).
        #[arg(long)]
        pczt: Option<PathBuf>,
    },
    /// List the LeekWallet boards advertising over Bluetooth LE (address
    /// and name), for --ble-addr. Does not connect.
    DeviceScan {
        /// How long to scan, in seconds.
        #[arg(long, value_name = "SECS", default_value_t = DEFAULT_BLE_SCAN_SECS)]
        ble_scan: u64,
    },
    /// Pair with the device (the six-digit code) and show its firmware and
    /// what it can sign. A check of the link; shares no key.
    DeviceFeatures {
        #[command(flatten)]
        link: LinkArgs,
    },
    /// Pair with the device, export its account (UFVK) and run `init`.
    DeviceInit {
        #[command(flatten)]
        link: LinkArgs,
        /// ZIP 32 account index on the device.
        #[arg(long, default_value_t = 0)]
        account: u32,
        /// Account birthday height (first block that may contain its notes).
        /// Optional when the device already knows it; given, it is also
        /// recorded on the device for the next companion.
        #[arg(long)]
        birthday: Option<u32>,
        #[arg(long, default_value = "leekwallet")]
        name: String,
    },
    /// Show this wallet's address on the device; the user confirms there
    /// that it is the same one.
    DeviceShowAddress {
        #[command(flatten)]
        link: LinkArgs,
        #[arg(long, default_value_t = 0)]
        account: u32,
    },
    /// Have the device check, show and sign a PCZT; write its .zsig.
    SignDevice {
        #[command(flatten)]
        link: LinkArgs,
        /// ZIP 32 account index on the device.
        #[arg(long, default_value_t = 0)]
        account: u32,
        /// The unsigned PCZT (from `send --out`).
        #[arg(long = "in")]
        input: PathBuf,
        #[arg(long)]
        out: PathBuf,
    },
    /// DEV ONLY: sign a PCZT with keys from a mnemonic and write a .zsig.
    SignSoft {
        #[arg(long)]
        mnemonic: String,
        #[arg(long, default_value = "")]
        passphrase: String,
        #[arg(long, default_value_t = 0)]
        account: u32,
        #[arg(long = "in")]
        input: PathBuf,
        #[arg(long)]
        out: PathBuf,
    },
    /// Prove, apply the device signatures, store, and broadcast.
    Finish {
        /// The unsigned PCZT that was given to the signer (from `send --out`).
        #[arg(long)]
        pczt: PathBuf,
        /// The signer's .zsig.
        #[arg(long)]
        sigs: PathBuf,
        /// Build and store the transaction, but do not broadcast it.
        #[arg(long)]
        no_broadcast: bool,
    },
}

fn print_addresses(a: &Addresses) {
    println!("Unified address (Orchard + P2PKH, diversifier {}):", a.diversifier_index);
    println!("  {}", a.unified);
    if let Some(t) = &a.transparent {
        println!("Transparent address (same index):");
        println!("  {t}");
    }
    println!("Orchard-only unified address:");
    println!("  {}", a.orchard_only);
}

fn print_progress(e: FinishEvent) {
    match e {
        FinishEvent::SignaturesApplied { count } => println!("Applied {count} signature(s); all verify against rk"),
        FinishEvent::Proving(zecz::authorize::ProveEvent::LoadingKey { pool, circuit }) => {
            eprintln!("Loading the {pool} proving key ({circuit}) ...")
        }
        FinishEvent::Proving(zecz::authorize::ProveEvent::Proving { pool }) => eprintln!("Proving the {pool} bundle ..."),
        FinishEvent::Stored { txid, size, .. } => println!("Transaction {txid} ({size} B) stored in the wallet"),
    }
}

async fn cmd_init(profile: Profile, spec: &AccountSpec, birthday: u32) -> Result<()> {
    let data_dir = profile.data_dir.clone();
    let (_, outcome) = Wallet::init(profile, spec, birthday, |e| match e {
        InitEvent::FetchingTreeState { height, server } => eprintln!("Fetching tree state at height {height} from {server} ..."),
    })
    .await?;
    match outcome {
        InitOutcome::AlreadyImported { addresses } => {
            println!("Account already imported in {}.", data_dir.display());
            print_addresses(&addresses);
        }
        InitOutcome::Imported(a) => {
            println!("Imported account {:?} ({}), birthday {}", a.name, a.uuid, a.birthday);
            if let Some(o) = a.origin {
                println!("Seed fingerprint {}, ZIP 32 account {}", hex::encode(o.seed_fingerprint), o.account_index);
                // The short form the device shows on its home and wallet screens.
                println!("ZFP {} (compare with the device)", o.short_fingerprint());
            }
            print_addresses(&a.addresses);
        }
    }
    Ok(())
}

async fn cmd_sync(profile: Profile, batch: u32) -> Result<()> {
    let mut w = Wallet::open(profile)?;
    let status = w
        .sync(batch, |e| match e {
            SyncEvent::Started { server, tip } => eprintln!("Syncing with {server} (chain tip {tip}) ..."),
            SyncEvent::Scanned(r) => match r.tip {
                Some(t) => eprintln!("  scanned {}..{} ({} blocks behind tip {t})", r.start, r.end, t.saturating_sub(r.end.saturating_sub(1))),
                None => eprintln!("  scanned {}..{}", r.start, r.end),
            },
            SyncEvent::Transactions(t) => {
                if t.stored + t.statuses + t.vanished_coins > 0 {
                    eprintln!(
                        "  fetched {} full transaction(s), {} status(es); {} transparent coin(s) found spent on chain",
                        t.stored, t.statuses, t.vanished_coins
                    );
                }
                if t.failed > 0 {
                    eprintln!("  {} transaction data request(s) failed; the next sync retries them", t.failed);
                }
            }
        })
        .await?;
    match status {
        Some(s) => println!(
            "Synced: chain tip {}, fully scanned to {}, scan progress {}/{}",
            s.chain_tip, s.fully_scanned, s.progress.0, s.progress.1
        ),
        None => println!("Synced, but the wallet has no summary yet"),
    }
    Ok(())
}

async fn cmd_tip(profile: &Profile) -> Result<()> {
    let t = wallet::tip(&profile.server).await?;
    println!("{}: chain {:?}, tip {} ({}), server {} {}", t.server, t.chain_name, t.height, t.consensus_branch_id, t.vendor, t.version);
    // Shown, not refused: `tip` is how one finds out what a server is.
    if let Err(e) = wallet::check_chain(profile.network, &t.chain_name) {
        eprintln!("WARNING: {e}");
    }
    Ok(())
}

fn cmd_balance(profile: Profile) -> Result<()> {
    let b = Wallet::open(profile)?.balances()?;
    println!("Chain tip {}, fully scanned to {}", b.chain_tip, b.fully_scanned);
    if !b.synced {
        println!("(not fully synced; balances may be incomplete)");
    }
    let Some(b) = b.account else {
        println!("Total: {}", format_zec(0));
        return Ok(());
    };
    let pool = |label: &str, bal: &wallet::PoolBalance| {
        println!("  {label:<12} {}  (spendable {}, pending {})", format_zec(bal.total), bal.spendable, bal.pending);
    };
    pool("Orchard", &b.orchard);
    pool("Ironwood", &b.ironwood);
    pool("Transparent", &b.transparent);
    println!("Total:     {}", format_zec(b.total));
    println!("Spendable: {}", format_zec(b.spendable));
    if b.transparent.total > 0 {
        println!("Transparent funds are public on the chain: `zecz shield` moves them into the shielded pool.");
    }
    Ok(())
}

fn cmd_history(profile: Profile, limit: u32) -> Result<()> {
    let txs = Wallet::open(profile)?.history(limit)?;
    if txs.is_empty() {
        println!("No transactions yet (run `zecz sync`).");
    }
    for t in &txs {
        println!("{}", t.summary_line());
        for r in &t.recipients {
            println!("    to {} {}", r.address, format_zec(r.value_zat));
        }
        for m in &t.memos {
            println!("    memo: {m}");
        }
    }
    Ok(())
}

fn cmd_address(profile: Profile) -> Result<()> {
    print_addresses(&Wallet::open(profile)?.addresses()?);
    Ok(())
}

#[allow(clippy::too_many_arguments)]
fn cmd_send(profile: Profile, to: &str, amount: &str, zec: bool, memo: Option<&str>, out: &Path, compact: bool, qr: &QrShow) -> Result<()> {
    let mut w = Wallet::open(profile)?;
    let amount_zat = if zec { parse_zec(amount)? } else { amount.parse::<u64>().context("amount must be zatoshis (or pass --zec)")? };
    // QR implies the compact view: half the frames.
    let compact = compact || qr.wanted();
    let p = w.propose_send(&SendRequest { to: to.to_string(), amount_zat, memo: memo.map(str::to_string), compact })?;
    write_proposal(&p, out)?;
    show_qr(&p.signer_view, qr, false)
}

fn cmd_shield(profile: Profile, out: &Path, compact: bool, qr: &QrShow) -> Result<()> {
    let mut w = Wallet::open(profile)?;
    let p = w.propose_shield(compact || qr.wanted())?;
    write_proposal(&p, out)?;
    show_qr(&p.signer_view, qr, false)
}

/// The signer view as an animated ur:leek-pczt (or ur:zcash-pczt): an HTML page
/// if asked, then the terminal loop if asked (or if nothing else was, for
/// `qr-show`).
fn show_qr(view: &[u8], qr: &QrShow, terminal_by_default: bool) -> Result<()> {
    if !qr.wanted() && !terminal_by_default {
        return Ok(());
    }
    let e = qr.qr_type.encoder(view, qr.qr_fragment)?;
    println!(
        "QR signing. ur:{}: {} B in {} fragment(s) of {} B, {} ms a frame.",
        e.ur_type(),
        view.len(),
        e.seq_len(),
        e.fragment_len(),
        qr.qr_interval
    );
    if let Some(path) = &qr.qr_html {
        qr::write_html(&e, qr.qr_interval, path)?;
    }
    if qr.qr || (terminal_by_default && qr.qr_html.is_none()) {
        qr::show_terminal(&e, qr.qr_interval)?;
    }
    Ok(())
}

fn cmd_qr_show(input: &Path, qr: &QrShow, sweep: bool, presets: Option<&str>) -> Result<()> {
    let view = fs::read(input).with_context(|| format!("reading {}", input.display()))?;
    if !view.starts_with(b"PCZT") {
        bail!("{} is not a PCZT", input.display());
    }
    if sweep {
        let list = match presets {
            Some(p) => parse_presets(p)?,
            None => qr::PRESETS.to_vec(),
        };
        println!("QR signing. Sweep of {} preset(s) over {} ({} B).", list.len(), input.display(), view.len());
        qr::sweep(&view, &list)?;
        return Ok(());
    }
    show_qr(&view, qr, true)
}

/// "90/500,150/250" -> [(90, 500), (150, 250)].
fn parse_presets(s: &str) -> Result<Vec<(usize, u64)>> {
    s.split(',')
        .map(|p| {
            let (f, ms) = p.trim().split_once('/').ok_or_else(|| anyhow!("a preset is FRAGMENT/MS, got {p:?}"))?;
            let f: usize = f.trim().parse().context("fragment bytes")?;
            let ms: u64 = ms.trim().parse().context("frame ms")?;
            if !(10..=512).contains(&f) || !(50..=5000).contains(&ms) {
                bail!("preset {p:?} is out of range (10-512 B, 50-5000 ms)");
            }
            Ok((f, ms))
        })
        .collect()
}

fn cmd_qr_scan(out: &Path, from_file: Option<&Path>, camera: &Path, timeout: u64, pczt: Option<&Path>) -> Result<()> {
    let zsig = match from_file {
        Some(f) => qr::zsig_from_parts_file(f)?,
        None => scan_camera(camera, timeout)?,
    };
    let z = match pczt {
        Some(p) => {
            let view = fs::read(p).with_context(|| format!("reading {}", p.display()))?;
            Zsig::parse_for(&zsig, &view)?
        }
        None => Zsig::parse(&zsig)?,
    };
    fs::write(out, &zsig).with_context(|| format!("writing {}", out.display()))?;
    println!("Read {} signature(s) for PCZT sha256 {} -> {}", z.entries.len(), hex::encode(z.pczt_sha256), out.display());
    println!("Next: zecz finish --pczt <the unsigned PCZT> --sigs {}", out.display());
    Ok(())
}

#[cfg(all(feature = "qr-camera", target_os = "linux"))]
fn scan_camera(camera: &Path, timeout: u64) -> Result<Vec<u8>> {
    qr::camera::scan(camera, std::time::Duration::from_secs(timeout))
}

#[cfg(not(all(feature = "qr-camera", target_os = "linux")))]
fn scan_camera(_camera: &Path, _timeout: u64) -> Result<Vec<u8>> {
    bail!(
        "this zecz was built without a camera reader. Rebuild with `cargo build --release -p zecz-cli --features qr-camera` \
         (Linux), or scan the board's QR with another reader and pass the parts with --from-file <parts.txt>"
    )
}

fn write_proposal(p: &zecz::wallet::SendProposal, out: &Path) -> Result<()> {
    fs::write(out, &p.signer_view).with_context(|| format!("writing {}", out.display()))?;

    println!("Proposal (target height {}, {}, expires after block {}):", p.target_height, p.upgrade, p.expiry_height);
    for pay in &p.payments {
        println!(
            "  pay  {} to {} [{}]{}",
            format_zec(pay.amount_zat),
            pay.recipient,
            pay.pool,
            if pay.has_memo { " with memo" } else { "" }
        );
    }
    for c in &p.change {
        println!("  change {} [{}]", format_zec(c.value_zat), c.pool);
    }
    println!("  fee  {}", format_zec(p.fee_zat));
    println!(
        "Unsigned PCZT ({} signer view, {} B) -> {}",
        if p.compact { "compact" } else { "full" },
        p.signer_view.len(),
        out.display()
    );
    println!("  sha256 {}", hex::encode(p.sha256));
    println!("Full PCZT kept for proving -> {}", p.pending_path.display());
    Ok(())
}

/// The device over the chosen link, not yet paired.
fn open_link(link: &Link) -> Result<Device> {
    match link {
        Link::Usb(port) => Device::open(port),
        Link::Ble { addr, scan } => open_ble(addr.as_deref(), *scan),
    }
}

/// Bluetooth: the board at `addr`, or the only one advertising. The link is
/// leek-transport-ble's (the app's), through leek-device's `BlePort`.
#[cfg(feature = "ble")]
fn open_ble(addr: Option<&str>, scan: std::time::Duration) -> Result<Device> {
    let id = match addr {
        Some(a) => a.to_string(),
        None => {
            println!("Scanning {} s for LeekWallet boards over Bluetooth ...", scan.as_secs());
            let found = zecz::ble::scan(scan)?;
            let board = zecz::ble::pick(&found, None)?;
            println!("Found{}", zecz::ble::describe(board));
            board.id.clone()
        }
    };
    println!("Connecting to {id} over Bluetooth ...");
    Device::open_ble(&id, scan)
}

#[cfg(not(feature = "ble"))]
fn open_ble(_addr: Option<&str>, _scan: std::time::Duration) -> Result<Device> {
    bail!("{NO_BLE}")
}

#[cfg(not(feature = "ble"))]
const NO_BLE: &str = "this zecz was built without Bluetooth (--no-default-features). Rebuild with                       `cargo build --release -p zecz-cli`, or use --port for USB";

#[cfg(feature = "ble")]
fn cmd_device_scan(secs: u64) -> Result<()> {
    let link = LinkArgs { ble: true, ble_scan: secs, ..Default::default() }.resolve()?;
    let Link::Ble { scan, .. } = link else { unreachable!() };
    println!("Scanning {} s for LeekWallet boards over Bluetooth ...", scan.as_secs());
    let found = zecz::ble::scan(scan)?;
    if found.is_empty() {
        bail!("no LeekWallet board is advertising over Bluetooth. {}", zecz::ble::BOARD_LINK_HINT);
    }
    println!("{} board(s):", found.len());
    println!("{}", zecz::ble::list(&found));
    println!("Use one with --ble-addr <ADDR> (or just --ble when only one is listed).");
    Ok(())
}

#[cfg(not(feature = "ble"))]
fn cmd_device_scan(_secs: u64) -> Result<()> {
    bail!("{NO_BLE}")
}

fn cmd_device_features(link: &Link) -> Result<()> {
    let mut dev = connect_device(link)?;
    let f = leek_zcash::get_features(&mut dev).map_err(|e| anyhow!("{e}"))?;
    println!("Firmware {} ({}), protocol {}, fwCompat {}",
             f.firmware.as_deref().unwrap_or("?"), f.model.as_deref().unwrap_or("board"), f.protocol,
             f.fw_compat.map_or("none".to_string(), |c| c.to_string()));
    if let Ok(Some(n)) = dev.network() {
        println!("Network on the board: {}", if n == "main" { "Mainnet" } else { "Testnet" });
    }
    println!("Spends from: {}", f.spend_pools.join(", "));
    println!("Largest PCZT {} B, up to {} transparent inputs, address check {}",
             f.max_pczt_bytes, f.max_transparent_inputs, if f.show_address { "yes" } else { "no" });
    Ok(())
}

/// Open the device, pair (the user compares the passkey) and make sure it is
/// unlocked.
fn connect_device(link: &Link) -> Result<Device> {
    let mut dev = open_link(link)?;
    dev.pair(|passkey| {
        println!("Pairing passkey: {passkey}");
        println!("Check that the device shows the same six digits, then press ALLOW on it.");
    })?;
    println!("Paired.");
    dev.ensure_unlocked()?;
    if leek_zcash::get_features(&mut dev).is_ok_and(|f| f.firmware_outdated()) {
        println!("{}", leek_zcash::BOARD_UPDATE_TEXT);
    }
    Ok(dev)
}

/// The .zkv file passphrase: ZECZ_ZKV_PASSPHRASE, or one line of stdin.
fn zkv_passphrase() -> Result<String> {
    if let Ok(p) = std::env::var("ZECZ_ZKV_PASSPHRASE") {
        return Ok(p);
    }
    eprint!("File passphrase: ");
    let mut line = String::new();
    std::io::stdin().read_line(&mut line)?;
    Ok(line.trim_end_matches(['\r', '\n']).to_string())
}

fn cmd_zkv_new(mnemonic: &str, out: &Path, birthday: u32, account: u32, label: &str, iterations: u32) -> Result<()> {
    seed_card::check_mnemonic(mnemonic)?;
    let pass = zkv_passphrase()?;
    let card = NewCard { mnemonic, passphrase: &pass, birthday, account, label, iterations };
    let size = seed_card::write_new(&card, out)?;
    println!("Wrote {} ({} bytes, {} iterations)", out.display(), size, iterations);
    Ok(())
}

fn cmd_zkv_open(profile: &Profile, input: &Path, bip39_pass: &str) -> Result<()> {
    let file = fs::read(input)?;
    let c = seed_card::describe(&file, &zkv_passphrase()?, bip39_pass, profile.network)?;
    println!("{}: {} words, {} iterations", input.display(), c.words, c.iterations);
    println!("Label {:?}, account {}, birthday {}, flags {:#04x}", c.label, c.account, c.birthday, c.flags);
    println!("ZFP {}", c.short_fingerprint);
    println!("UFVK: {}", c.ufvk);
    Ok(())
}

/// `zGetAccount`, with the hint the device's question needs: it shares the
/// viewing key only after a press, once per session.
fn device_account(dev: &mut Device, account: u32, net: &str) -> Result<device::Value> {
    println!("Confirm on the device to share account {account}'s viewing key (it asks once per session).");
    dev.z_get_account(account, net).map_err(|e| {
        let why = if device::is_code(&e, device::ERR_USER_REJECTED) {
            "You declined on the device; the viewing key was not shared."
        } else if device::is_code(&e, device::ERR_USER_TIMEOUT) {
            "Nobody answered on the device; the viewing key was not shared."
        } else {
            return e;
        };
        e.context(why)
    })
}

async fn cmd_device_init(profile: Profile, link: &Link, account: u32, birthday: Option<u32>, name: &str) -> Result<()> {
    let net = profile.net_name();
    let mut dev = connect_device(link)?;
    let a = device_account(&mut dev, account, net)?;
    if device::get_text(&a, "network")? != net {
        bail!("the device answered for a different network");
    }
    let ufvk = device::get_text(&a, "ufvk")?;
    let fp: [u8; 32] = device::get_bytes(&a, "seedFingerprint")?
        .try_into()
        .map_err(|_| anyhow!("seedFingerprint is not 32 bytes"))?;
    let device_ua = device::get_text(&a, "ua")?;
    let device_birthday = device::get_uint(&a, "birthday").ok().map(|b| b as u32);
    let birthday = match (birthday, device_birthday) {
        (Some(b), _) => b,
        (None, Some(b)) => {
            println!("Birthday {b}, from the device");
            b
        }
        (None, None) => bail!("the device does not know this account's birthday; pass --birthday"),
    };
    println!("Device account {account}: {device_ua}");
    println!("Device t-address: {}", device::get_text(&a, "tAddress")?);

    // The device derives its address itself; the UFVK must lead to the same one.
    let derived = wallet::addresses_for_ufvk(profile.network, &ufvk).context("device UFVK")?;
    if derived.unified != device_ua {
        bail!("the device's address does not match its own viewing key; refusing to import");
    }
    let spec = AccountSpec::device(ufvk, fp, account, name);
    let net = profile.net_name();
    cmd_init(profile, &spec, birthday).await?;
    if device_birthday != Some(birthday) {
        let stored = dev.z_set_birthday(account, net, birthday)?;
        println!("Recorded birthday {birthday} on the device{}",
                 if stored { "" } else { " until it locks (passphrase or session seed)" });
    }
    Ok(())
}

fn cmd_device_show_address(profile: &Profile, link: &Link, account: u32) -> Result<()> {
    let mut dev = connect_device(link)?;
    // The address this wallet would hand out, from the device's own UFVK.
    let a = device_account(&mut dev, account, profile.net_name())?;
    let ua = wallet::addresses_for_ufvk(profile.network, &device::get_text(&a, "ufvk")?).context("device UFVK")?.unified;
    println!("This wallet's address:\n  {ua}\nCompare it with the device and answer there.");
    dev.z_show_address(account, profile.net_name(), &ua)?;
    println!("Confirmed on the device.");
    Ok(())
}

fn cmd_sign_device(profile: &Profile, link: &Link, account: u32, input: &Path, out: &Path) -> Result<()> {
    let bytes = fs::read(input).with_context(|| format!("reading {}", input.display()))?;
    let mut dev = connect_device(link)?;
    println!("Uploading {} bytes (sha256 {}) ...", bytes.len(), hex::encode(zsig::sha256(&bytes)));
    println!("Review the transaction on the device; ACCEPT on its last page signs.");
    let (sighash, entries) = dev.z_sign(&bytes, account, profile.net_name(), |done, total| {
        eprint!("\r  {done}/{total} bytes");
        if done == total {
            eprintln!();
        }
    })?;
    let z = Zsig::new(&bytes, entries);
    fs::write(out, z.to_bytes()?)?;
    println!("Device signed {} spend(s); sighash {}", z.entries.len(), hex::encode(sighash));
    for e in &z.entries {
        let what = if e.pool == zsig::Pool::Transparent { "input" } else { "action" };
        println!("  {:?} {what} {}", e.pool, e.index);
    }
    println!("Signatures -> {}", out.display());
    Ok(())
}

fn cmd_sign_soft(profile: &Profile, mnemonic: &str, passphrase: &str, account: u32, input: &Path, out: &Path) -> Result<()> {
    eprintln!("WARNING: sign-soft is a DEV ONLY reference signer. It does not check what it signs.");
    let bytes = fs::read(input).with_context(|| format!("reading {}", input.display()))?;
    let acct = DevAccount::from_mnemonic(&profile.network, mnemonic, passphrase, account)?;
    let z = soft_signer::sign(&bytes, &acct, profile.coin_type())?;
    fs::write(out, z.to_bytes()?)?;
    println!("Signed {} spend(s) of {} (sha256 {})", z.entries.len(), input.display(), hex::encode(z.pczt_sha256));
    for e in &z.entries {
        let what = if e.pool == zsig::Pool::Transparent { "input" } else { "action" };
        println!("  {:?} {what} {}", e.pool, e.index);
    }
    println!("Signatures -> {}", out.display());
    Ok(())
}

async fn cmd_finish(profile: Profile, pczt_path: &Path, sigs_path: &Path, no_broadcast: bool) -> Result<()> {
    let mut w = Wallet::open(profile)?;
    let f = w.finish_files(pczt_path, sigs_path, !no_broadcast, print_progress).await?;
    if no_broadcast {
        println!("Not broadcast (--no-broadcast). Raw tx: {}", f.raw_path.display());
    } else {
        println!("Broadcast OK: txid {}", f.txid);
    }
    Ok(())
}

#[tokio::main]
async fn main() -> Result<()> {
    let cli = Cli::parse();
    let network = match cli.network {
        Net::Test => Network::TestNetwork,
        Net::Main => Network::MainNetwork,
    };
    let profile = Profile::new(network, cli.data_dir, cli.server);

    match cli.cmd {
        Cmd::Init { ufvk, birthday, seed_fingerprint, account_index, name } => {
            let fp: [u8; 32] = hex::decode(&seed_fingerprint)
                .ok()
                .and_then(|b| b.try_into().ok())
                .ok_or_else(|| anyhow!("--seed-fingerprint must be 32 bytes of hex"))?;
            let spec = AccountSpec::device(ufvk, fp, account_index, &name);
            cmd_init(profile, &spec, birthday).await
        }
        Cmd::InitDev { mnemonic, passphrase, account, birthday, name } => {
            eprintln!("WARNING: init-dev is DEV ONLY. It handles a mnemonic on the host; never use it with real funds.");
            let acct = DevAccount::from_mnemonic(&network, &mnemonic, &passphrase, account)?;
            let spec = AccountSpec::from_dev_account(network, &acct, &name)?;
            println!("UFVK: {}", spec.ufvk);
            cmd_init(profile, &spec, birthday).await
        }
        Cmd::ZkvNew { mnemonic, out, birthday, account, label, iterations } => {
            cmd_zkv_new(&mnemonic, &out, birthday, account, &label, iterations)
        }
        Cmd::ZkvOpen { input, passphrase } => cmd_zkv_open(&profile, &input, &passphrase),
        Cmd::Sync { batch } => cmd_sync(profile, batch).await,
        Cmd::Tip => cmd_tip(&profile).await,
        Cmd::Balance => cmd_balance(profile),
        Cmd::Address => cmd_address(profile),
        Cmd::History { limit } => cmd_history(profile, limit),
        Cmd::Send { to, amount, zec, memo, out, compact, qr } => {
            cmd_send(profile, &to, &amount, zec, memo.as_deref(), &out, compact, &qr)
        }
        Cmd::Shield { out, compact, qr } => cmd_shield(profile, &out, compact, &qr),
        Cmd::QrShow { input, qr, sweep, presets } => cmd_qr_show(&input, &qr, sweep, presets.as_deref()),
        Cmd::QrScan { out, from_file, camera, timeout, pczt } => {
            cmd_qr_scan(&out, from_file.as_deref(), &camera, timeout, pczt.as_deref())
        }
        Cmd::DeviceScan { ble_scan } => cmd_device_scan(ble_scan),
        Cmd::DeviceFeatures { link } => cmd_device_features(&link.resolve()?),
        Cmd::DeviceInit { link, account, birthday, name } => {
            cmd_device_init(profile, &link.resolve()?, account, birthday, &name).await
        }
        Cmd::DeviceShowAddress { link, account } => cmd_device_show_address(&profile, &link.resolve()?, account),
        Cmd::SignDevice { link, account, input, out } => cmd_sign_device(&profile, &link.resolve()?, account, &input, &out),
        Cmd::SignSoft { mnemonic, passphrase, account, input, out } => {
            cmd_sign_soft(&profile, &mnemonic, &passphrase, account, &input, &out)
        }
        Cmd::Finish { pczt, sigs, no_broadcast } => cmd_finish(profile, &pczt, &sigs, no_broadcast).await,
    }
}

#[cfg(test)]
mod tests {
    use std::time::Duration;

    use super::*;

    fn parse(args: &[&str]) -> Result<Cli, clap::Error> {
        Cli::try_parse_from(std::iter::once("zecz").chain(args.iter().copied()))
    }

    /// The link of a `device-show-address` with these options.
    fn link(args: &[&str]) -> Result<Link> {
        let mut all = vec!["device-show-address"];
        all.extend_from_slice(args);
        match parse(&all).map_err(|e| anyhow!("{e}"))?.cmd {
            Cmd::DeviceShowAddress { link, .. } => link.resolve(),
            _ => unreachable!(),
        }
    }

    const FOUR: Duration = Duration::from_secs(4);

    #[test]
    fn usb_by_port() {
        assert_eq!(link(&["--port", "/dev/ttyACM0"]).unwrap(), Link::Usb("/dev/ttyACM0".into()));
        assert_eq!(link(&["--link", "usb", "--port", "/dev/pts/7"]).unwrap(), Link::Usb("/dev/pts/7".into()));
    }

    #[test]
    fn no_link_says_how_to_choose() {
        let e = link(&[]).unwrap_err().to_string();
        assert!(e.contains("--port") && e.contains("--ble"), "{e}");
        assert!(link(&["--link", "usb"]).is_err());
    }

    #[test]
    fn ble_three_ways() {
        let any = Link::Ble { addr: None, scan: FOUR };
        assert_eq!(link(&["--ble"]).unwrap(), any);
        assert_eq!(link(&["--link", "ble"]).unwrap(), any);
        let one = Link::Ble { addr: Some("28:84:85:9F:D2:0E".into()), scan: FOUR };
        assert_eq!(link(&["--ble-addr", "28:84:85:9F:D2:0E"]).unwrap(), one);
        assert_eq!(link(&["--ble", "--ble-addr", " 28:84:85:9F:D2:0E "]).unwrap(), one);
        assert_eq!(link(&["--ble", "--ble-scan", "10"]).unwrap(), Link::Ble { addr: None, scan: Duration::from_secs(10) });
    }

    #[test]
    fn mixed_links_are_refused() {
        assert!(link(&["--ble", "--port", "/dev/ttyACM0"]).unwrap_err().to_string().contains("--port is the USB link"));
        assert!(link(&["--link", "usb", "--ble"]).is_err());
        assert!(link(&["--link", "usb", "--ble-addr", "AA:BB"]).is_err());
        assert!(link(&["--ble-addr", " "]).is_err());
        assert!(link(&["--ble", "--ble-scan", "0"]).is_err());
        assert!(link(&["--ble", "--ble-scan", "61"]).is_err());
        assert!(parse(&["device-show-address", "--link", "wifi"]).is_err());
    }

    #[test]
    fn every_board_command_takes_the_link() {
        for cmd in [
            vec!["device-features"],
            vec!["device-init"],
            vec!["device-show-address"],
            vec!["sign-device", "--in", "tx.pczt", "--out", "tx.zsig"],
        ] {
            let mut args = cmd.clone();
            args.extend(["--ble", "--ble-addr", "AA:AA:AA:AA:AA:01"]);
            let cli = parse(&args).unwrap_or_else(|e| panic!("{cmd:?}: {e}"));
            let l = match cli.cmd {
                Cmd::DeviceFeatures { link } | Cmd::DeviceInit { link, .. } | Cmd::DeviceShowAddress { link, .. } | Cmd::SignDevice { link, .. } => link,
                _ => unreachable!(),
            };
            assert_eq!(l.resolve().unwrap(), Link::Ble { addr: Some("AA:AA:AA:AA:AA:01".into()), scan: FOUR });
            let mut usb = cmd.clone();
            usb.extend(["--port", "/dev/ttyACM0"]);
            assert!(parse(&usb).is_ok(), "{cmd:?} over USB");
        }
    }

    #[test]
    fn device_scan_takes_a_window() {
        match parse(&["device-scan", "--ble-scan", "8"]).unwrap().cmd {
            Cmd::DeviceScan { ble_scan } => assert_eq!(ble_scan, 8),
            _ => unreachable!(),
        }
    }

    #[test]
    fn global_options_still_parse_after_the_command() {
        let cli = parse(&["sign-device", "--ble", "--in", "a", "--out", "b", "--network", "main"]).unwrap();
        assert!(matches!(cli.network, Net::Main));
    }
}
