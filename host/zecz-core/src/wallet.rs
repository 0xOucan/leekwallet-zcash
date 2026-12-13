//! The watch-only wallet: one data directory, one network, one account.
//!
//! These are the operations behind `zecz init`, `sync`, `tip`, `balance`,
//! `address`, `send` and `finish`, as typed functions that return data and
//! never print. Long steps report progress through callbacks, so the CLI
//! and the desktop app can each show it their own way.
//!
//! A data directory holds `wallet.sqlite`, a `network` marker that binds it
//! to one network, `pending/` (the full PCZT of each send, named by the
//! SHA-256 of the signer view handed to the device) and `sent/` (each raw
//! transaction `finish` built).

use std::convert::Infallible;
use std::fs;
use std::path::{Path, PathBuf};

use anyhow::{anyhow, bail, Context, Result};
use pczt::roles::signer::Signer;
use pczt::Pczt;
use rand::{rand_core::UnwrapErr, rngs::SysRng};
use zcash_client_backend::data_api::chain::{scan_cached_blocks, BlockCache as _};
use zcash_client_backend::data_api::wallet::{
    create_pczt_from_proposal, extract_and_store_transaction_from_pczt, input_selection::GreedyInputSelector,
    input_selection::SpendPolicy, propose_transfer, redact_pczt_for_signer, ConfirmationsPolicy, SignerView,
};
use zcash_client_backend::data_api::{Account as _, AccountPurpose, WalletRead, WalletWrite, Zip32Derivation};
use zcash_client_backend::fees::{standard::SingleOutputChangeStrategy, DustOutputPolicy, StandardFeeRule};
use zcash_client_backend::proto::service::{BlockId, ChainSpec, Empty, RawTransaction};
use zcash_client_backend::util::SystemClock;
use zcash_client_backend::wallet::OvkPolicy;
use zcash_client_sqlite::{wallet::init::init_wallet_db, AccountUuid, ReceivedNoteId, WalletDb};
use zcash_keys::address::Address;
use zcash_keys::keys::{ReceiverRequirement, UnifiedAddressRequest, UnifiedFullViewingKey};
use zcash_primitives::transaction::builder::BundlePadding;
use zcash_primitives::transaction::Transaction;
use zcash_protocol::consensus::{
    target_time_between, BlockHeight, BranchId, NetworkConstants, NetworkType, NetworkUpgrade, Parameters,
};
use zcash_protocol::memo::{Memo, MemoBytes};
use zcash_protocol::value::Zatoshis;
use zcash_protocol::{PoolType, ShieldedPool};
use zip321::{Payment, TransactionRequest};
use zip32::fingerprint::SeedFingerprint;

use crate::authorize::{apply_zsig, prove_with, ProveEvent};
use crate::fork_window;
use crate::keys::DevAccount;
use crate::lwd::{self, MemBlockCache, ScannedRange};
use crate::zsig::{self, Zsig};

pub use zcash_client_backend::data_api::AccountBirthday;
pub use zcash_protocol::consensus::Network;

type Db = WalletDb<rusqlite::Connection, Network, SystemClock, UnwrapErr<SysRng>>;

/// The default lightwalletd endpoint for a network.
pub fn default_server(network: Network) -> &'static str {
    match network {
        Network::TestNetwork => "https://testnet.zec.rocks:443",
        Network::MainNetwork => "https://zec.rocks:443",
    }
}

/// The short network name used in the `network` marker, on the device and
/// in messages: "test" or "main".
pub fn network_name(network: Network) -> &'static str {
    match network.network_type() {
        NetworkType::Test => "test",
        NetworkType::Main => "main",
        NetworkType::Regtest => "regtest",
    }
}

/// Where a wallet lives and which chain it follows.
#[derive(Clone, Debug)]
pub struct Profile {
    pub network: Network,
    pub data_dir: PathBuf,
    /// lightwalletd gRPC endpoint.
    pub server: String,
}

impl Profile {
    /// A profile; `server` defaults to [`default_server`] for the network.
    pub fn new(network: Network, data_dir: impl Into<PathBuf>, server: Option<String>) -> Self {
        Profile { network, data_dir: data_dir.into(), server: server.unwrap_or_else(|| default_server(network).into()) }
    }

    pub fn net_name(&self) -> &'static str {
        network_name(self.network)
    }

    /// The ZIP 32 coin type (1 on testnet, 133 on mainnet).
    pub fn coin_type(&self) -> u32 {
        self.network.network_type().coin_type()
    }

    pub fn db_path(&self) -> PathBuf {
        self.data_dir.join("wallet.sqlite")
    }

    pub fn pending_dir(&self) -> PathBuf {
        self.data_dir.join("pending")
    }

    pub fn sent_dir(&self) -> PathBuf {
        self.data_dir.join("sent")
    }

    /// Whether the data directory already holds a wallet (for any network).
    pub fn exists(&self) -> bool {
        self.data_dir.join("network").exists()
    }
}

/// Where a spending key lives: the ZIP 32 seed fingerprint and account
/// index the device uses to find its key for a spend.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct KeyOrigin {
    /// ZIP 32 seed fingerprint of the device seed.
    pub seed_fingerprint: [u8; 32],
    /// ZIP 32 account index.
    pub account_index: u32,
}

impl KeyOrigin {
    /// The short seed fingerprint the device shows ("ZFP").
    pub fn short_fingerprint(&self) -> String {
        short_fingerprint(&self.seed_fingerprint)
    }
}

/// The account to import: a UFVK and, for a device account, where its
/// spending key lives.
#[derive(Clone, Debug)]
pub struct AccountSpec {
    /// Unified full viewing key (Orchard + P2PKH, no Sapling).
    pub ufvk: String,
    /// The device key behind the UFVK. None imports a view-only account:
    /// it syncs and shows balances, but its PCZTs carry no ZIP 32
    /// derivation, so no device can sign them.
    pub origin: Option<KeyOrigin>,
    /// Account name in the wallet database.
    pub name: String,
}

impl AccountSpec {
    /// A device account: the UFVK it exported and its ZIP 32 origin.
    pub fn device(ufvk: String, seed_fingerprint: [u8; 32], account_index: u32, name: &str) -> Self {
        AccountSpec { ufvk, origin: Some(KeyOrigin { seed_fingerprint, account_index }), name: name.to_string() }
    }

    /// A view-only account from a bare UFVK.
    pub fn view_only(ufvk: String, name: &str) -> Self {
        AccountSpec { ufvk, origin: None, name: name.to_string() }
    }

    /// DEV ONLY: the spec for an account derived on the host from a
    /// mnemonic (as `zecz init-dev` does).
    pub fn from_dev_account(network: Network, acct: &DevAccount, name: &str) -> Result<Self> {
        Ok(AccountSpec::device(acct.ufvk.encode(&network)?, acct.seed_fingerprint.to_bytes(), u32::from(acct.account), name))
    }
}

/// The addresses of an account at its default diversifier index.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Addresses {
    /// Unified address with Orchard and P2PKH receivers (the device's).
    pub unified: String,
    /// The diversifier index of `unified`.
    pub diversifier_index: u128,
    /// The P2PKH receiver of `unified`, encoded on its own.
    pub transparent: Option<String>,
    /// Unified address with only an Orchard receiver.
    pub orchard_only: String,
}

/// A diversified address from [`Wallet::next_address`].
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct DiversifiedAddress {
    pub unified: String,
    pub diversifier_index: u128,
    /// Its P2PKH receiver, encoded on its own; None for an Orchard-only one.
    pub transparent: Option<String>,
}

/// What a transaction did to the account.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum TxKind {
    /// Value came in from elsewhere.
    Received,
    /// Value left the account to others.
    Sent,
    /// The account paid itself (e.g. to its own t-address): no one else
    /// was paid, and the balance only lost the fee. `amount_zat` is that
    /// loss, which is `-delta_zat`.
    SentToSelf,
    /// The account's transparent coins moved into its shielded pool.
    Shielded,
    /// The account's shielded funds moved between its own pools.
    Internal,
}

/// A value the account paid to an address that is not its own.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Recipient {
    pub address: String,
    pub value_zat: u64,
}

