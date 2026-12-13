//! A way past the testnet blocks whose tree states belong to another fork.
//!
//! A sync takes the note commitment tree sizes before each batch from
//! lightwalletd's GetTreeState. From the NU8 activation, 4,726,000, up to about
//! 4,727,989, testnet.zec.rocks answers with the trees of a fork that its own
//! blocks are not on (seen 2026-12-13). librustzcash refuses a batch that starts
//! there, rightly, and since a sync goes on from where it stopped, the wallet
//! would never get past it.
//!
//! So when a sync fails with such a batch left to scan, the blocks around the
//! window are scanned in one range that starts below it, and the sync runs
//! again: no later batch starts inside. Nothing is trusted that was not before:
//! a range whose blocks and tree state disagree is still refused.
//!
//! Shared with the Chrome engine, which includes this file.

use std::ops::Range;

use zcash_client_backend::data_api::scanning::ScanRange;
use zcash_client_backend::proto::service::{BlockId, BlockRange};
use zcash_protocol::consensus::Network;

/// The first heights a batch cannot start at: the tree state it needs is the
/// one of the block before.
const REFUSED_STARTS: Range<u32> = 4_726_001..4_728_000;
/// What is scanned in one go: from below the window to its end.
pub const BRIDGE: Range<u32> = 4_725_000..4_728_000;

/// Whether a failed sync with these ranges left to scan needs [`BRIDGE`].
pub fn needs_bridge(network: Network, tip: u32, left: &[ScanRange]) -> bool {
    network == Network::TestNetwork
        && tip >= BRIDGE.end
        && left.iter().any(|r| {
            let r = r.block_range();
            u32::from(r.start) < REFUSED_STARTS.end && u32::from(r.end) > REFUSED_STARTS.start
        })
}

/// The two requests for the [`BRIDGE`]: its blocks, and the block whose tree
/// state comes before them.
pub fn requests() -> (BlockRange, BlockId) {
    let id = |height: u32| BlockId { height: height.into(), hash: vec![] };
    // No pool named is every shielded pool, as in librustzcash's sync.
    (BlockRange { start: Some(id(BRIDGE.start)), end: Some(id(BRIDGE.end - 1)), pool_types: vec![] }, id(BRIDGE.start - 1))
}

#[cfg(test)]
mod tests {
    use super::*;
    use zcash_client_backend::data_api::scanning::ScanPriority;

    #[test]
    fn only_testnet_ranges_that_meet_the_window() {
        let r = |a: u32, b: u32| vec![ScanRange::from_parts(a.into()..b.into(), ScanPriority::Historic)];
        let (test, tip) = (Network::TestNetwork, 4_742_000);
        assert!(needs_bridge(test, tip, &r(4_609_004, tip)), "has to cross it");
        assert!(needs_bridge(test, tip, &r(4_726_004, tip)), "stuck in it");
        assert!(!needs_bridge(test, tip, &r(4_728_000, tip)), "past it");
        assert!(!needs_bridge(test, tip, &r(4_500_000, 4_726_000)), "below it");
        assert!(!needs_bridge(test, tip, &[]));
        assert!(!needs_bridge(test, 4_727_000, &r(4_609_004, 4_727_000)), "the chain is not past it");
        assert!(!needs_bridge(Network::MainNetwork, tip, &r(3_500_000, tip)));
    }
}
