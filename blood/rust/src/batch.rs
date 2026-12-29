//! Build SN_MAIN 0.14.4 images from authenticated Starknet JSON values.
//! A registry owns the lowered class prefix. Each batch supplies only its
//! parent and blocks, with no traces, receipts or intermediate state updates.
//! Authenticate classes and header hashes before constructing JSON values.
pub use super::document::parse;
use super::schema::{BUILTINS, HINTS, PRIME};
use serde_json::{Map, Value};
use std::{
    collections::{BTreeMap, BTreeSet},
    fmt::{self, Write},
};

const STRK: &str = "0x4718f5a0fc34cc1af16a1cdee98ffb20c31f5cd61d6ab07201858f4287c938d";
const GAS: [&str; 3] = ["l1_gas", "l2_gas", "l1_data_gas"];

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct InputError(pub &'static str);

impl fmt::Display for InputError {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        write!(f, "invalid Blood input ({})", self.0)
    }
}
impl std::error::Error for InputError {}
type Result<T> = std::result::Result<T, InputError>;

fn require(ok: bool, field: &'static str) -> Result<()> {
    if ok {
        Ok(())
    } else {
        Err(InputError(field))
    }
}
fn object(v: &Value) -> Result<&Map<String, Value>> {
    v.as_object().ok_or(InputError("object"))
}
fn fields(v: &Value, keys: &[&str], what: &'static str) -> Result<()> {
    let map = object(v)?;
    require(
        map.len() == keys.len() && keys.iter().all(|k| map.contains_key(*k)),
        what,
    )
}
fn list(v: &Value, min: usize, max: usize) -> Result<&[Value]> {
    let values = v.as_array().ok_or(InputError("array"))?;
    require((min..=max).contains(&values.len()), "array length")?;
    Ok(values)
}
fn number(v: &Value) -> Result<u64> {
    v.as_u64().ok_or(InputError("unsigned integer"))
}
fn text(v: &Value) -> Result<&str> {
    v.as_str().ok_or(InputError("hex string"))
}
fn canonical(x: &str) -> Result<&str> {
    require(
        (3..=PRIME.len()).contains(&x.len())
            && x.starts_with("0x")
            && (x.len() == 3 || x.as_bytes()[2] != b'0')
            && x.as_bytes()[2..]
                .iter()
                .all(|b| b.is_ascii_digit() || (b'a'..=b'f').contains(b))
            && (x.len(), x) < (PRIME.len(), PRIME),
        "noncanonical field element",
    )?;
    Ok(x)
}
fn felt(v: &Value) -> Result<&str> {
    canonical(text(v)?)
}
fn address(v: &Value) -> Result<&str> {
    let x = felt(v)?;
    require(
        x.len() < PRIME.len() || x.as_bytes()[2] < b'8',
        "Patricia key",
    )?;
    Ok(x)
}
fn bounded(v: &Value, max: u64) -> Result<u64> {
    let x = u64::from_str_radix(&felt(v)?[2..], 16).map_err(|_| InputError("integer range"))?;
    require(x <= max, "integer range")?;
    Ok(x)
}
fn reference(v: &Value) -> Result<u64> {
    fields(v, &["register", "offset"], "register reference")?;
    let off = v["offset"]
        .as_i64()
        .and_then(|x| i16::try_from(x).ok())
        .ok_or(InputError("offset"))?;
    let base = match text(&v["register"])? {
        "AP" => 0,
        "FP" => 65536,
        _ => return Err(InputError("register")),
    };
    Ok(base + (i64::from(off) + 32768) as u64)
}

