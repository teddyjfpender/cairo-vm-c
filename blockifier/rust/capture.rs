//! Opt-in shadow handoff to Perseverance's generate-pie ExecutionCaptureStore.
//! C supplies the hydrated witness. Full native call and syscall information
//! still comes from the authoritative executor. Never fill absent fields with
//! defaults. A failure here requests ordinary SNOS replay, never a second
//! canonical application.
use super::node;
use blockifier::{
    state::{cached_state::StateMaps, state_api::StateReader},
    transaction::objects::TransactionExecutionInfo,
};
use serde::{Deserialize, Serialize};
use sha2::{Digest, Sha256};
use starknet_api::transaction::TransactionHash;
use starknet_types_core::felt::Felt;
use std::{
    fs::{self, File, OpenOptions},
    io::{self, Write},
    path::{Path, PathBuf},
    sync::atomic::{AtomicU64, Ordering},
};

const SCHEMA: &str = "perseverance-execution-capture-v1";
const MAGIC: &[u8; 8] = b"PVEXCAP1";

#[derive(Clone, Copy, Debug, PartialEq, Eq, Serialize, Deserialize)]
pub struct Anchor {
    pub block_number: u64,
    pub block_hash: Felt,
    pub state_root: Felt,
    pub parent_hash: Felt,
    pub parent_state_root: Felt,
}

#[derive(Debug, PartialEq, Serialize, Deserialize)]
struct Body {
    schema: String,
    anchor: Anchor,
    transactions: Vec<(Felt, TransactionExecutionInfo)>,
    initial_reads: StateMaps,
}

/// A proposal is private until the application owner confirms its exact
/// identity, both headers and the ordered transaction hashes. In Madara use
/// mc_db::ApplicationIdentity for I, never a height or a block hash alone.
pub struct Retained<I> {
    identity: I,
    body: Body,
}

/// Serial producer output before Blockifier's finalize, from the very same
/// payload and pinned parent. No rejected/excluded attempts are admissible.
pub struct NativeInput<'a, T> {
    pub hashes: &'a [TransactionHash],
    pub infos: T,
    pub hydrated: &'a StateMaps,
    pub excluded: usize,
}

pub type Native<'a> = NativeInput<'a, &'a [TransactionExecutionInfo]>;
pub type OwnedNative<'a> = NativeInput<'a, Vec<TransactionExecutionInfo>>;

fn invalid(reason: &'static str) -> io::Error {
    io::Error::new(io::ErrorKind::InvalidData, reason)
}

fn eligible<T: AsRef<[TransactionExecutionInfo]>>(
    anchor: Anchor,
    candidate: &node::Output,
    parent: &impl StateReader,
    native: &NativeInput<'_, T>,
) -> io::Result<StateMaps> {
    let receipts = &candidate.report.candidate.receipts;
    if anchor.block_number == 0
        || candidate.summary.block_info.block_number.0 != anchor.block_number
        || native.excluded != 0
        || native.infos.as_ref().len() != receipts.len()
        || native.hashes.len() != receipts.len()
    {
        return Err(invalid(
            "ineligible height, excluded attempts or incomplete results",
        ));
    }
    let initial_reads = candidate.capture_reads(parent).map_err(io::Error::other)?;
    if initial_reads != *native.hydrated {
        return Err(invalid("pre-finalization witness mismatch"));
    }
    candidate
        .check_native(native.hashes, native.infos.as_ref())
        .map_err(|i| {
            io::Error::new(
                io::ErrorKind::InvalidData,
                format!("transaction {i} differs from the ordered C candidate"),
            )
        })?;
    Ok(initial_reads)
}

impl Body {
    // Consume the existing records. Neither the hashes nor their order may
    // be inferred from a different executor. No JSON round trip is needed.
    fn owned(
        anchor: Anchor,
        hashes: &[TransactionHash],
        infos: Vec<TransactionExecutionInfo>,
        initial_reads: StateMaps,
    ) -> io::Result<Self> {
        if hashes.len() != infos.len() || anchor.block_number == 0 {
            return Err(invalid("invalid capture height or record count"));
        }
        let transactions = hashes.iter().map(|h| h.0).zip(infos).collect();
        Ok(Self { schema: SCHEMA.into(), anchor, transactions, initial_reads })
    }
}

