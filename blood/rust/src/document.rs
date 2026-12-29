//! Keep duplicate names visible until the complete portable projection
//! has been parsed. Value's default map implementation keeps the last one.
use serde::{
    de::{Error, MapAccess, SeqAccess, Visitor},
    Deserialize, Deserializer,
};
use serde_json::{Map, Value};
use std::fmt;

struct Unique(Value);
struct Json;

impl<'de> Deserialize<'de> for Unique {
    fn deserialize<D: Deserializer<'de>>(d: D) -> Result<Self, D::Error> {
        d.deserialize_any(Json).map(Unique)
    }
}

impl<'de> Visitor<'de> for Json {
    type Value = Value;

    fn expecting(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        f.write_str("JSON with unique names and integer numeric fields")
    }

    fn visit_map<A: MapAccess<'de>>(self, mut fields: A) -> Result<Value, A::Error> {
        let mut out = Map::new();
        while let Some(key) = fields.next_key::<String>()? {
            if out.contains_key(&key) {
                return Err(A::Error::custom("duplicate JSON field"));
            }
            out.insert(key, fields.next_value::<Unique>()?.0);
        }
        Ok(Value::Object(out))
    }

    fn visit_seq<A: SeqAccess<'de>>(self, mut items: A) -> Result<Value, A::Error> {
        let mut out = Vec::new();
        while let Some(item) = items.next_element::<Unique>()? {
            out.push(item.0);
        }
        Ok(Value::Array(out))
    }

    fn visit_str<E>(self, s: &str) -> Result<Value, E> {
        Ok(s.into())
    }
    fn visit_string<E>(self, s: String) -> Result<Value, E> {
        Ok(s.into())
    }
    fn visit_u64<E>(self, n: u64) -> Result<Value, E> {
        Ok(n.into())
    }
    fn visit_i64<E>(self, n: i64) -> Result<Value, E> {
        Ok(n.into())
    }
    fn visit_bool<E>(self, b: bool) -> Result<Value, E> {
        Ok(b.into())
    }
    fn visit_unit<E>(self) -> Result<Value, E> {
        Ok(Value::Null)
    }
}

/// Parse the portable projection, rejecting duplicate fields at every
/// depth, trailing documents and floating point numbers. This does not
/// authenticate a document. Apply input size limits before calling.
pub fn parse(bytes: &[u8]) -> Result<Value, serde_json::Error> {
    serde_json::from_slice::<Unique>(bytes).map(|u| u.0)
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn rejects_ambiguous_input_before_projection() {
        for text in [
            r#"{"chain_id":"other","chain_id":"SN_MAIN"}"#,
            r#"{"a":[{"nonce":"0x2","\u006eonce":"0x1"}]}"#,
            r#"{"value":1.0}"#,
            r#"{"value":18446744073709551616}"#,
            r#"{} {}"#,
        ] {
            assert!(parse(text.as_bytes()).is_err());
        }
        let doc = parse(br#"[{"n":-1},{"n":18446744073709551615}]"#).unwrap();
        assert_eq!(doc[0]["n"], -1);
        assert_eq!(doc[1]["n"], u64::MAX);
    }
}
