//! What the oracle needs besides the published crates. The `testing` feature of
//! blockifier has the same, and a long list of other packages.
use blockifier::{
    execution::contract_class::RunnableCompiledClass,
    state::{
        cached_state::{CommitmentStateDiff, StateMaps, StorageEntry},
        errors::StateError,
        state_api::{StateReader, StateResult},
    },
};
use starknet_api::{
    contract_class::compiled_class_hash::{HashVersion, HashableCompiledClass},
    core::{ClassHash, CompiledClassHash, ContractAddress, Nonce},
    state::StorageKey,
};
use starknet_types_core::felt::Felt;
use std::collections::HashMap;

/// A state in memory. What it does not have is zero.
#[derive(Clone, Debug, Default)]
pub struct DictStateReader {
    pub compiled_hashes: HashMap<ClassHash, CompiledClassHash>,
    pub storage_view: HashMap<StorageEntry, Felt>,
    pub address_to_nonce: HashMap<ContractAddress, Nonce>,
    pub address_to_class_hash: HashMap<ContractAddress, ClassHash>,
    pub class_hash_to_class: HashMap<ClassHash, RunnableCompiledClass>,
}

impl StateReader for DictStateReader {
    fn get_storage_at(&self, contract: ContractAddress, key: StorageKey) -> StateResult<Felt> {
        Ok(self
            .storage_view
            .get(&(contract, key))
            .copied()
            .unwrap_or_default())
    }
    fn get_nonce_at(&self, contract: ContractAddress) -> StateResult<Nonce> {
        Ok(self
            .address_to_nonce
            .get(&contract)
            .copied()
            .unwrap_or_default())
    }
    fn get_class_hash_at(&self, contract: ContractAddress) -> StateResult<ClassHash> {
        Ok(self
            .address_to_class_hash
            .get(&contract)
            .copied()
            .unwrap_or_default())
    }
    fn get_compiled_class(&self, hash: ClassHash) -> StateResult<RunnableCompiledClass> {
        let class = self.class_hash_to_class.get(&hash).cloned();
        class.ok_or(StateError::UndeclaredClassHash(hash))
    }
    fn get_compiled_class_hash(&self, hash: ClassHash) -> StateResult<CompiledClassHash> {
        Ok(self.compiled_hashes.get(&hash).copied().unwrap_or_default())
    }
    fn get_compiled_class_hash_v2(
        &self,
        _: ClassHash,
        class: &RunnableCompiledClass,
    ) -> StateResult<CompiledClassHash> {
        match class {
            RunnableCompiledClass::V1(casm) => Ok(casm.hash(&HashVersion::V2)),
            _ => panic!("only Cairo 1 classes have this hash"),
        }
    }
}

/// The leaves of a block diff.
pub fn leaves(diff: CommitmentStateDiff) -> StateMaps {
    StateMaps {
        class_hashes: diff.address_to_class_hash.into_iter().collect(),
        nonces: diff.address_to_nonce.into_iter().collect(),
        compiled_class_hashes: diff.class_hash_to_compiled_class_hash.into_iter().collect(),
        storage: diff
            .storage_updates
            .into_iter()
            .flat_map(|(at, slots)| {
                slots
                    .into_iter()
                    .map(move |(key, value)| ((at, key), value))
            })
            .collect(),
        declared_contracts: Default::default(),
    }
}