impl<I: Eq> Retained<I> {
    /// Stage the candidate's witness and ordered results. The caller must
    /// compare both executions and verify commitments before binding. Staging
    /// neither authorizes nor applies a block.
    pub fn retain(
        identity: I,
        anchor: Anchor,
        candidate: &node::Output,
        parent: &impl StateReader,
        native: Native<'_>,
    ) -> io::Result<Self> {
        let initial_reads = eligible(anchor, candidate, parent, &native)?;
        let mut transactions = Vec::with_capacity(native.hashes.len());
        for (hash, info) in native.hashes.iter().zip(native.infos) {
            // ExecutionInfo is not Clone. Preserve the fork's exact wire type.
            let copied = serde_json::from_slice(&serde_json::to_vec(info)?)?;
            if &copied != info {
                return Err(invalid("lossy transaction execution info serialization"));
            }
            transactions.push((hash.0, copied));
        }
        Ok(Self {
            identity,
            body: Body {
                schema: SCHEMA.into(),
                anchor,
                transactions,
                initial_reads,
            },
        })
    }

    /// For producers able to give up the native records after validation.
    /// Apply exactly the same eligibility, witness and binding gates as retain.
    pub fn retain_owned(
        identity: I,
        anchor: Anchor,
        candidate: &node::Output,
        parent: &impl StateReader,
        native: OwnedNative<'_>,
    ) -> io::Result<Self> {
        let initial_reads = eligible(anchor, candidate, parent, &native)?;
        let body = Body::owned(anchor, native.hashes, native.infos, initial_reads)?;
        Ok(Self { identity, body })
    }

    /// Consume only at the node's post-Applied boundary. The identity must
    /// come from its durable application receipt, the anchor and order from
    /// the canonical headers and block. A mismatch never writes a file.
    pub fn bind(self, applied: &I, anchor: Anchor, order: &[Felt]) -> io::Result<Bound> {
        if &self.identity != applied
            || self.body.anchor != anchor
            || !self.body.transactions.iter().map(|(h, _)| h).eq(order)
        {
            return Err(invalid(
                "applied identity, lineage or transaction order mismatch",
            ));
        }
        Ok(Bound(self.body))
    }
}

pub struct Bound(Body);

impl Bound {
    /// Format consumed by generate_pie::types::ExecutionCapture::decode.
    /// Use the node's normal publication queue when linked into Perseverance.
    pub fn encode(&self) -> io::Result<Vec<u8>> {
        let mut bytes = vec![0; 40];
        bytes[..8].copy_from_slice(MAGIC);
        serde_json::to_writer(&mut bytes, &self.0)?;
        let digest = Sha256::digest(&bytes[40..]);
        bytes[8..40].copy_from_slice(&digest);
        Ok(bytes)
    }

    fn check(&self, bytes: &[u8]) -> io::Result<Body> {
        let payload = bytes
            .get(40..)
            .ok_or_else(|| invalid("truncated capture"))?;
        if &bytes[..8] != MAGIC || Sha256::digest(payload)[..] != bytes[8..40] {
            return Err(invalid("capture framing or checksum"));
        }
        let decoded = serde_json::from_slice::<Body>(payload)?;
        if decoded != self.0 {
            return Err(invalid("capture contents changed on disk"));
        }
        Ok(decoded)
    }