/// One transaction in [`Wallet::history`].
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct TxRecord {
    /// Hex, in the byte order block explorers show.
    pub txid: String,
    /// None while unmined.
    pub mined_height: Option<u32>,
    /// Unix seconds of its block, when the wallet stored the block.
    pub block_time: Option<i64>,
    pub expiry_height: Option<u32>,
    /// Never mined and past its expiry height: it never will be.
    pub expired_unmined: bool,
    pub kind: TxKind,
    /// The change in the account's balance; negative when value left.
    pub delta_zat: i64,
    /// What moved: received, paid to others, shielded, or crossed pools;
    /// for a send to itself, the fee it cost.
    pub amount_zat: u64,
    /// Known when the wallet knows every input's value (always for a fully
    /// shielded transaction). Paid by the sender, which for a received
    /// transaction is someone else.
    pub fee_zat: Option<u64>,
    /// The text memos the wallet could read, change excluded.
    pub memos: Vec<String>,
    /// Who the account paid, for a send.
    pub recipients: Vec<Recipient>,
}

/// What [`Wallet::init`] did.
#[derive(Clone, Debug)]
pub enum InitOutcome {
    /// The same UFVK was already imported; nothing changed.
    AlreadyImported { addresses: Addresses },
    Imported(ImportedAccount),
}

#[derive(Clone, Debug)]
pub struct ImportedAccount {
    pub name: String,
    /// The account's UUID in the wallet database.
    pub uuid: String,
    pub birthday: u32,
    /// The device key behind it; None for a view-only account.
    pub origin: Option<KeyOrigin>,
    pub addresses: Addresses,
}

/// Progress of [`Wallet::init`].
#[derive(Clone, Debug, PartialEq, Eq)]
pub enum InitEvent {
    /// About to ask lightwalletd for the tree state at `height`.
    FetchingTreeState { height: u32, server: String },
}

/// Progress of [`Wallet::sync`].
#[derive(Clone, Debug, PartialEq, Eq)]
pub enum SyncEvent {
    /// Connected; the server's chain tip.
    Started { server: String, tip: u64 },
    /// A range of blocks has been scanned.
    Scanned(ScannedRange),
    /// After the scan, full transactions were fetched (see
    /// [`Wallet::fetch_transaction_data`]).
    Transactions(TxDataSummary),
}

/// What [`Wallet::fetch_transaction_data`] did.
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct TxDataSummary {
    /// Full transactions stored (new or again).
    pub stored: usize,
    /// Transactions whose chain status was recorded.
    pub statuses: usize,
    /// Wallet coins the chain no longer lists as unspent, whose
    /// t-addresses were searched for the spend.
    pub vanished_coins: usize,
    /// Requests that failed; they are asked again on the next sync.
    pub failed: usize,
}

/// Where the wallet stands after a sync.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct SyncStatus {
    pub chain_tip: u32,
    pub fully_scanned: u32,
    /// Scan progress as numerator / denominator.
    pub progress: (u64, u64),
}

/// The lightwalletd server's view of the chain.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct TipInfo {
    pub server: String,
    pub chain_name: String,
    pub height: u64,
    pub consensus_branch_id: String,
    pub vendor: String,
    pub version: String,
}

/// One pool's balance, in zatoshis.
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct PoolBalance {
    pub total: u64,
    pub spendable: u64,
    /// Change pending confirmation plus value pending spendability.
    pub pending: u64,
}

/// The account's balances, in zatoshis.
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct AccountBalances {
    pub orchard: PoolBalance,
    pub ironwood: PoolBalance,
    pub transparent: PoolBalance,
    pub total: u64,
    pub spendable: u64,
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct Balances {
    pub chain_tip: u32,
    pub fully_scanned: u32,
    pub synced: bool,
    /// None when the account has no balance entry yet.
    pub account: Option<AccountBalances>,
}

/// A payment to make.
#[derive(Clone, Debug)]
pub struct SendRequest {
    /// Recipient: unified, Orchard-only unified, or transparent address.
    pub to: String,
    pub amount_zat: u64,
    /// Memo text (shielded recipients only).
    pub memo: Option<String>,
    /// Hand the device the compact signer view (v2 PCZT) instead of the
    /// full one.
    pub compact: bool,
}

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct PaymentSummary {
    pub recipient: String,
    pub amount_zat: u64,
    /// The pool the payment goes to, e.g. "Orchard".
    pub pool: String,
    pub has_memo: bool,
}

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct ChangeSummary {
    pub value_zat: u64,
    pub pool: String,
}

/// A built, unsigned send.
#[derive(Clone, Debug)]
pub struct SendProposal {
    pub target_height: u32,
    /// The network upgrade whose rules the transaction commits to ("NU7").
    pub upgrade: String,
    /// The last height it can be mined at (upstream's default for its branch).
    pub expiry_height: u32,
    /// Target time from `target_height` to `expiry_height`, in seconds.
    pub expires_in_secs: u64,
    pub payments: Vec<PaymentSummary>,
    pub change: Vec<ChangeSummary>,
    pub fee_zat: u64,
    /// The PCZT to hand the signer (device or soft signer).
    pub signer_view: Vec<u8>,
    /// Whether `signer_view` is the compact view.
    pub compact: bool,
    /// SHA-256 of `signer_view`; the full PCZT is kept under this name.
    pub sha256: [u8; 32],
    /// Where the full PCZT was stored for proving.
    pub pending_path: PathBuf,
}

/// Progress of [`Wallet::finish`].
#[derive(Clone, Debug, PartialEq, Eq)]
pub enum FinishEvent {
    /// The signatures were applied; each verified against its rk.
    SignaturesApplied { count: usize },
    Proving(ProveEvent),
    /// The transaction was extracted and stored in the wallet and in
    /// `raw_path`.
    Stored { txid: String, size: usize, raw_path: PathBuf },
}

/// A finished transaction.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Finished {
    pub txid: String,
    pub signatures: usize,
    /// The raw transaction, also written to `raw_path`.
    pub raw: Vec<u8>,
    pub raw_path: PathBuf,
    /// Whether lightwalletd accepted it.
    pub broadcast: bool,
}

/// The device's short seed fingerprint: the first four bytes, upper-case hex.
pub fn short_fingerprint(fp: &[u8; 32]) -> String {
    hex::encode_upper(&fp[..4])
}

/// Formats zatoshis as "1.23456789 ZEC (123456789 zat)".
pub fn format_zec(zat: u64) -> String {
    format!("{}.{:08} ZEC ({} zat)", zat / 100_000_000, zat % 100_000_000, zat)
}

impl TxKind {
    /// How a history line names it.
    pub fn label(self) -> &'static str {
        match self {
            TxKind::Received => "Received",
            TxKind::Sent => "Sent",
            TxKind::SentToSelf => "Sent to yourself",
            TxKind::Shielded => "Shielded",
            TxKind::Internal => "Moved between pools",
        }
    }
}

impl TxRecord {
    /// One line of `zecz history`: kind, signed amount, fee, where in the
    /// chain, txid. A send to yourself shows the balance change (minus the
    /// fee) and no separate fee: the fee is all it cost.
    pub fn summary_line(&self) -> String {
        let sign = match self.kind {
            TxKind::Received => "+",
            TxKind::Sent | TxKind::SentToSelf => "-",
            TxKind::Shielded | TxKind::Internal => "",
        };
        let mut line = format!("{:<20} {sign}{}", self.kind.label(), format_zec(self.amount_zat));
        if let (Some(fee), TxKind::Sent | TxKind::Shielded | TxKind::Internal) = (self.fee_zat, self.kind) {
            line.push_str(&format!("  fee {}", format_zec(fee)));
        }
        match (self.mined_height, self.expired_unmined) {
            (Some(h), _) => line.push_str(&format!("  block {h}")),
            (None, true) => line.push_str("  expired unmined"),
            (None, false) => line.push_str("  unmined"),
        }
        line.push_str(&format!("  {}", self.txid));
        line
    }
}

/// Parses a ZEC amount with up to 8 decimals into zatoshis.
pub fn parse_zec(s: &str) -> Result<u64> {
    let (int, frac) = s.split_once('.').unwrap_or((s, ""));
    if frac.len() > 8 || int.is_empty() && frac.is_empty() {
        bail!("bad ZEC amount {s:?} (at most 8 decimals)");
    }
    let int: u64 = if int.is_empty() { 0 } else { int.parse().context("bad ZEC amount")? };
    let frac: u64 = if frac.is_empty() { 0 } else { format!("{frac:0<8}").parse().context("bad ZEC amount")? };
    int.checked_mul(100_000_000).and_then(|v| v.checked_add(frac)).ok_or_else(|| anyhow!("amount overflows"))
}

