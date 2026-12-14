//! NU8 (ZIP 280) on both networks, without a network: the branch, version and
//! expiry a wallet builds either side of the activation height, signed,
//! proven and extracted under the new branch, and on mainnet a transaction
//! signed before the activation that the chain has moved past.

mod common;

use common::*;
use pczt::Pczt;
use zcash_primitives::transaction::{Transaction, TxVersion};
use zcash_protocol::consensus::{BlockHeight, BranchId, NetworkUpgrade, Parameters, MAIN_NETWORK, TEST_NETWORK};
use zecz::keys::DevAccount;
use zecz::wallet::{check_broadcastable, check_pczt_broadcastable, BroadcastRefused};
use zecz::{Network, Wallet};

const TEST_NET: Network = Network::TestNetwork;
const MAIN: Network = Network::MainNetwork;
const NU8: u32 = 4_726_000;
const NU8_MAIN: u32 = 3_685_000;
const NU7_BRANCH: u32 = 0x7719_0ad9;
const NU8_BRANCH: u32 = 0x42e1_3092;

fn sign_and_finish(w: &mut Wallet, net: Network, view: &[u8]) -> Vec<u8> {
    let acct = DevAccount::from_mnemonic(&net, ABANDON_ART, "", 0).unwrap();
    let coin_type = if net == MAIN { 133 } else { 1 };
    let zsig = zecz::soft_signer::sign(view, &acct, coin_type).unwrap();
    let rt = tokio::runtime::Runtime::new().unwrap();
    rt.block_on(w.finish(view, &zsig.to_bytes().unwrap(), false, |_| {})).unwrap().raw
}

/// If upstream moves a height this fails: both signers carry it too
/// (`built_by_old_app`), and so do these tests and the vectors.
#[test]
fn the_heights_are_the_ones_the_firmware_knows() {
    assert_eq!(TEST_NETWORK.activation_height(NetworkUpgrade::Nu8), Some(BlockHeight::from_u32(NU8)));
    assert_eq!(MAIN_NETWORK.activation_height(NetworkUpgrade::Nu8), Some(BlockHeight::from_u32(NU8_MAIN)));
    assert_eq!(u32::from(BranchId::Nu8), NU8_BRANCH);
    assert_eq!(TxVersion::suggested_for_branch(BranchId::Nu8), TxVersion::V6);
}

#[test]
fn a_shield_is_built_signed_and_extracted_either_side() {
    for (net, nu8) in [(TEST_NET, NU8), (MAIN, NU8_MAIN)] {
        for (tip, branch, id, upgrade) in [
            (nu8 - 2, BranchId::Nu7, NU7_BRANCH, "NU7"),
            (nu8 - 1, BranchId::Nu8, NU8_BRANCH, "NU8"),
            (nu8 + 1_000, BranchId::Nu8, NU8_BRANCH, "NU8"),
        ] {
            let d = TempDir::new("nu8");
            let mut w = wallet_with_coin_at(&d.0, 500_000, net, tip);
            let p = w.propose_shield(true).unwrap();
            assert_eq!(p.upgrade, upgrade, "tip {tip}");
            assert_eq!(p.expiry_height, tip + 1 + 120, "tip {tip}");
            let pczt = Pczt::parse(&p.signer_view).unwrap();
            assert_eq!(*pczt.global().consensus_branch_id(), id, "tip {tip}");
            assert_eq!(*pczt.global().tx_version(), 6, "tip {tip}: the format the board signs");
            check_pczt_broadcastable(net, &pczt, tip).unwrap();

            let raw = sign_and_finish(&mut w, net, &p.signer_view);
            let tx = Transaction::read(&raw[..], branch).unwrap();
            assert_eq!(tx.version(), TxVersion::V6);
            assert_eq!(u32::from(tx.consensus_branch_id()), id);
        }
    }
}

#[test]
fn a_nu7_transaction_is_not_sent_into_nu8() {
    for (net, nu8) in [(TEST_NET, NU8), (MAIN, NU8_MAIN)] {
        check_broadcastable(net, BranchId::Nu7, nu8 + 119, nu8 - 2).unwrap();
        let e = check_broadcastable(net, BranchId::Nu7, nu8 + 119, nu8 - 1).unwrap_err();
        assert!(matches!(e, BroadcastRefused::OldBranch { .. }));
        assert!(e.to_string().contains("moved to NU8"), "{e}");
        check_broadcastable(net, BranchId::Nu8, nu8 + 120, nu8 - 1).unwrap();
        // A server that is behind is not the same advice.
        let e = check_broadcastable(net, BranchId::Nu8, nu8 + 120, nu8 - 2).unwrap_err();
        assert!(matches!(e, BroadcastRefused::ServerBehind { .. }));
    }
}

/// Mainnet: a shield signed ten blocks before the activation and not mined in
/// time. Nothing sends it, the coin is held until the expiry height, then it
/// is free again and the next shield is built under NU8.
#[test]
fn a_mainnet_transaction_signed_before_nu8_expires_and_its_coin_comes_back() {
    let d = TempDir::new("nu8-stale");
    let tip = NU8_MAIN - 10;
    let mut w = wallet_with_coin_at(&d.0, 500_000, MAIN, tip);
    let profile = w.profile().clone();
    let p = w.propose_shield(true).unwrap();
    assert_eq!((p.upgrade.as_str(), p.expiry_height), ("NU7", tip + 1 + 120));
    let expiry = p.expiry_height;
    let raw = sign_and_finish(&mut w, MAIN, &p.signer_view);
    let tx = Transaction::read(&raw[..], BranchId::Nu7).unwrap();
    let txid = tx.txid().to_string();

    check_broadcastable(MAIN, tx.consensus_branch_id(), expiry, NU8_MAIN - 2).unwrap();
    let past = NU8_MAIN + 3;
    let e = check_broadcastable(MAIN, tx.consensus_branch_id(), expiry, past).unwrap_err();
    assert!(e.to_string().contains(&format!("free again after block {expiry}")), "{e}");
    assert_eq!(leek_zcash::check_broadcast(&raw, leek_zcash::Network::Main, past).unwrap_err(), leek_zcash::LeekError::WrongBranch);

    let record = |w: &Wallet| w.history(50).unwrap().into_iter().find(|t| t.txid == txid).expect("in the history");
    assert!(record(&w).mined_height.is_none() && !record(&w).expired_unmined);
    drop(w);

    let tip = expiry + 1;
    set_tip(&profile, tip);
    let mut w = Wallet::open(profile).unwrap();
    assert!(record(&w).expired_unmined);
    let again = w.propose_shield(true).unwrap();
    assert_eq!((again.upgrade.as_str(), again.expiry_height), ("NU8", tip + 1 + 120));
    check_pczt_broadcastable(MAIN, &Pczt::parse(&again.signer_view).unwrap(), tip).unwrap();
}