    /// For a detached producer or a local differential run in an existing
    /// private directory on a local filesystem. Never replace a conflicting
    /// capture, even under concurrent publishers. Sync the data first and
    /// the directory after linking, then reopen and compare every field.
    pub fn publish(&self, directory: &Path) -> io::Result<PathBuf> {
        static SEQ: AtomicU64 = AtomicU64::new(0);
        let a = self.0.anchor;
        let target = directory.join(format!(
            "{:020}-{:#066x}.capture",
            a.block_number, a.block_hash
        ));
        let bytes = self.encode()?;
        let (path, mut file) = loop {
            let id = SEQ.fetch_add(1, Ordering::Relaxed);
            let path = target.with_extension(format!("{}-{id}.staging", std::process::id()));
            match OpenOptions::new().create_new(true).write(true).open(&path) {
                Ok(file) => break (path, file),
                Err(e) if e.kind() == io::ErrorKind::AlreadyExists => continue,
                Err(e) => return Err(e),
            }
        };
        let result = (|| {
            file.write_all(&bytes)?;
            file.sync_all()?;
            match fs::hard_link(&path, &target) {
                Ok(()) => Ok(()),
                Err(e) if e.kind() == io::ErrorKind::AlreadyExists => Ok(()),
                Err(e) => Err(e),
            }
        })();
        drop(file);
        let removed = fs::remove_file(path);
        result?;
        removed?;
        File::open(directory)?.sync_all()?;
        self.check(&fs::read(&target)?)?;
        Ok(target)
    }
}

// In-memory benchmark only. Neither the unverified anchor nor these bytes
// can authorize publication. The regular owner and shadow checks still gate
// any detached capture. Both arms use the same retention policy and encoder.
#[cfg(feature = "window-c")]
pub(crate) struct Probe {
    copy: Bound,
    pub bytes: Vec<u8>,
    pub owned: bool,
    pub retain_ns: u64,
    pub encode_ns: u64,
}

#[cfg(feature = "window-c")]
impl Probe {
    pub fn measure(
        anchor: Anchor,
        hashes: &[TransactionHash],
        infos: &mut Vec<TransactionExecutionInfo>,
        initial_reads: StateMaps,
        owned: bool,
    ) -> Self {
        let clock = std::time::Instant::now();
        assert_eq!(hashes.len(), infos.len());
        assert_ne!(anchor.block_number, 0);
        let copy = if owned {
            Bound(Body::owned(anchor, hashes, std::mem::take(infos), initial_reads).unwrap())
        } else {
            let transactions = hashes.iter().zip(infos.iter()).map(|(hash, info)| {
                let bytes = serde_json::to_vec(info).unwrap();
                (hash.0, serde_json::from_slice(&bytes).unwrap())
            }).collect();
            Bound(Body { schema: SCHEMA.into(), anchor, transactions, initial_reads })
        };
        let retain_ns = clock.elapsed().as_nanos() as u64;
        let bytes = copy.encode().unwrap();
        let encode_ns = clock.elapsed().as_nanos() as u64 - retain_ns;
        Self { copy, bytes, owned, retain_ns, encode_ns }
    }

    pub fn reads(&self) -> &StateMaps {
        &self.copy.0.initial_reads
    }

    // Decode and verify after both timers. Randomized map order means that
    // equality of the wire bytes is neither required nor sufficient.
    pub fn verify(&mut self, anchor: Anchor, hashes: &[TransactionHash], infos: &mut Vec<TransactionExecutionInfo>) {
        let decoded = self.copy.check(&self.bytes).unwrap();
        if self.owned {
            // After both clocks have stopped, hand the originals back to
            // the differential checker. Keep the verified decode for staging.
            assert!(infos.is_empty());
            let original = std::mem::replace(&mut self.copy.0, decoded);
            *infos = original.transactions.into_iter().map(|(_, info)| info).collect();
        }
        let body = &self.copy.0;
        assert_eq!(body.schema, SCHEMA);
        assert_eq!(body.anchor, anchor);
        assert_eq!(body.transactions.len(), infos.len());
        assert_eq!(body.transactions.len(), hashes.len());
        for (i, (hash, info)) in body.transactions.iter().enumerate() {
            assert_eq!(*hash, hashes[i].0);
            assert_eq!(info, &infos[i], "lossy capture at transaction {i}");
        }
    }

