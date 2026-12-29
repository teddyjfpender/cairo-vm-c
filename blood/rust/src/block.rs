//! Assemble the storage, nonce and class updates a host would apply after
//! checking commitments. All execution, metering and aliasing run in Blood.
use crate::{batch::Registry, Error, Executor, Receipt};
use serde_json::Value;
use std::collections::BTreeMap;

/// Keys are canonical hex strings. Storage keys are (contract, slot).
/// Changes that cancel out within a block are omitted.
#[derive(Debug, Default, PartialEq, Eq)]
pub struct StateDiff {
    pub nonces: BTreeMap<String, u64>,
    pub classes: BTreeMap<String, String>,
    pub storage: BTreeMap<(String, String), String>,
}

#[derive(Debug, PartialEq, Eq)]
pub struct ExecutedBlock {
    pub height: u64,
    pub receipts: Vec<Receipt>,
    pub diff: StateDiff,
}

impl Executor {
    /// Execute the complete portable JSON projection in one call. The
    /// host must supply an authenticated document and enforce input limits.
    pub fn execute_document(&mut self, input: &[u8]) -> Result<Vec<ExecutedBlock>, Error> {
        let mut doc = crate::batch::parse(input).map_err(Error::InvalidDocument)?;
        let image = crate::batch::encode(&doc).map_err(Error::Input)?;
        // CASM dominates the document and has already been lowered.
        // Release its JSON tree before the VM allocates its class plans.
        drop(doc["classes"].take());
        let blocks = doc["blocks"]
            .as_array()
            .ok_or(Error::Inconsistent("blocks"))?;
        let executed = self.execute(&image)?;
        drop(image);
        assemble(&doc["parent"], blocks, executed)
    }

    /// Execute an authenticated batch on its supplied parent. A bad tail
    /// rejects the whole batch. No host state is modified. The returned
    /// diffs include delayed block hashes and final alias assignments.
    pub fn execute_blocks(
        &mut self,
        registry: &Registry,
        parent: &Value,
        blocks: &[Value],
    ) -> Result<Vec<ExecutedBlock>, Error> {
        let image = registry.encode(parent, blocks).map_err(Error::Input)?;
        let executed = self.execute(&image)?;
        drop(image);
        assemble(parent, blocks, executed)
    }
}

fn assemble(
    parent: &Value,
    blocks: &[Value],
    executed: Vec<Vec<Receipt>>,
) -> Result<Vec<ExecutedBlock>, Error> {
    if blocks.len() != executed.len() {
        return Err(Error::Inconsistent("block count"));
    }
    let mut storage = BTreeMap::new();
    // Registry::encode already checked each row's arity, kind and field bounds.
    for row in parent["reads"]
        .as_array()
        .ok_or(Error::Inconsistent("parent"))?
    {
        if row[0] == "S" {
            let field = |i: usize| {
                row[i]
                    .as_str()
                    .map(str::to_owned)
                    .ok_or(Error::Inconsistent("storage opening"))
            };
            storage.insert((field(1)?, field(2)?), field(3)?);
        }
    }
    let mut results = Vec::with_capacity(blocks.len());
    for (block, receipts) in blocks.iter().zip(executed) {
        let height = block["block_number"]
            .as_u64()
            .ok_or(Error::Inconsistent("height"))?;
        let inputs = block["transactions"]
            .as_array()
            .ok_or(Error::Inconsistent("transactions"))?;
        if inputs.len() != receipts.len() || inputs.is_empty() {
            return Err(Error::Inconsistent("receipt count"));
        }
        let mut diff = StateDiff::default();
        for (i, (tx, receipt)) in inputs.iter().zip(&receipts).enumerate() {
            if receipt.height != height || receipt.aliases.is_some() != (i + 1 == receipts.len()) {
                return Err(Error::Inconsistent("receipt boundary"));
            }
            let sender = tx["sender_address"]
                .as_str()
                .ok_or(Error::Inconsistent("sender"))?;
            let nonce = tx["nonce"]
                .as_str()
                .and_then(|n| n.strip_prefix("0x"))
                .and_then(|n| u64::from_str_radix(n, 16).ok())
                .and_then(|n| n.checked_add(1));
            if nonce != Some(receipt.nonce) {
                return Err(Error::Inconsistent("nonce"));
            }
            diff.nonces.insert(sender.to_owned(), receipt.nonce);
            for (address, hash) in &receipt.deployed {
                if diff.classes.insert(address.clone(), hash.clone()).is_some() {
                    return Err(Error::Inconsistent("duplicate deployment"));
                }
            }
            for (address, key, value) in &receipt.writes {
                diff.storage
                    .insert((address.clone(), key.clone()), value.clone());
            }
            if let Some(edits) = &receipt.aliases {
                for (key, value) in edits {
                    diff.storage
                        .insert(("0x2".to_owned(), key.clone()), value.clone());
                }
            }
        }
        diff.storage.retain(|key, v| storage.get(key) != Some(v));
        storage.extend(diff.storage.clone());
        results.push(ExecutedBlock {
            height,
            receipts,
            diff,
        });
    }
    Ok(results)
}

#[cfg(test)]
mod tests {
    use super::*;
    use serde_json::json;

    fn receipt(nonce: u64, value: &str) -> Receipt {
        serde_json::from_value(json!({
            "height":10, "hash":"0x8", "nonce":nonce, "fee":1, "l2":0, "data":0,
            "steps":1, "ec_op":0, "holes":0, "syscalls":1, "reverted":false,
            "events":[], "calls":[], "writes":[["0x80","0x1",value]],
            "deployed":[], "failure":[]
        }))
        .unwrap()
    }

    #[test]
    fn coalesces_repeated_sender_and_retains_system_edits() {
        let parent = json!({"reads":[["S","0x80","0x1","0x0"]]});
        let blocks = [
            json!({"block_number":10,"transactions":[{"sender_address":"0x80","nonce":"0x0"},
            {"sender_address":"0x80","nonce":"0x1"}]}),
        ];
        let mut tail = receipt(2, "0x0");
        tail.aliases = Some(vec![("0x11".into(), "0x80".into())]);
        let out = assemble(&parent, &blocks, vec![vec![receipt(1, "0x5"), tail]]).unwrap();
        assert_eq!(out[0].diff.nonces["0x80"], 2);
        assert_eq!(out[0].diff.storage.len(), 1);
        assert_eq!(out[0].diff.storage[&("0x2".into(), "0x11".into())], "0x80");
        assert!(matches!(
            assemble(
                &parent,
                &blocks,
                vec![vec![receipt(1, "0x5"), receipt(2, "0x0")]]
            ),
            Err(Error::Inconsistent(_))
        ));
        assert!(matches!(
            assemble(&parent, &blocks, vec![vec![receipt(1, "0x5")]]),
            Err(Error::Inconsistent(_))
        ));
    }
}