/// Checks that `addr` is an address this wallet can pay on `network`
/// (unified, Orchard-only unified or transparent; not Sapling), and names
/// its kind: "unified" or "transparent".
pub fn check_address(network: Network, addr: &str) -> Result<&'static str> {
    match Address::decode(&network, addr.trim()) {
        Some(Address::Unified(_)) => Ok("unified"),
        Some(Address::Transparent(_)) => Ok("transparent"),
        Some(Address::Sapling(_)) => bail!("Sapling addresses are not supported"),
        Some(_) => bail!("this kind of address is not supported"),
        None => bail!("{} is not a valid {} address", addr.trim(), network_name(network)),
    }
}

/// A memo's text, if it is a non-empty text memo.
fn memo_text(bytes: &[u8]) -> Option<String> {
    match Memo::from_bytes(bytes).ok()? {
        Memo::Text(t) if !t.trim().is_empty() => Some(t.to_string()),
        _ => None,
    }
}

fn ua_request() -> UnifiedAddressRequest {
    // Orchard + P2PKH, the receivers the device can verify.
    UnifiedAddressRequest::custom(ReceiverRequirement::Require, ReceiverRequirement::Omit, ReceiverRequirement::Require)
        .expect("valid request")
}

/// Decodes a UFVK for `network` and checks it has the device account's
/// shape: Orchard, no Sapling.
pub fn parse_ufvk(network: Network, ufvk: &str) -> Result<UnifiedFullViewingKey> {
    let ufvk = UnifiedFullViewingKey::decode(&network, ufvk).map_err(|e| anyhow!("bad UFVK for this network: {e}"))?;
    if ufvk.sapling().is_some() {
        bail!("UFVK has a Sapling item; the LeekWallet account is Orchard + P2PKH only");
    }
    if ufvk.orchard().is_none() {
        bail!("UFVK has no Orchard item");
    }
    Ok(ufvk)
}

fn addresses_of(network: Network, ufvk: &UnifiedFullViewingKey) -> Result<Addresses> {
    let (ua, idx) = ufvk.default_address(ua_request()).map_err(|e| anyhow!("address derivation: {e:?}"))?;
    let (ua_o, _) = ufvk.default_address(UnifiedAddressRequest::ORCHARD).map_err(|e| anyhow!("{e:?}"))?;
    Ok(Addresses {
        unified: ua.encode(&network),
        diversifier_index: u128::from(idx),
        transparent: ua.transparent().and_then(|t| t.legacy()).map(|t| Address::Transparent(*t).encode(&network)),
        orchard_only: ua_o.encode(&network),
    })
}

/// The default addresses of a UFVK given as a string, without a wallet;
/// e.g. to check the address a device reports against its own UFVK.
pub fn addresses_for_ufvk(network: Network, ufvk: &str) -> Result<Addresses> {
    let ufvk = UnifiedFullViewingKey::decode(&network, ufvk).map_err(|e| anyhow!("bad UFVK for this network: {e}"))?;
    addresses_of(network, &ufvk)
}

/// The lightwalletd server's chain tip and identity.
pub async fn tip(server: &str) -> Result<TipInfo> {
    let mut client = lwd::connect(server).await?;
    let info = client.get_lightd_info(Empty {}).await.context("GetLightdInfo")?.into_inner();
    let tip = client.get_latest_block(ChainSpec {}).await.context("GetLatestBlock")?.into_inner();
    Ok(TipInfo {
        server: server.to_string(),
        chain_name: info.chain_name,
        height: tip.height,
        consensus_branch_id: info.consensus_branch_id,
        vendor: info.vendor,
        version: info.version,
    })
}

/// Checks that a lightwalletd serving `chain_name` (from GetLightdInfo:
/// "main", "test" or "regtest") follows `network`. A wallet synced from
/// another chain would store that chain's blocks and tree states as its
/// own, and a transaction broadcast there is lost.
pub fn check_chain(network: Network, chain_name: &str) -> Result<()> {
    let want = network_name(network);
    if chain_name != want {
        bail!(
            "the lightwalletd server follows the {chain_name:?} chain, but this wallet is on {want:?}; use a {} server",
            if want == "main" { "mainnet" } else { "testnet" }
        );
    }
    Ok(())
}

/// Connects to lightwalletd and checks that it serves `network`'s chain.
async fn connect_for(network: Network, server: &str) -> Result<lwd::Client> {
    let mut client = lwd::connect(server).await?;
    let info = client.get_lightd_info(Empty {}).await.context("GetLightdInfo")?.into_inner();
    check_chain(network, &info.chain_name).with_context(|| format!("server {server}"))?;
    Ok(client)
}

/// Sends a raw transaction through lightwalletd. Prefer [`broadcast_on`],
/// which first checks the server's chain.
pub async fn broadcast(server: &str, raw: &[u8]) -> Result<()> {
    send_raw(lwd::connect(server).await?, raw).await
}

/// Sends a raw transaction through lightwalletd, after checking that the
/// server follows `network` and that the transaction can still be mined
/// ([`check_broadcastable`]).
pub async fn broadcast_on(network: Network, server: &str, raw: &[u8]) -> Result<()> {
    let mut client = connect_for(network, server).await?;
    let tip = client.get_latest_block(ChainSpec {}).await.context("GetLatestBlock")?.into_inner().height;
    // Bytes that do not parse are the server's to refuse.
    if let Ok(tx) = Transaction::read(raw, BranchId::for_height(&network, BlockHeight::from_u32(tip as u32 + 1))) {
        check_broadcastable(network, tx.consensus_branch_id(), u32::from(tx.expiry_height()), tip as u32)?;
    }
    send_raw(client, raw).await
}

/// A network upgrade's name, as the board shows it.
pub fn upgrade_name(branch: BranchId) -> String {
    match branch {
        BranchId::Nu6_3 => "NU6.3".into(),
        BranchId::Nu7 => "NU7".into(),
        BranchId::Nu8 => "NU8".into(),
        other => format!("{other:?}"),
    }
}

/// Why a signed transaction cannot go out. Nothing was sent, and sending the
/// same bytes again cannot help.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum BroadcastRefused {
    /// The transaction commits to an older upgrade's branch than the next
    /// block's, as one signed before an activation does after it. It is built
    /// and signed again.
    OldBranch { signed: BranchId, chain: BranchId, tip: u32, expiry_height: u32 },
    /// The transaction commits to a newer branch than the server's next block:
    /// the server is behind, or has not upgraded.
    ServerBehind { signed: BranchId, chain: BranchId, tip: u32 },
    /// Past its expiry height. It is built and signed again.
    Expired { tip: u32, expiry_height: u32 },
}

impl std::fmt::Display for BroadcastRefused {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        match *self {
            BroadcastRefused::OldBranch { signed, chain, tip, expiry_height } => write!(
                f,
                "This transaction was signed for {}, but the network moved to {} (block {tip}), so no node will accept it. \
                 It was not sent and no funds are lost. Anything it spends is free again after block {expiry_height}. \
                 Build the send again and sign it on the board.",
                upgrade_name(signed),
                upgrade_name(chain),
            ),
            BroadcastRefused::ServerBehind { signed, chain, tip } => write!(
                f,
                "This transaction was signed for {}, but the server's chain is at block {tip}, still under {}. \
                 It was not sent. Wait for the server to catch up, or choose another server.",
                upgrade_name(signed),
                upgrade_name(chain),
            ),
            BroadcastRefused::Expired { tip, expiry_height } => write!(
                f,
                "This transaction expired after block {expiry_height} (the chain is at {tip}). It was not sent and no funds \
                 are lost. Build the send again and sign it on the board."
            ),
        }
    }
}

impl std::error::Error for BroadcastRefused {}

/// Whether a transaction with this branch and expiry height can be mined in
/// the block after `tip`. v5 and later transactions commit to their branch, so
/// one signed before an upgrade never survives its activation, and sending the
/// same bytes again cannot help.
pub fn check_broadcastable(network: Network, branch: BranchId, expiry_height: u32, tip: u32) -> Result<(), BroadcastRefused> {
    let next = BlockHeight::from_u32(tip + 1);
    let chain = BranchId::for_height(&network, next);
    if branch != chain {
        let newer = branch.height_bounds(&network).is_none_or(|(start, _)| start > next);
        return Err(if newer {
            BroadcastRefused::ServerBehind { signed: branch, chain, tip }
        } else {
            BroadcastRefused::OldBranch { signed: branch, chain, tip, expiry_height }
        });
    }
    // Zero means it never expires.
    if expiry_height != 0 && tip + 1 > expiry_height {
        return Err(BroadcastRefused::Expired { tip, expiry_height });
    }
    Ok(())
}

