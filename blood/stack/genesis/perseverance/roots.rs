//! Genesis predates the modern commitment format. Rebuild the historical
//! Patricia roots from Rust execution results, outside the timed interval.
use super::{felt, CallInfo, Felt, Pedersen, StarkHash, StateMaps, Value};
use std::collections::{BTreeMap, HashMap};

type Leaves = BTreeMap<Felt, Felt>;

#[derive(Default)]
pub struct Roots {
    storage: BTreeMap<Felt, Leaves>,
    classes: Leaves,
    hashes: HashMap<(Felt, Felt), Felt>,
    pub root: Felt,
    pub block_hash: Felt,
}

impl Roots {
    fn pair(&mut self, a: Felt, b: Felt) -> Felt {
        *self
            .hashes
            .entry((a, b))
            .or_insert_with(|| Pedersen::hash(&a, &b))
    }

    fn walk(&mut self, leaves: &[([bool; 256], Felt)], start: usize) -> Felt {
        if leaves.is_empty() {
            return Felt::ZERO;
        }
        if start == 256 {
            assert_eq!(leaves.len(), 1);
            return leaves[0].1;
        }
        // Sorted leaves share exactly the common prefix of their end keys.
        let first = &leaves[0].0;
        let last = &leaves.last().unwrap().0;
        let mut path = Felt::ZERO;
        let mut end = start;
        while end < 256 && first[end] == last[end] {
            path = path + path + Felt::from(first[end] as u64);
            end += 1;
        }
        if end > start {
            let child = self.walk(leaves, end);
            return self.pair(child, path) + Felt::from(end - start);
        }
        let split = leaves.partition_point(|(key, _)| !key[start]);
        let left = self.walk(&leaves[..split], start + 1);
        let right = self.walk(&leaves[split..], start + 1);
        self.pair(left, right)
    }

    fn root_of(&mut self, leaves: &Leaves, height: usize) -> Felt {
        let keys: Vec<_> = leaves
            .iter()
            .filter(|(_, v)| **v != Felt::ZERO)
            .map(|(k, v)| {
                assert!(k.bits() <= height);
                (k.to_bits_be(), *v)
            })
            .collect();
        self.walk(&keys, 256 - height)
    }

    pub fn check(
        &mut self,
        height: usize,
        record: &Value,
        diff: &StateMaps,
        txs: &[(Felt, CallInfo)],
    ) {
        let block = &record["block"];
        let update = &record["update"];
        let zero = Felt::ZERO;
        assert_eq!(self.block_hash, felt(&block["parent_hash"]));
        assert_eq!(self.root, felt(&update["old_root"]));
        for (address, class) in &diff.class_hashes {
            self.classes.insert((*address).into(), class.0);
        }
        for ((address, key), value) in &diff.storage {
            let address = Felt::from(*address);
            assert!(self.classes.contains_key(&address));
            self.storage
                .entry(address)
                .or_default()
                .insert((*key).into(), *value);
        }
        let mut accounts = Leaves::new();
        for (address, class) in self.classes.clone() {
            let cells = self.storage.remove(&address).unwrap_or_default();
            let stored = self.root_of(&cells, 251);
            self.storage.insert(address, cells);
            let base = self.pair(class, stored);
            let nonce = self.pair(base, zero);
            accounts.insert(address, self.pair(nonce, zero));
        }
        self.root = self.root_of(&accounts, 251);
        assert_eq!(self.root, felt(&block["new_root"]));
        assert_eq!(self.root, felt(&update["new_root"]));
        let signature = Pedersen::hash_array(&[]);
        let leaves = txs
            .iter()
            .enumerate()
            .map(|(i, (hash, _))| (Felt::from(i), self.pair(*hash, signature)))
            .collect();
        let commitment = self.root_of(&leaves, 64);
        assert_eq!(commitment, felt(&block["transaction_commitment"]));
        self.block_hash = Pedersen::hash_array(&[
            Felt::from(height),
            self.root,
            zero,
            zero,
            Felt::from(txs.len()),
            commitment,
            zero,
            zero,
            zero,
            zero,
            Felt::from_bytes_be_slice(b"SN_MAIN"),
            self.block_hash,
        ]);
        assert_eq!(self.block_hash, felt(&block["block_hash"]));
        assert_eq!(self.block_hash, felt(&update["block_hash"]));
    }
}