    // Only an independently staged, matching shadow result can release
    // this C-origin body to the existing verified-anchor handshake.
    pub fn checked(self, shadow: Retained<Anchor>) -> Retained<Anchor> {
        assert_eq!(self.copy.0, shadow.body);
        Retained { identity: shadow.identity, body: self.copy.0 }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn retained() -> Retained<u64> {
        Retained {
            identity: 100,
            body: Body {
                schema: SCHEMA.into(),
                anchor: Anchor {
                    block_number: 18,
                    block_hash: Felt::from(111u64),
                    state_root: Felt::from(222u64),
                    parent_hash: Felt::from(333u64),
                    parent_state_root: Felt::from(444u64),
                },
                transactions: vec![
                    (Felt::ONE, Default::default()),
                    (Felt::TWO, Default::default()),
                ],
                initial_reads: StateMaps::default(),
            },
        }
    }

    #[test]
    fn consuming_records_preserves_order_and_refuses_truncation() {
        let expected = retained();
        let hashes = [TransactionHash(Felt::ONE), TransactionHash(Felt::TWO)];
        let anchor = expected.body.anchor;
        for n in [0, 1, 3] {
            let infos = (0..n).map(|_| TransactionExecutionInfo::default()).collect();
            assert!(Body::owned(anchor, &hashes, infos, StateMaps::default()).is_err());
        }
        let infos = vec![Default::default(), Default::default()];
        let body = Body::owned(anchor, &hashes, infos, StateMaps::default()).unwrap();
        assert_eq!(body, expected.body);
        let bound = Bound(body);
        assert_eq!(bound.check(&bound.encode().unwrap()).unwrap(), expected.body);
    }

    #[test]
    fn only_the_applied_candidate_can_publish() {
        let a = retained().body.anchor;
        let order = [Felt::ONE, Felt::TWO];
        assert!(retained().bind(&101, a, &order).is_err());
        assert!(retained().bind(&100, a, &order[..1]).is_err());
        assert!(retained().bind(&100, a, &[Felt::TWO, Felt::ONE]).is_err());
        for changed in [
            Anchor {
                block_number: 19,
                ..a
            },
            Anchor {
                block_hash: Felt::ZERO,
                ..a
            },
            Anchor {
                state_root: Felt::ZERO,
                ..a
            },
            Anchor {
                parent_hash: Felt::ZERO,
                ..a
            },
            Anchor {
                parent_state_root: Felt::ZERO,
                ..a
            },
        ] {
            assert!(retained().bind(&100, changed, &order).is_err());
        }
        let bound = retained().bind(&100, a, &order).unwrap();
        let bytes = bound.encode().unwrap();
        for length in [0, 7, 8, 39, 40, bytes.len() - 1] {
            assert!(bound.check(&bytes[..length]).is_err());
        }
        for i in [0, 8, 40, bytes.len() - 1] {
            let mut bad = bytes.clone();
            bad[i] ^= 1;
            assert!(bound.check(&bad).is_err());
        }
        let dir = std::env::temp_dir().join(format!(
            "bf-capture-{}-{}",
            std::process::id(),
            std::time::SystemTime::now()
                .duration_since(std::time::UNIX_EPOCH)
                .unwrap()
                .as_nanos()
        ));
        fs::create_dir(&dir).unwrap();
        let target = bound.publish(&dir).unwrap();
        assert_eq!(target, bound.publish(&dir).unwrap());
        let mut conflicting = retained();
        conflicting.body.initial_reads.nonces.insert(
            Felt::ONE.try_into().unwrap(),
            starknet_api::core::Nonce(Felt::ONE),
        );
        assert!(conflicting
            .bind(&100, a, &order)
            .unwrap()
            .publish(&dir)
            .is_err());
        bound.check(&fs::read(&target).unwrap()).unwrap();
        assert_eq!(fs::read_dir(&dir).unwrap().count(), 1);
        fs::remove_file(target).unwrap();
        fs::remove_dir(dir).unwrap();
    }
}