/// [`check_broadcastable`] for an unsigned or signed PCZT.
pub fn check_pczt_broadcastable(network: Network, pczt: &Pczt, tip: u32) -> Result<()> {
    let g = pczt.global();
    let branch = BranchId::try_from(*g.consensus_branch_id()).map_err(|_| anyhow!("the PCZT names an unknown consensus branch"))?;
    Ok(check_broadcastable(network, branch, *g.expiry_height(), tip)?)
}

async fn send_raw(mut client: lwd::Client, raw: &[u8]) -> Result<()> {
    let resp = client
        .send_transaction(RawTransaction { data: raw.to_vec(), height: 0 })
        .await
        .context("SendTransaction")?
        .into_inner();
    if resp.error_code != 0 {
        bail!("lightwalletd rejected the transaction: code {} {}", resp.error_code, resp.error_message);
    }
    Ok(())
}

/// Scans [`fork_window::BRIDGE`] in one range, with the tree state before it.
async fn scan_bridge(client: &mut lwd::Client, network: Network, cache: &MemBlockCache<'_>, db: &mut Db) -> Result<()> {
    let (range, before) = fork_window::requests();
    let mut stream = client.get_block_range(range).await?.into_inner();
    let mut blocks = Vec::with_capacity(fork_window::BRIDGE.len());
    while let Some(b) = stream.message().await? {
        blocks.push(b);
    }
    let n = blocks.len();
    if n != fork_window::BRIDGE.len() {
        bail!("the server sent {n} of {} blocks", fork_window::BRIDGE.len());
    }
    let from = client.get_tree_state(before).await?.into_inner().to_chain_state().context("tree state")?;
    cache.insert(blocks).await.map_err(|e| anyhow!("{e}"))?;
    let start = BlockHeight::from_u32(fork_window::BRIDGE.start);
    scan_cached_blocks(&network, cache, db, start, &from, n).map_err(|e| anyhow!("{e}"))?;
    Ok(())
}

/// The server's chain tip height.
async fn server_tip(network: Network, server: &str) -> Result<u32> {
    let mut client = connect_for(network, server).await?;
    Ok(client.get_latest_block(ChainSpec {}).await.context("GetLatestBlock")?.into_inner().height as u32)
}

/// An open wallet.
pub struct Wallet {
    profile: Profile,
    db: Db,
}

impl Wallet {
    /// Opens the wallet in `profile.data_dir`, which must exist and belong
    /// to `profile.network`.
    pub fn open(profile: Profile) -> Result<Self> {
        let db = open_db(&profile, false)?;
        Ok(Wallet { profile, db })
    }

    /// Opens the wallet, creating the data directory and database if needed.
    pub fn create(profile: Profile) -> Result<Self> {
        let db = open_db(&profile, true)?;
        Ok(Wallet { profile, db })
    }

    pub fn profile(&self) -> &Profile {
        &self.profile
    }

    /// Whether the wallet tracks an account yet.
    pub fn has_account(&self) -> Result<bool> {
        Ok(!self.db.get_account_ids()?.is_empty())
    }

    /// Creates the wallet in `profile` and imports `spec` as a watch-only
    /// account born at `birthday`, fetching the tree state before it from
    /// lightwalletd. Importing the same UFVK again is a no-op.
    pub async fn init(
        profile: Profile,
        spec: &AccountSpec,
        birthday: u32,
        mut on_event: impl FnMut(InitEvent),
    ) -> Result<(Self, InitOutcome)> {
        let ufvk = parse_ufvk(profile.network, &spec.ufvk)?;
        let mut w = Wallet::create(profile)?;
        if let Some(outcome) = w.already_imported(&ufvk)? {
            return Ok((w, outcome));
        }
        let height = birthday.saturating_sub(1);
        on_event(InitEvent::FetchingTreeState { height, server: w.profile.server.clone() });
        let mut client = connect_for(w.profile.network, &w.profile.server).await?;
        let ts = client
            .get_tree_state(BlockId { height: u64::from(height), hash: vec![] })
            .await
            .context("GetTreeState")?
            .into_inner();
        let birthday = AccountBirthday::from_treestate(ts, None).map_err(|e| anyhow!("bad tree state: {e:?}"))?;
        let outcome = w.import(&ufvk, spec, &birthday)?;
        Ok((w, outcome))
    }

    /// [`Wallet::init`] with a birthday already in hand (no network).
    pub fn init_with_birthday(profile: Profile, spec: &AccountSpec, birthday: &AccountBirthday) -> Result<(Self, InitOutcome)> {
        let ufvk = parse_ufvk(profile.network, &spec.ufvk)?;
        let mut w = Wallet::create(profile)?;
        if let Some(outcome) = w.already_imported(&ufvk)? {
            return Ok((w, outcome));
        }
        let outcome = w.import(&ufvk, spec, birthday)?;
        Ok((w, outcome))
    }

    fn already_imported(&self, ufvk: &UnifiedFullViewingKey) -> Result<Option<InitOutcome>> {
        if self.db.get_account_ids()?.is_empty() {
            return Ok(None);
        }
        let (_, existing) = self.the_account()?;
        let net = &self.profile.network;
        if existing.encode(net)? == ufvk.encode(net)? {
            return Ok(Some(InitOutcome::AlreadyImported { addresses: addresses_of(*net, &existing)? }));
        }
        bail!("{} already tracks a different account", self.profile.data_dir.display());
    }

    fn import(&mut self, ufvk: &UnifiedFullViewingKey, spec: &AccountSpec, birthday: &AccountBirthday) -> Result<InitOutcome> {
        let purpose = match spec.origin {
            Some(o) => {
                let account_index = zip32::AccountId::try_from(o.account_index).map_err(|_| anyhow!("bad account index"))?;
                let fp = SeedFingerprint::from_bytes(o.seed_fingerprint);
                // Recording the ZIP 32 derivation makes create_pczt_from_proposal
                // put zip32_derivation on our spends; the device uses it to find
                // its key.
                AccountPurpose::Spending { derivation: Some(Zip32Derivation::new(fp, account_index)) }
            }
            None => AccountPurpose::ViewOnly,
        };
        let acct = self.db.import_account_ufvk(&spec.name, ufvk, birthday, purpose, Some("leekwallet"))?;
        Ok(InitOutcome::Imported(ImportedAccount {
            name: spec.name.clone(),
            uuid: acct.id().expose_uuid().to_string(),
            birthday: u32::from(birthday.height()),
            origin: spec.origin,
            addresses: addresses_of(self.profile.network, ufvk)?,
        }))
    }

    /// The one account this companion tracks.
    fn the_account(&self) -> Result<(AccountUuid, UnifiedFullViewingKey)> {
        let ids = self.db.get_account_ids()?;
        let id = match ids.as_slice() {
            [id] => *id,
            [] => bail!("the wallet has no account; run `zecz init`"),
            _ => bail!("the wallet has {} accounts; zecz expects exactly one", ids.len()),
        };
        let acct = self.db.get_account(id)?.ok_or_else(|| anyhow!("account vanished"))?;
        let ufvk = acct.ufvk().cloned().ok_or_else(|| anyhow!("account has no UFVK"))?;
        Ok((id, ufvk))
    }

    /// The account's UFVK, encoded.
    pub fn ufvk(&self) -> Result<String> {
        Ok(self.the_account()?.1.encode(&self.profile.network)?)
    }

    /// The account's birthday height: where scanning starts.
    pub fn birthday(&self) -> Result<u32> {
        let (id, _) = self.the_account()?;
        Ok(u32::from(self.db.get_account_birthday(id)?))
    }

    /// Where the account's spending key lives: the ZIP 32 origin a device
    /// account was imported with. None for a view-only account.
    pub fn key_origin(&self) -> Result<Option<KeyOrigin>> {
        let (id, _) = self.the_account()?;
        let acct = self.db.get_account(id)?.ok_or_else(|| anyhow!("account vanished"))?;
        Ok(acct.source().key_derivation().map(|d| KeyOrigin {
            seed_fingerprint: d.seed_fingerprint().to_bytes(),
            account_index: u32::from(d.account_index()),
        }))
    }

    /// The account's default addresses.
    pub fn addresses(&self) -> Result<Addresses> {
        let (_, ufvk) = self.the_account()?;
        addresses_of(self.profile.network, &ufvk)
    }