// CASM permits signed immediates. Normalize the sign before encoding without
// relying on host-sized arithmetic for a full-width field element.
fn immediate(v: &Value) -> Result<String> {
    let raw = text(v)?;
    let x = raw.strip_prefix('-').unwrap_or(raw);
    let digits = x.strip_prefix("0x").ok_or(InputError("immediate"))?;
    require(
        !digits.is_empty() && digits.len() <= 63 && digits.bytes().all(|b| b.is_ascii_hexdigit()),
        "immediate",
    )?;
    let digits = digits.trim_start_matches('0');
    if digits.is_empty() {
        return Ok("0x0".into());
    }
    let value = format!("0x{}", digits.to_ascii_lowercase());
    canonical(&value)?;
    if !raw.starts_with('-') {
        return Ok(value);
    }
    let mut result = [b'0'; 63];
    let mut borrow = 0i32;
    let mut rhs = digits.chars().rev();
    for (i, p) in PRIME[2..].chars().rev().enumerate() {
        let delta = p.to_digit(16).unwrap() as i32
            - borrow
            - rhs.next().and_then(|c| c.to_digit(16)).unwrap_or(0) as i32;
        borrow = i32::from(delta < 0);
        result[62 - i] = b"0123456789abcdef"[(delta & 15) as usize];
    }
    let hex = std::str::from_utf8(&result)
        .unwrap()
        .trim_start_matches('0');
    Ok(format!("0x{hex}"))
}

#[derive(Default)]
struct Image(String);
impl Image {
    fn word(&mut self, word: impl fmt::LowerHex) {
        writeln!(self.0, "{word:#x}").unwrap();
    }
    fn hex(&mut self, x: &str) {
        self.0.push_str(x);
        self.0.push('\n');
    }
    fn operand(&mut self, v: &Value) -> Result<()> {
        if v.get("register").is_some() {
            self.word(reference(v)?);
            self.word(0);
            return Ok(());
        }
        require(object(v)?.len() == 1, "operand")?;
        if let Some(x) = v.get("Immediate") {
            self.word(2 << 16);
            self.hex(&immediate(x)?);
        } else if let Some(x) = v.get("Deref") {
            self.word((4 << 16) | reference(x)?);
            self.word(0);
        } else {
            let op = &v["BinOp"];
            fields(op, &["op", "a", "b"], "binary operand")?;
            require(
                op["op"] == "Add" && object(&op["b"])?.len() == 1,
                "binary operand",
            )?;
            let a = reference(&op["a"])?;
            if let Some(b) = op["b"].get("Deref") {
                self.word((8 << 16) | a);
                self.word(reference(b)?);
            } else {
                self.word((6 << 16) | a);
                self.hex(&immediate(&op["b"]["Immediate"])?);
            }
        }
        Ok(())
    }
    fn class(&mut self, c: &Value) -> Result<()> {
        for key in object(c)?.keys() {
            require(
                matches!(
                    key.as_str(),
                    "bytecode"
                        | "prime"
                        | "hints"
                        | "entry_points_by_type"
                        | "bytecode_segment_lengths"
                        | "compiler_version"
                ),
                "CASM fields",
            )?;
        }
        require(c["prime"] == PRIME, "CASM prime")?;
        let code = list(&c["bytecode"], 1, 1_000_000)?;
        self.word(code.len());
        for w in code {
            self.hex(felt(w)?);
        }
        let rows = list(&c["hints"], 0, 100_000)?;
        let mut count = 0;
        let mut previous = 0;
        for row in rows {
            list(row, 2, 2)?;
            let pc = number(&row[0])?;
            require(pc >= previous && pc < code.len() as u64, "hint position")?;
            previous = pc;
            count += list(&row[1], 0, 100_000 - count)?.len();
        }
        self.word(count);
        for row in rows {
            for hint in list(&row[1], 0, 100_000)? {
                let map = object(hint)?;
                require(map.len() == 1, "hint")?;
                let (kind, args) = map.iter().next().ok_or(InputError("hint"))?;
                let (id, (_, keys)) = HINTS
                    .iter()
                    .enumerate()
                    .find(|(_, (k, _))| k == kind)
                    .ok_or(InputError("unsupported hint"))?;
                fields(args, keys, "hint operands")?;
                self.word(number(&row[0])?);
                self.word(id);
                for k in *keys {
                    self.operand(&args[*k])?;
                }
            }
        }
        let groups = &c["entry_points_by_type"];
        let names = ["CONSTRUCTOR", "EXTERNAL", "L1_HANDLER"];
        fields(groups, &names, "entry point groups")?;
        let mut entries = 0;
        for k in names {
            entries += list(&groups[k], 0, 1024 - entries)?.len();
        }
        self.word(entries);
        for (category, k) in names.iter().enumerate() {
            for entry in list(&groups[*k], 0, 1024)? {
                fields(entry, &["selector", "offset", "builtins"], "entry point")?;
                let pc = number(&entry["offset"])?;
                require(pc < code.len() as u64, "entry point offset")?;
                self.word(category);
                self.hex(felt(&entry["selector"])?);
                self.word(pc);
                let kinds = list(&entry["builtins"], 0, 8)?;
                self.word(kinds.len());
                for k in kinds {
                    let name = text(k)?;
                    let (_, id) = BUILTINS
                        .iter()
                        .find(|(key, _)| *key == name)
                        .ok_or(InputError("builtin"))?;
                    self.word(id);
                }
            }
        }
        Ok(())
    }
}

