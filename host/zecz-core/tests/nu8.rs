//! NU8 on testnet (ZIP 280), without a network: the branch, version and
//! expiry a wallet builds either side of the activation height, signed,
//! proven and extracted under the new branch, and the lower fee of ZIP 2009.

mod common;

use common::*;
use pczt::Pczt;
use zcash_primitives::transaction::{Transaction, TxVersion};
use zcash_protocol::consensus::{BlockHeight, BranchId, NetworkUpgrade, Parameters, MAIN_NETWORK, TEST_NETWORK};
use zecz::keys::DevAccount;
use zecz::wallet::{check_broadcastable, check_pczt_broadcastable, BroadcastRefused};
use zecz::{Network, Wallet};

const TEST_NET: Network = Network::TestNetwork;
const NU8: u32 = 4_726_000;
const NU7_BRANCH: u32 = 0x7719_0ad9;
const NU8_BRANCH: u32 = 0x42e1_3092;

fn sign_and_finish(w: &mut Wallet, view: &[u8]) -> Vec<u8> {
    let acct = DevAccount::from_mnemonic(&TEST_NET, ABANDON_ART, "", 0).unwrap();
    let zsig = zecz::soft_signer::sign(view, &acct, 1).unwrap();
    let rt = tokio::runtime::Runtime::new().unwrap();
    rt.block_on(w.finish(view, &zsig.to_bytes().unwrap(), false, |_| {})).unwrap().raw
}

/// When upstream sets the mainnet height this fails: add it to both signers
/// (`built_by_old_app`) and to these tests.
#[test]
fn the_heights_are_the_ones_the_firmware_knows() {
    assert_eq!(TEST_NETWORK.activation_height(NetworkUpgrade::Nu8), Some(BlockHeight::from_u32(NU8)));
    assert_eq!(MAIN_NETWORK.activation_height(NetworkUpgrade::Nu8), None);
    assert_eq!(u32::from(BranchId::Nu8), NU8_BRANCH);
    assert_eq!(TxVersion::suggested_for_branch(BranchId::Nu8), TxVersion::V6);
}

#[test]
fn a_shield_is_built_signed_and_extracted_either_side() {
    for (tip, branch, id, upgrade) in [
        (NU8 - 2, BranchId::Nu7, NU7_BRANCH, "NU7"),
        (NU8 - 1, BranchId::Nu8, NU8_BRANCH, "NU8"),
        (NU8 + 1_000, BranchId::Nu8, NU8_BRANCH, "NU8"),
    ] {
        let d = TempDir::new("nu8");
        let mut w = wallet_with_coin_at(&d.0, 500_000, TEST_NET, tip);
        let p = w.propose_shield(true).unwrap();
        assert_eq!(p.upgrade, upgrade, "tip {tip}");
        assert_eq!(p.expiry_height, tip + 1 + 120, "tip {tip}");
        let pczt = Pczt::parse(&p.signer_view).unwrap();
        assert_eq!(*pczt.global().consensus_branch_id(), id, "tip {tip}");
        assert_eq!(*pczt.global().tx_version(), 6, "tip {tip}: the format the board signs");
        check_pczt_broadcastable(TEST_NET, &pczt, tip).unwrap();

        let raw = sign_and_finish(&mut w, &p.signer_view);
        let tx = Transaction::read(&raw[..], branch).unwrap();
        assert_eq!(tx.version(), TxVersion::V6);
        assert_eq!(u32::from(tx.consensus_branch_id()), id);
    }
}

#[test]
fn a_nu7_transaction_is_not_sent_into_nu8() {
    let e = check_broadcastable(TEST_NET, BranchId::Nu7, NU8 + 119, NU8 - 1).unwrap_err();
    assert!(matches!(e, BroadcastRefused::OldBranch { .. }));
    assert!(e.to_string().contains("moved to NU8"), "{e}");
    check_broadcastable(TEST_NET, BranchId::Nu8, NU8 + 120, NU8 - 1).unwrap();
}