    /// Generates and records a fresh diversified address, so a payer sees
    /// a different address from the last one. Orchard and P2PKH, as the
    /// default address, while the transparent gap limit allows (the wallet
    /// watches the gap addresses' coins as it syncs); then Orchard only
    /// rather than an address whose transparent coins it could miss. The
    /// device verifies either shape (zShowAddress accepts any index).
    pub fn next_address(&mut self) -> Result<DiversifiedAddress> {
        use zcash_client_sqlite::error::SqliteClientError;
        let (id, _) = self.the_account()?;
        let net = self.profile.network;
        // The first un-exposed index in the gap may be the default one,
        // which the user has already seen: take the next.
        for _ in 0..2 {
            let (ua, j) = match self.db.get_next_available_address(id, ua_request()) {
                Ok(Some(a)) => a,
                Ok(None) => bail!("account vanished"),
                Err(SqliteClientError::ReachedGapLimit(..)) => self
                    .db
                    .get_next_available_address(id, UnifiedAddressRequest::ORCHARD)
                    .map_err(|e| anyhow!("address generation: {e}"))?
                    .ok_or_else(|| anyhow!("account vanished"))?,
                Err(e) => bail!("address generation: {e}"),
            };
            if u128::from(j) == 0 {
                continue;
            }
            return Ok(DiversifiedAddress {
                unified: ua.encode(&net),
                diversifier_index: u128::from(j),
                transparent: ua.transparent().and_then(|t| t.legacy()).map(|t| Address::Transparent(*t).encode(&net)),
            });
        }
        bail!("the wallet keeps handing out its default address")
    }

    /// Generates and records a fresh Orchard-only unified address: for a
    /// counterparty that should neither see a transparent receiver nor link
    /// this payment to others (a swap service's refund or payout address).
    /// It uses no transparent gap address, so it never runs out.
    pub fn next_shielded_address(&mut self) -> Result<DiversifiedAddress> {
        let (id, _) = self.the_account()?;
        let net = self.profile.network;
        for _ in 0..2 {
            let (ua, j) = self
                .db
                .get_next_available_address(id, UnifiedAddressRequest::ORCHARD)
                .map_err(|e| anyhow!("address generation: {e}"))?
                .ok_or_else(|| anyhow!("account vanished"))?;
            if u128::from(j) == 0 {
                continue;
            }
            return Ok(DiversifiedAddress { unified: ua.encode(&net), diversifier_index: u128::from(j), transparent: None });
        }
        bail!("the wallet keeps handing out its default address")
    }

    /// The account's transactions, newest first (unmined ones on top), at
    /// most `limit`: from zcash_client_sqlite's `v_transactions` and
    /// `v_tx_outputs` views.
    pub fn history(&self, limit: u32) -> Result<Vec<TxRecord>> {
        use rusqlite::{named_params, Connection, OpenFlags};
        let (id, _) = self.the_account()?;
        let conn = Connection::open_with_flags(self.profile.db_path(), OpenFlags::SQLITE_OPEN_READ_ONLY)
            .context("opening the wallet database")?;
        let mut txs = conn.prepare(
            "SELECT t.txid, t.mined_height, t.block_time, t.expiry_height, t.expired_unmined,
                    t.account_balance_delta, t.fee_paid, t.is_shielding, t.total_received,
                    t.pool_crossing_value
             FROM v_transactions t
             WHERE t.account_uuid = :uuid
             ORDER BY t.mined_height IS NOT NULL, t.mined_height DESC, t.tx_index DESC
             LIMIT :limit",
        )?;
        let mut outs = conn.prepare(
            "SELECT o.value, o.is_change, o.memo, o.to_address, o.to_account_uuid IS NULL
             FROM v_tx_outputs o
             WHERE o.txid = :txid
             ORDER BY o.output_pool, o.output_index",
        )?;
        let rows = txs.query_map(named_params![":uuid": id.expose_uuid().as_bytes(), ":limit": limit], |r| {
            Ok((
                r.get::<_, Vec<u8>>(0)?,
                r.get::<_, Option<u32>>(1)?,
                r.get::<_, Option<i64>>(2)?,
                r.get::<_, Option<u32>>(3)?,
                r.get::<_, Option<bool>>(4)?,
                r.get::<_, i64>(5)?,
                r.get::<_, Option<i64>>(6)?,
                r.get::<_, bool>(7)?,
                r.get::<_, i64>(8)?,
                r.get::<_, Option<i64>>(9)?,
            ))
        })?;
        let mut history = Vec::new();
        for row in rows {
            let (txid, mined, time, expiry, expired, delta, fee, shielding, received, crossing) = row?;
            let mut memos: Vec<String> = Vec::new();
            let mut recipients = Vec::new();
            let mut paid_out = 0u64;
            let out_rows = outs.query_map(named_params![":txid": txid], |r| {
                Ok((
                    r.get::<_, i64>(0)?,
                    r.get::<_, bool>(1)?,
                    r.get::<_, Option<Vec<u8>>>(2)?,
                    r.get::<_, Option<String>>(3)?,
                    r.get::<_, bool>(4)?,
                ))
            })?;
            for o in out_rows {
                let (value, is_change, memo, to, external) = o?;
                if external {
                    paid_out += value.max(0) as u64;
                    if let Some(to) = to {
                        recipients.push(Recipient { address: to, value_zat: value.max(0) as u64 });
                    }
                }
                // Change carries no memo worth showing; a payment's memo is
                // shown once even when both of its rows are the wallet's.
                if let Some(text) = memo.as_deref().filter(|_| !is_change).and_then(memo_text) {
                    if !memos.contains(&text) {
                        memos.push(text);
                    }
                }
            }
            let fee_zat = fee.map(|f| f.max(0) as u64);
            let (kind, amount_zat) = if shielding {
                (TxKind::Shielded, received.max(0) as u64)
            } else if let Some(c) = crossing {
                (TxKind::Internal, c.max(0) as u64)
            } else if delta < 0 {
                let amount = if paid_out > 0 { paid_out } else { (delta.unsigned_abs()).saturating_sub(fee_zat.unwrap_or(0)) };
                if amount == 0 {
                    // Nothing went to anyone else: every output was the
                    // account's own, and what it lost was the fee. Showing
                    // "sent 0" next to that fee reads as a bug.
                    (TxKind::SentToSelf, delta.unsigned_abs())
                } else {
                    (TxKind::Sent, amount)
                }
            } else {
                (TxKind::Received, delta as u64)
            };
            let mut txid = txid;
            txid.reverse();
            history.push(TxRecord {
                txid: hex::encode(txid),
                mined_height: mined,
                block_time: time,
                expiry_height: expiry.filter(|&e| e != 0),
                expired_unmined: expired.unwrap_or(false),
                kind,
                delta_zat: delta,
                amount_zat,
                fee_zat,
                memos,
                recipients,
            });
        }
        Ok(history)
    }

    /// Decrypts a raw transaction with the account's keys and records what
    /// it finds, as if scanned: e.g. one finished on another machine, or a
    /// known transaction in a test. `mined_height` is None for a
    /// transaction not yet in a block.
    pub fn store_transaction(&mut self, raw: &[u8], mined_height: Option<u32>) -> Result<String> {
        use zcash_client_backend::data_api::wallet::decrypt_and_store_transaction;
        use zcash_primitives::transaction::Transaction;
        use zcash_protocol::consensus::BranchId;
        let params = self.profile.network;
        let height = match mined_height {
            Some(h) => BlockHeight::from(h),
            None => self.db.chain_height()?.map(|h| h + 1).ok_or_else(|| anyhow!("wallet is not synced; run `zecz sync`"))?,
        };
        let tx = Transaction::read(raw, BranchId::for_height(&params, height)).context("not a transaction")?;
        decrypt_and_store_transaction(&params, &mut self.db, &tx, mined_height.map(BlockHeight::from))
            .map_err(|e| anyhow!("storing the transaction: {e}"))?;
        Ok(tx.txid().to_string())
    }

    /// Scans the chain through lightwalletd until the wallet is up to date,
    /// `batch` blocks at a time.
    pub async fn sync(&mut self, batch: u32, on_event: impl Fn(SyncEvent) + Send + Sync) -> Result<Option<SyncStatus>> {
        self.the_account()?;
        let mut client = connect_for(self.profile.network, &self.profile.server).await?;
        let tip = client.get_latest_block(ChainSpec {}).await.context("GetLatestBlock")?.into_inner();
        on_event(SyncEvent::Started { server: self.profile.server.clone(), tip: tip.height });
        let cache = MemBlockCache::with_progress(|r| on_event(SyncEvent::Scanned(r)));
        *cache.tip.lock().unwrap() = Some(tip.height as u32);
        let network = self.profile.network;
        if let Err(e) = zcash_client_backend::sync::run(&mut client, &network, &cache, &mut self.db, batch).await {
            if !fork_window::needs_bridge(network, tip.height as u32, &self.db.suggest_scan_ranges()?) {
                bail!("sync failed: {e}");
            }
            scan_bridge(&mut client, network, &cache, &mut self.db)
                .await
                .with_context(|| format!("sync failed: {e}; and scanning over the testnet fork"))?;
            zcash_client_backend::sync::run(&mut client, &network, &cache, &mut self.db, batch)
                .await
                .map_err(|e| anyhow!("sync failed: {e}"))?;
        }
        let summary = self.fetch_transaction_data(&mut client).await?;
        on_event(SyncEvent::Transactions(summary));
        self.sync_status()
    }