/// Reuse the encoding of a trusted map from class hash to {version, class}.
/// The Blood VM decodes its own execution plans on each batch.
pub struct Registry {
    prefix: String,
    hashes: BTreeSet<String>,
}
impl Registry {
    pub fn prepare(classes: &Value) -> Result<Self> {
        let map = object(classes)?;
        require((1..=512).contains(&map.len()), "class count")?;
        let mut hashes = map.keys().collect::<Vec<_>>();
        hashes.sort_unstable_by_key(|h| (h.len(), *h));
        let mut image = Image::default();
        image.word(0x534e5637);
        image.hex(STRK);
        image.word(map.len());
        for hash in hashes {
            require(canonical(hash)? != "0x0", "class hash")?;
            let row = &classes[hash];
            fields(row, &["version", "class"], "class")?;
            let version = list(&row["version"], 3, 3)?;
            let triple = [
                number(&version[0])?,
                number(&version[1])?,
                number(&version[2])?,
            ];
            image.hex(hash);
            image.word(u8::from(triple >= [1, 7, 0]));
            image.class(&row["class"])?;
        }
        Ok(Self {
            prefix: image.0,
            hashes: map.keys().cloned().collect(),
        })
    }

    /// Encode an authenticated SN_MAIN parent and its consecutive Invoke V3
    /// blocks. All values are in the format of stack/modern/chain.py.
    pub fn encode(&self, parent: &Value, blocks: &[Value]) -> Result<Vec<u8>> {
        fields(parent, &["height", "hash", "history", "reads"], "parent")?;
        let mut height = number(&parent["height"])?;
        require(
            height >= 9 && (1..=1024).contains(&blocks.len()),
            "batch bounds",
        )?;
        let source = object(&parent["history"])?;
        require(source.len() == 10, "history length")?;
        let mut history = BTreeMap::new();
        for h in height - 9..=height {
            let hash = felt(
                source
                    .get(&h.to_string())
                    .ok_or(InputError("missing history"))?,
            )?;
            require(hash != "0x0", "history hash")?;
            history.insert(h, hash);
        }
        require(history[&height] == felt(&parent["hash"])?, "parent hash")?;
        let mut nonces = BTreeMap::new();
        let mut bindings = BTreeMap::new();
        let mut slots = BTreeMap::new();
        for row in list(&parent["reads"], 0, 49152)? {
            list(row, 4, 4)?;
            let a = address(&row[1])?;
            let key = address(&row[2])?;
            let value = felt(&row[3])?;
            let fresh = match text(&row[0])? {
                "H" if key == "0x0" => {
                    require(
                        value == "0x0" || self.hashes.contains(value),
                        "missing class",
                    )?;
                    bindings.insert(a, value).is_none()
                }
                "N" if key == "0x0" => nonces
                    .insert((a.len(), a), bounded(&row[3], u64::MAX)?)
                    .is_none(),
                "S" => slots.insert((a, key), value).is_none(),
                _ => return Err(InputError("opening type")),
            };
            require(fresh, "duplicate opening")?;
        }
        require(
            bindings.len() <= 8192 && nonces.len() <= 8192 && slots.len() <= 32768,
            "opening count",
        )?;
        require(
            bindings.get(STRK).is_some_and(|x| *x != "0x0"),
            "missing STRK",
        )?;
        let counter = *slots
            .get(&("0x2", "0x0"))
            .ok_or(InputError("alias counter"))?;
        let counter = if counter == "0x0" { "0x80" } else { counter };
        require(
            (counter.len(), counter) >= (4, "0x80")
                && (counter.len() < 65 || counter.as_bytes()[2] < b'8'),
            "alias counter range",
        )?;
        let mut taken = BTreeSet::new();
        for (&(a, k), &v) in &slots {
            if a == "0x2" && k != "0x0" && v != "0x0" {
                require(
                    (v.len(), v) >= (4, "0x80")
                        && (v.len(), v) < (counter.len(), counter)
                        && taken.insert(v),
                    "alias",
                )?;
            }
        }
        let mut image = Image(self.prefix.clone());
        image.word(nonces.len());
        for (&(_, a), &nonce) in &nonces {
            image.hex(a);
            image.word(nonce);
        }
        image.word(blocks.len());
        let mut timestamp = 0;
        for (i, block) in blocks.iter().enumerate() {
            fields(
                block,
                &[
                    "block_number",
                    "block_hash",
                    "parent_hash",
                    "timestamp",
                    "sequencer_address",
                    "starknet_version",
                    "l1_da_mode",
                    "transaction_count",
                    "transactions",
                    "l1_gas_price",
                    "l2_gas_price",
                    "l1_data_gas_price",
                ],
                "header fields",
            )?;
            require(
                block["starknet_version"] == "0.14.4" && block["l1_da_mode"] == "BLOB",
                "unsupported block profile",
            )?;
            require(
                felt(&block["parent_hash"])? == history[&height],
                "parent continuity",
            )?;
            height = height.checked_add(1).ok_or(InputError("block height"))?;
            require(
                number(&block["block_number"])? == height
                    && number(&block["timestamp"])? >= timestamp,
                "block order",
            )?;
            timestamp = number(&block["timestamp"])?;
            let hash = felt(&block["block_hash"])?;
            require(hash != "0x0", "block hash")?;
            let delayed = format!("{:#x}", height - 10);
            require(
                slots.get(&("0x1", &delayed)).is_none_or(|x| *x == "0x0"),
                "occupied delayed hash",
            )?;
            let sequencer = address(&block["sequencer_address"])?;
            let mut prices = [0u64; 3];
            for (n, k) in GAS.iter().enumerate() {
                let price = &block[format!("{k}_price")];
                fields(price, &["price_in_fri"], "gas price")?;
                prices[n] = bounded(&price["price_in_fri"], i64::MAX as u64)?;
                require(prices[n] != 0, "zero gas price")?;
            }
            let txs = list(&block["transactions"], 1, 1024)?;
            require(
                txs.len() as u64 == number(&block["transaction_count"])?,
                "transaction count",
            )?;
            if i == 0 {
                image.word(bindings.len());
                for (a, h) in &bindings {
                    image.hex(a);
                    image.hex(h);
                }
            } else {
                image.word(0);
            }
            image.word(txs.len());
            for (j, tx) in txs.iter().enumerate() {
                fields(
                    tx,
                    &[
                        "type",
                        "version",
                        "sender_address",
                        "nonce",
                        "tip",
                        "signature",
                        "calldata",
                        "nonce_data_availability_mode",
                        "fee_data_availability_mode",
                        "paymaster_data",
                        "account_deployment_data",
                        "resource_bounds",
                    ],
                    "transaction fields",
                )?;
                require(
                    tx["type"] == "INVOKE"
                        && tx["version"] == "0x3"
                        && tx["nonce_data_availability_mode"] == "L1"
                        && tx["fee_data_availability_mode"] == "L1",
                    "unsupported transaction profile",
                )?;
                list(&tx["account_deployment_data"], 0, 0)?;
                list(&tx["paymaster_data"], 0, 0)?;
                let sender = address(&tx["sender_address"])?;
                let previous = nonces
                    .get_mut(&(sender.len(), sender))
                    .ok_or(InputError("missing sender"))?;
                require(
                    *previous == bounded(&tx["nonce"], u64::MAX - 1)?,
                    "sender nonce",
                )?;
                image.word(height);
                image.word(timestamp);
                image.hex(sequencer);
                for price in prices {
                    image.word(price);
                }
                image.hex(sender);
                image.word(*previous);
                image.word(bounded(&tx["tip"], i64::MAX as u64)?);
                let bounds = &tx["resource_bounds"];
                fields(bounds, &GAS, "resource bounds")?;
                for k in GAS {
                    fields(&bounds[k], &["max_amount", "max_price_per_unit"], "bound")?;
                    image.word(bounded(&bounds[k]["max_amount"], u32::MAX.into())?);
                    image.word(bounded(&bounds[k]["max_price_per_unit"], i64::MAX as u64)?);
                }
                for k in ["signature", "calldata"] {
                    let data = list(&tx[k], 0, 4096)?;
                    image.word(data.len());
                    for x in data {
                        image.hex(felt(x)?);
                    }
                }
                image.word(*previous);
                *previous += 1;
                if i == 0 && j == 0 {
                    image.word(slots.len());
                    for (&(a, k), &v) in &slots {
                        image.hex(a);
                        image.hex(k);
                        image.hex(v);
                    }
                } else {
                    image.word(0);
                }
                image.hex(history[&(height - 10)]);
            }
            history.insert(height, hash);
        }
        Ok(image.0.into_bytes())
    }
}