    /// The second half of a sync: compact blocks carry no transparent
    /// inputs, so scanning alone never sees a transparent coin of the
    /// wallet being spent, e.g. by a shield made by another wallet with the
    /// same keys (zecz on another machine, the Companion, the Chrome
    /// wallet). Without this the coin stays in the balance for good.
    ///
    /// First it answers the wallet database's transaction data requests
    /// (`WalletRead::transaction_data_requests`): full transactions to
    /// enhance (the scan found them by a note; storing one in full marks
    /// the transparent coins it spends), the chain status of unmined ones,
    /// and the transactions of t-addresses whose coins need a spend search.
    /// Then it asks lightwalletd for the UTXO set of every t-address that
    /// holds an unspent coin in the wallet: a coin missing from it was
    /// spent, so the t-address's transactions since the coin was mined are
    /// stored, which records the spend.
    ///
    /// A request that fails is counted and left for the next sync.
    pub async fn fetch_transaction_data(&mut self, chain: &mut impl lwd::ChainData) -> Result<TxDataSummary> {
        use std::collections::HashSet;
        use zcash_client_backend::data_api::{
            OutputStatusFilter, TransactionDataRequest as Req, TransactionStatus, TransactionStatusFilter,
        };

        let mut summary = TxDataSummary::default();
        let Some(tip) = self.db.chain_height()? else {
            return Ok(summary);
        };
        let tip = u32::from(tip);
        let mut asked: HashSet<Req> = HashSet::new();
        // Storing a transaction can raise new requests (a coin it pays the
        // wallet needs a spend search), so ask again a few times.
        for _round in 0..4 {
            let requests: Vec<Req> =
                self.db.transaction_data_requests()?.into_iter().filter(|r| !asked.contains(r)).collect();
            if requests.is_empty() {
                break;
            }
            // Requests for transactions with outputs unspent now (librustzcash
            // checks the ZIP 320 ephemeral addresses this way, from height 0,
            // on every sync) are answered together by the UTXO set: one cheap
            // call rather than each address's whole history.
            let (unspent, requests): (Vec<Req>, Vec<Req>) = requests.into_iter().partition(|r| {
                matches!(r, Req::TransactionsInvolvingAddress(q) if *q.output_status_filter() == OutputStatusFilter::Unspent)
            });
            if !unspent.is_empty() {
                asked.extend(unspent.iter().cloned());
                let addrs: Vec<String> = unspent
                    .iter()
                    .filter_map(|r| match r {
                        Req::TransactionsInvolvingAddress(q) => {
                            Some(Address::Transparent(q.address()).encode(&self.profile.network))
                        }
                        _ => None,
                    })
                    .collect();
                let done: Result<()> = async {
                    let mut txids: Vec<[u8; 32]> =
                        chain.unspent_outpoints(&addrs).await?.into_iter().map(|(t, _)| t).collect();
                    txids.sort();
                    txids.dedup();
                    for txid in txids {
                        if let Some(t) = chain.transaction(txid).await? {
                            self.store_chain_tx(&t, tip)?;
                            summary.stored += 1;
                        }
                    }
                    for r in &unspent {
                        if let Req::TransactionsInvolvingAddress(q) = r {
                            let as_of = q.block_range_end().map(|e| e - 1).unwrap_or(BlockHeight::from_u32(tip));
                            self.db.notify_address_checked(q.clone(), as_of)?;
                        }
                    }
                    Ok(())
                }
                .await;
                if done.is_err() {
                    summary.failed += 1;
                }
            }
            for req in requests {
                asked.insert(req.clone());
                let done: Result<()> = async {
                    match &req {
                        Req::GetStatus(txid) => {
                            let status = match chain.transaction(*txid.as_ref()).await? {
                                None => TransactionStatus::TxidNotRecognized,
                                Some(t) => match t.mined_height {
                                    Some(h) => TransactionStatus::Mined(BlockHeight::from_u32(h)),
                                    None => TransactionStatus::NotInMainChain,
                                },
                            };
                            self.db.set_transaction_status(*txid, status)?;
                            summary.statuses += 1;
                        }
                        Req::Enhancement(txid) => match chain.transaction(*txid.as_ref()).await? {
                            None => {
                                self.db.set_transaction_status(*txid, TransactionStatus::TxidNotRecognized)?;
                                summary.statuses += 1;
                            }
                            Some(t) => {
                                self.store_chain_tx(&t, tip)?;
                                summary.stored += 1;
                            }
                        },
                        Req::TransactionsInvolvingAddress(q) => {
                            // Mempool-only requests (for ZIP 320 ephemeral
                            // addresses) need a mempool stream; the next
                            // sync finds such transactions mined.
                            if *q.tx_status_filter() == TransactionStatusFilter::Mempool {
                                return Ok(());
                            }
                            // The end is exclusive, and lightwalletd refuses
                            // one past the tip.
                            let end = q.block_range_end().map(u32::from).unwrap_or(tip + 1).min(tip + 1);
                            let start = u32::from(q.block_range_start());
                            let addr = Address::Transparent(q.address()).encode(&self.profile.network);
                            if start < end {
                                for t in chain.address_transactions(&addr, start, end - 1).await? {
                                    self.store_chain_tx(&t, tip)?;
                                    summary.stored += 1;
                                }
                            }
                            let as_of = q.block_range_end().map(|e| e - 1).unwrap_or(BlockHeight::from_u32(tip));
                            self.db.notify_address_checked(q.clone(), as_of)?;
                        }
                        // Only with librustzcash's `spend-index` feature,
                        // which this wallet does not enable.
                        #[allow(unreachable_patterns)]
                        _ => {}
                    }
                    Ok(())
                }
                .await;
                if done.is_err() {
                    summary.failed += 1;
                }
            }
        }

        // Coins the wallet holds as unspent, against the chain's UTXO set.
        let coins = self.unspent_transparent_coins()?;
        if !coins.is_empty() {
            let mut addresses: Vec<String> = coins.iter().map(|c| c.2.clone()).collect();
            addresses.sort();
            addresses.dedup();
            match chain.unspent_outpoints(&addresses).await {
                Err(_) => summary.failed += 1,
                Ok(live) => {
                    let live: HashSet<([u8; 32], u32)> = live.into_iter().collect();
                    // Per t-address, the lowest height a vanished coin was mined at.
                    let mut search: std::collections::BTreeMap<String, u32> = Default::default();
                    for (txid, index, addr, height) in &coins {
                        if !live.contains(&(*txid, *index)) && *height <= tip {
                            summary.vanished_coins += 1;
                            let h = search.entry(addr.clone()).or_insert(*height);
                            *h = (*h).min(*height);
                        }
                    }
                    for (addr, start) in search {
                        match chain.address_transactions(&addr, start, tip).await {
                            Err(_) => summary.failed += 1,
                            Ok(txs) => {
                                for t in txs {
                                    match self.store_chain_tx(&t, tip) {
                                        Ok(()) => summary.stored += 1,
                                        Err(_) => summary.failed += 1,
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }
        Ok(summary)
    }

    /// Decrypts and stores a full transaction from the chain.
    fn store_chain_tx(&mut self, t: &lwd::ChainTx, tip: u32) -> Result<()> {
        use zcash_client_backend::data_api::wallet::decrypt_and_store_transaction;
        use zcash_primitives::transaction::Transaction;
        use zcash_protocol::consensus::BranchId;
        let params = self.profile.network;
        let height = BlockHeight::from_u32(t.mined_height.unwrap_or(tip + 1));
        let tx = Transaction::read(&t.raw[..], BranchId::for_height(&params, height)).context("not a transaction")?;
        decrypt_and_store_transaction(&params, &mut self.db, &tx, t.mined_height.map(BlockHeight::from_u32))
            .map_err(|e| anyhow!("storing transaction {}: {e}", tx.txid()))
    }

    /// The account's mined transparent coins with no recorded spend: (txid
    /// in internal byte order, output index, t-address, mined height).
    fn unspent_transparent_coins(&self) -> Result<Vec<([u8; 32], u32, String, u32)>> {
        use rusqlite::{Connection, OpenFlags};
        let conn = Connection::open_with_flags(self.profile.db_path(), OpenFlags::SQLITE_OPEN_READ_ONLY)
            .context("opening the wallet database")?;
        let mut stmt = conn.prepare(
            "SELECT t.txid, tro.output_index, tro.address, t.mined_height
             FROM transparent_received_outputs tro
             JOIN transactions t ON t.id_tx = tro.transaction_id
             WHERE t.mined_height IS NOT NULL
             AND NOT EXISTS (
                SELECT 1 FROM transparent_received_output_spends s
                WHERE s.transparent_received_output_id = tro.id
             )",
        )?;
        let rows = stmt.query_map([], |r| {
            Ok((r.get::<_, Vec<u8>>(0)?, r.get::<_, u32>(1)?, r.get::<_, String>(2)?, r.get::<_, u32>(3)?))
        })?;
        let mut coins = Vec::new();
        for row in rows {
            let (txid, index, addr, height) = row?;
            let txid: [u8; 32] = txid[..].try_into().map_err(|_| anyhow!("bad txid in the wallet database"))?;
            coins.push((txid, index, addr, height));
        }
        Ok(coins)
    }

    /// Where the wallet stands, from its database; None before any sync.
    pub fn sync_status(&self) -> Result<Option<SyncStatus>> {
        Ok(self.db.get_wallet_summary(ConfirmationsPolicy::default())?.map(|s| SyncStatus {
            chain_tip: u32::from(s.chain_tip_height()),
            fully_scanned: u32::from(s.fully_scanned_height()),
            progress: (s.progress().scan().numerator().to_owned(), s.progress().scan().denominator().to_owned()),
        }))
    }

    /// The account's balances per pool.
    pub fn balances(&self) -> Result<Balances> {
        let (id, _) = self.the_account()?;
        let Some(s) = self.db.get_wallet_summary(ConfirmationsPolicy::default())? else {
            bail!("no balance yet; run `zecz sync`");
        };
        let pool = |b: &zcash_client_backend::data_api::Balance| PoolBalance {
            total: u64::from(b.total()),
            spendable: u64::from(b.spendable_value()),
            pending: u64::from(b.change_pending_confirmation()) + u64::from(b.value_pending_spendability()),
        };
        let account = s.account_balances().get(&id).map(|b| AccountBalances {
            orchard: pool(b.orchard_balance()),
            ironwood: pool(b.ironwood_balance()),
            transparent: pool(&b.unshielded_balance()),
            total: u64::from(b.total()),
            spendable: u64::from(b.spendable_value()),
        });
        Ok(Balances {
            chain_tip: u32::from(s.chain_tip_height()),
            fully_scanned: u32::from(s.fully_scanned_height()),
            synced: s.is_synced(),
            account,
        })
    }

    /// Proposes a payment and builds its PCZT. The full PCZT is stored in
    /// `pending/` for [`Wallet::finish`]; the signer view to hand the device
    /// is returned.
    pub fn propose_send(&mut self, req: &SendRequest) -> Result<SendProposal> {
        let params = self.profile.network;
        let (account_id, _) = self.the_account()?;

        let to_addr = Address::decode(&params, &req.to)
            .ok_or_else(|| anyhow!("{} is not a valid {} address", req.to, self.profile.net_name()))?;
        if matches!(to_addr, Address::Sapling(_)) {
            bail!("Sapling recipients are not supported");
        }
        let value = Zatoshis::from_u64(req.amount_zat).map_err(|_| anyhow!("amount out of range"))?;
        if value == Zatoshis::ZERO {
            bail!("amount must be positive");
        }
        let memo = req
            .memo
            .as_deref()
            .map(|m| -> Result<MemoBytes> { Ok(MemoBytes::from(Memo::from_bytes(m.as_bytes()).map_err(|e| anyhow!("memo: {e:?}"))?)) })
            .transpose()?;
        let payment = Payment::new(to_addr.to_zcash_address(&params), Some(value), memo, None, None, vec![])
            .map_err(|e| anyhow!("payment: {e:?}"))?;
        let request = TransactionRequest::new(vec![payment]).map_err(|e| anyhow!("request: {e:?}"))?;

        // Change goes to the Orchard-protocol pool current at the target height:
        // Ironwood once NU6.3 is active, Orchard before.
        let (target, _) = self
            .db
            .get_target_and_anchor_heights(ConfirmationsPolicy::default().trusted())?
            .ok_or_else(|| anyhow!("wallet is not synced; run `zecz sync`"))?;
        let target_h = BlockHeight::from(target);
        let change_pool = if params.is_nu_active(NetworkUpgrade::Nu6_3, target_h) {
            ShieldedPool::Ironwood
        } else {
            ShieldedPool::Orchard
        };

        let input_selector = GreedyInputSelector::<Db>::new();
        let change_strategy =
            SingleOutputChangeStrategy::<Db>::new(StandardFeeRule::Zip317, None, change_pool, DustOutputPolicy::default());
        let proposal = propose_transfer::<_, _, _, _, Infallible>(
            &mut self.db,
            &params,
            account_id,
            &input_selector,
            &change_strategy,
            request,
            ConfirmationsPolicy::default(),
            &SpendPolicy::default(),
            None,
            None,
        )
        .map_err(|e| anyhow!("cannot propose the transfer: {e}"))?;

        self.build_proposed(account_id, &proposal, target_h, req.compact)
    }

    /// Proposes moving every transparent coin of the account (on any of its
    /// addresses, receive, change or ephemeral) into its own shielded pool:
    /// Ironwood once NU6.3 is active, Orchard before. The device signs each
    /// coin after re-deriving its key (roadmap 10.1). Coins below the ZIP 317
    /// marginal fee are left alone as dust.
    pub fn propose_shield(&mut self, compact: bool) -> Result<SendProposal> {
        use zcash_client_backend::data_api::{wallet::propose_shielding, CoinbaseFilter};
        let params = self.profile.network;
        let (account_id, _) = self.the_account()?;
        let (target, _) = self
            .db
            .get_target_and_anchor_heights(ConfirmationsPolicy::default().trusted())?
            .ok_or_else(|| anyhow!("wallet is not synced; run `zecz sync`"))?;
        let target_h = BlockHeight::from(target);
        let pool = if params.is_nu_active(NetworkUpgrade::Nu6_3, target_h) {
            ShieldedPool::Ironwood
        } else {
            ShieldedPool::Orchard
        };
        let from: Vec<_> = self.db.get_transparent_receivers(account_id, true, true)?.into_keys().collect();
        if from.is_empty() {
            bail!("the account has no transparent addresses");
        }
        let input_selector = GreedyInputSelector::<Db>::new();
        let change_strategy =
            SingleOutputChangeStrategy::<Db>::new(StandardFeeRule::Zip317, None, pool, DustOutputPolicy::default());
        let proposal = propose_shielding::<_, _, _, _, Infallible>(
            &mut self.db,
            &params,
            &input_selector,
            &change_strategy,
            Zatoshis::const_from_u64(10_000),
            &from,
            account_id,
            ConfirmationsPolicy::default(),
            CoinbaseFilter::AllTransparentOutputs,
            None,
        )
        .map_err(|e| anyhow!("nothing to shield: {e}"))?;
        // A transparent balance near the fee shields nothing: the change
        // would be dust, which the fee absorbs, so every zatoshi would go to
        // miners. Refuse rather than build that.
        let step = proposal.steps().first();
        let shielded: u64 = step.balance().proposed_change().iter().map(|c| u64::from(c.value())).sum();
        if shielded == 0 {
            let fee = u64::from(step.balance().fee_required());
            bail!(
                "shielding would move nothing: the fee ({}) takes the whole transparent balance. Receive more on the t-address first",
                format_zec(fee)
            );
        }
        self.build_proposed(account_id, &proposal, target_h, compact)
    }

    /// Builds the PCZT of a one-step proposal, keeps the full PCZT in
    /// `pending/` and returns the signer view.
    fn build_proposed<N: std::fmt::Display>(
        &mut self,
        account_id: AccountUuid,
        proposal: &zcash_client_backend::proposal::Proposal<StandardFeeRule, N>,
        target_h: BlockHeight,
        compact: bool,
    ) -> Result<SendProposal> {
        let params = self.profile.network;
        let step = proposal.steps().first();
        if step.input_in_pool(PoolType::SAPLING) {
            bail!("the proposal spends Sapling notes; not supported");
        }

        let mut rng = UnwrapErr(SysRng);
        let pczt = create_pczt_from_proposal::<_, _, Infallible, _, Infallible, _>(
            &mut self.db,
            &params,
            &SystemClock,
            &mut rng,
            account_id,
            OvkPolicy::Sender,
            proposal,
            None,
            BundlePadding::DEFAULT,
        )
        .map_err(|e| anyhow!("cannot create the PCZT: {e}"))?;

        if !pczt.sapling().spends().is_empty() {
            bail!("PCZT has Sapling spends; refusing");
        }

        let expiry_height = *pczt.global().expiry_height();
        let view = redact_pczt_for_signer(&pczt, if compact { SignerView::Compact } else { SignerView::Full });
        let view_bytes = view.serialize().map_err(|e| anyhow!("PCZT encoding: {e:?}"))?;
        let full_bytes = pczt.serialize().map_err(|e| anyhow!("PCZT encoding: {e:?}"))?;
        let hash = zsig::sha256(&view_bytes);

        fs::create_dir_all(self.profile.pending_dir())?;
        let pending = self.pending_path(&hash);
        fs::write(&pending, &full_bytes)?;

        let payments = step
            .transaction_request()
            .payments()
            .iter()
            .map(|(i, p)| PaymentSummary {
                recipient: p.recipient_address().encode(),
                amount_zat: u64::from(p.amount().unwrap_or(Zatoshis::ZERO)),
                pool: step.payment_pools().get(i).map(|p| format!("{p}")).unwrap_or_default(),
                has_memo: p.memo().is_some(),
            })
            .collect();
        let change = step
            .balance()
            .proposed_change()
            .iter()
            .map(|c| ChangeSummary { value_zat: u64::from(c.value()), pool: format!("{}", c.output_pool()) })
            .collect();
        let branch = BranchId::for_height(&params, target_h);
        Ok(SendProposal {
            target_height: u32::from(target_h),
            upgrade: upgrade_name(branch),
            expiry_height,
            expires_in_secs: target_time_between(&params, target_h, BlockHeight::from_u32(expiry_height)).as_secs(),
            payments,
            change,
            fee_zat: u64::from(step.balance().fee_required()),
            signer_view: view_bytes,
            compact,
            sha256: hash,
            pending_path: pending,
        })
    }

    /// Whether a signer view just built is still for the next block's rules,
    /// asking the server for its tip. Before the board asks the user to review
    /// it: a wallet last synced below an activation height builds for the old
    /// branch. An unreachable server is not an answer, so it passes here and
    /// [`Wallet::finish`] reports it.
    pub async fn check_view_current(&self, view: &[u8]) -> Result<()> {
        let pczt = Pczt::parse(view).map_err(|e| anyhow!("unsigned PCZT: {e:?}"))?;
        match server_tip(self.profile.network, &self.profile.server).await {
            Ok(tip) => check_pczt_broadcastable(self.profile.network, &pczt, tip),
            Err(_) => Ok(()),
        }
    }

    fn pending_path(&self, view_sha256: &[u8; 32]) -> PathBuf {
        self.profile.pending_dir().join(format!("{}.pczt", hex::encode(view_sha256)))
    }

    /// Finishes a send: checks `zsig` against the signer view `unsigned`
    /// that was handed to the signer, applies the signatures to the stored
    /// full PCZT, proves, extracts and stores the transaction, and (if
    /// `broadcast`) sends it through lightwalletd.
    pub async fn finish(
        &mut self,
        unsigned: &[u8],
        zsig: &[u8],
        broadcast: bool,
        mut on_event: impl FnMut(FinishEvent),
    ) -> Result<Finished> {
        let hash = zsig::sha256(unsigned);
        let z = Zsig::parse_for(zsig, unsigned)?;
        if z.entries.is_empty() {
            bail!("the .zsig carries no signatures");
        }

        let pending = self.pending_path(&hash);
        let full_bytes = fs::read(&pending).with_context(|| {
            format!("no pending PCZT {} ; was the unsigned PCZT created by `zecz send` with this data dir?", pending.display())
        })?;
        let full = Pczt::parse(&full_bytes).map_err(|e| anyhow!("pending PCZT: {e:?}"))?;
        let view = Pczt::parse(unsigned).map_err(|e| anyhow!("unsigned PCZT: {e:?}"))?;
        if !full.sapling().spends().is_empty() {
            bail!("PCZT has Sapling spends; not supported");
        }
        // Before proving and before storing it: a transaction the network no
        // longer takes must not lock its notes as pending until it expires.
        if broadcast {
            if let Ok(tip) = server_tip(self.profile.network, &self.profile.server).await {
                check_pczt_broadcastable(self.profile.network, &full, tip)?;
            }
        }
        let sighash = |p| Signer::new(p).and_then(|s| s.shielded_sighash()).map_err(|e| anyhow!("{e:?}"));
        if sighash(full.clone())? != sighash(view)? {
            bail!("the unsigned PCZT does not match the pending one (sighash differs)");
        }

        // Signatures first: cheap, and each is verified against its rk.
        let signed = apply_zsig(full, &z)?;
        on_event(FinishEvent::SignaturesApplied { count: z.entries.len() });

        let proven = prove_with(signed, |e| on_event(FinishEvent::Proving(e)))?;

        let mut rng = UnwrapErr(SysRng);
        let txid =
            extract_and_store_transaction_from_pczt::<_, ReceivedNoteId>(&mut self.db, &SystemClock, &mut rng, proven, None, None)
                .map_err(|e| anyhow!("transaction extraction failed: {e}"))?;
        let tx = self.db.get_transaction(txid)?.ok_or_else(|| anyhow!("stored transaction not found"))?;
        let mut raw = Vec::new();
        tx.write(&mut raw)?;
        let sent_dir = self.profile.sent_dir();
        fs::create_dir_all(&sent_dir)?;
        let raw_path = sent_dir.join(format!("{txid}.tx"));
        fs::write(&raw_path, &raw)?;
        let txid = txid.to_string();
        on_event(FinishEvent::Stored { txid: txid.clone(), size: raw.len(), raw_path: raw_path.clone() });

        if broadcast {
            self::broadcast_on(self.profile.network, &self.profile.server, &raw).await?;
        }
        Ok(Finished { txid, signatures: z.entries.len(), raw, raw_path, broadcast })
    }

    /// [`Wallet::finish`] with the signer view and `.zsig` read from files.
    pub async fn finish_files(
        &mut self,
        unsigned_path: &Path,
        zsig: &Path,
        broadcast: bool,
        on_event: impl FnMut(FinishEvent),
    ) -> Result<Finished> {
        let unsigned = fs::read(unsigned_path).with_context(|| format!("reading {}", unsigned_path.display()))?;
        let zsig = fs::read(zsig).with_context(|| format!("reading {}", zsig.display()))?;
        let pending = self.pending_path(&zsig::sha256(&unsigned));
        if !pending.exists() {
            bail!("no pending PCZT {} ; was {} created by `zecz send` with this data dir?", pending.display(), unsigned_path.display());
        }
        self.finish(&unsigned, &zsig, broadcast, on_event).await
    }
}

/// Opens (and migrates) the wallet database. The data directory is bound
/// to one network, recorded in `network` beside the database.
fn open_db(profile: &Profile, create: bool) -> Result<Db> {
    let marker = profile.data_dir.join("network");
    let net = profile.net_name();
    if create {
        fs::create_dir_all(&profile.data_dir)?;
        match fs::read_to_string(&marker) {
            Ok(n) if n.trim() != net => {
                bail!("{} holds a {} wallet; pass --network {} or another --data-dir", profile.data_dir.display(), n.trim(), n.trim())
            }
            Ok(_) => {}
            Err(_) => fs::write(&marker, net)?,
        }
    } else {
        let n = fs::read_to_string(&marker)
            .with_context(|| format!("no wallet in {}; run `zecz init` first", profile.data_dir.display()))?;
        if n.trim() != net {
            bail!("{} holds a {} wallet; pass --network {}", profile.data_dir.display(), n.trim(), n.trim());
        }
    }
    let mut db = WalletDb::for_path(profile.db_path(), profile.network, SystemClock, UnwrapErr(SysRng))?;
    init_wallet_db(&mut db, None).map_err(|e| anyhow!("wallet database migration failed: {e}"))?;
    Ok(db)
}