/// Build a complete image from the portable JSON projection in one call.
pub fn encode(document: &Value) -> Result<Vec<u8>> {
    fields(
        document,
        &["chain_id", "parent", "classes", "blocks"],
        "chain fields",
    )?;
    require(document["chain_id"] == "SN_MAIN", "chain id")?;
    Registry::prepare(&document["classes"])?
        .encode(&document["parent"], list(&document["blocks"], 1, 1024)?)
}

#[cfg(test)]
mod tests {
    use super::*;
    use serde_json::json;

    #[test]
    fn canonical_and_signed() {
        assert!(canonical(PRIME).is_err());
        for bad in ["0x", "0x00", "0xA", "1", "0x-1", "0xé"] {
            assert!(canonical(bad).is_err());
        }
        assert_eq!(
            immediate(&json!("-0x1")).unwrap(),
            format!("{}0", &PRIME[..64])
        );
        assert_eq!(immediate(&json!("-0x0")).unwrap(), "0x0");
        assert_eq!(immediate(&json!("0x0A")).unwrap(), "0xa");
    }

    #[test]
    fn bounded_operands() {
        let mut out = Image::default();
        out.operand(&json!({"BinOp":{"op":"Add","a":{"register":"FP","offset":-1},"b":{"Immediate":"0x2"}}})).unwrap();
        assert_eq!(out.0, "0x77fff\n0x2\n");
        assert!(out
            .operand(&json!({"register":"AP","offset":32768}))
            .is_err());
        assert!(out.operand(&json!({"Immediate":"0x1","Deref":{}})).is_err());
    }
}
