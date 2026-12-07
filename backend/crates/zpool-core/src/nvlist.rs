use std::ffi::{CStr, c_char};
use std::fmt;
use std::ptr;

use schemars::JsonSchema;
use serde::de::{MapAccess, SeqAccess, Visitor};
use serde::ser::{SerializeMap, SerializeSeq};
use serde::{Deserialize, Deserializer, Serialize, Serializer};
use zpool_sys::{
    boolean_t, data_type_t, hrtime_t, nvlist_free, nvlist_next_nvpair, nvlist_t, nvlist_unpack,
    nvpair_name, nvpair_t, nvpair_type, nvpair_value_boolean_array, nvpair_value_boolean_value,
    nvpair_value_byte, nvpair_value_byte_array, nvpair_value_double, nvpair_value_hrtime,
    nvpair_value_int8, nvpair_value_int8_array, nvpair_value_int16, nvpair_value_int16_array,
    nvpair_value_int32, nvpair_value_int32_array, nvpair_value_int64, nvpair_value_int64_array,
    nvpair_value_nvlist, nvpair_value_nvlist_array, nvpair_value_string, nvpair_value_string_array,
    nvpair_value_uint8, nvpair_value_uint8_array, nvpair_value_uint16, nvpair_value_uint16_array,
    nvpair_value_uint32, nvpair_value_uint32_array, nvpair_value_uint64, nvpair_value_uint64_array,
    uchar_t, uint_t,
};

const MAX_NVLIST_DEPTH: usize = 32;

/// Ordered, strongly-typed representation of an OpenZFS `nvlist_t`.
///
/// Serializes as a JSON object preserving insertion order, with 64-bit integers
/// encoded as decimal strings so JavaScript/TypeScript callers never lose precision.
#[derive(Debug, Clone, Default, PartialEq)]
pub struct NvList(pub Vec<(String, NvValue)>);

/// Strongly-typed value stored in an [`NvList`].
#[derive(Debug, Clone, PartialEq)]
pub enum NvValue {
    Bool(bool),
    Byte(u8),
    Int8(i8),
    Uint8(u8),
    Int16(i16),
    Uint16(u16),
    Int32(i32),
    Uint32(u32),
    Int64(i64),
    Uint64(u64),
    HrTime(i64),
    Double(f64),
    String(String),
    NvList(NvList),
    BoolArray(Vec<bool>),
    ByteArray(Vec<u8>),
    Int8Array(Vec<i8>),
    Uint8Array(Vec<u8>),
    Int16Array(Vec<i16>),
    Uint16Array(Vec<u16>),
    Int32Array(Vec<i32>),
    Uint32Array(Vec<u32>),
    Int64Array(Vec<i64>),
    Uint64Array(Vec<u64>),
    StringArray(Vec<String>),
    NvListArray(Vec<NvList>),
    Null,
}

/// RAII wrapper around a caller-owned `*mut nvlist_t` allocated by `libnvpair` / `libzpool`.
pub(crate) struct OwnedNvList {
    ptr: *mut nvlist_t,
}

impl OwnedNvList {
    pub unsafe fn from_raw(ptr: *mut nvlist_t) -> Option<Self> {
        if ptr.is_null() {
            None
        } else {
            Some(Self { ptr })
        }
    }

    pub fn unpack(bytes: &[u8]) -> Result<Self, i32> {
        let mut ptr: *mut nvlist_t = ptr::null_mut();
        // SAFETY: `nvlist_unpack` only reads `bytes[..len]` despite its historical `char *` C signature.
        let rc = unsafe {
            nvlist_unpack(
                bytes.as_ptr().cast::<c_char>().cast_mut(),
                bytes.len(),
                &mut ptr,
                0,
            )
        };
        if rc != 0 || ptr.is_null() {
            if !ptr.is_null() {
                unsafe { nvlist_free(ptr) };
            }
            return Err(if rc != 0 { rc } else { 22 });
        }
        Ok(Self { ptr })
    }

    pub fn to_nvlist(&self) -> NvList {
        // SAFETY: `self.ptr` is a valid non-null `nvlist_t *` owned by `self`.
        unsafe { NvList::from_raw_ptr(self.ptr) }
    }
}

impl Drop for OwnedNvList {
    fn drop(&mut self) {
        if !self.ptr.is_null() {
            unsafe { nvlist_free(self.ptr) };
            self.ptr = ptr::null_mut();
        }
    }
}

impl NvList {
    pub fn new() -> Self {
        Self(Vec::new())
    }

    pub fn is_empty(&self) -> bool {
        self.0.is_empty()
    }

    pub fn len(&self) -> usize {
        self.0.len()
    }

    pub fn iter(&self) -> impl Iterator<Item = &(String, NvValue)> {
        self.0.iter()
    }

    pub fn keys(&self) -> impl Iterator<Item = &str> {
        self.0.iter().map(|(k, _)| k.as_str())
    }

    pub fn get(&self, key: &str) -> Option<&NvValue> {
        self.0
            .iter()
            .find_map(|(k, v)| if k == key { Some(v) } else { None })
    }

    /// Return a string representation for string or 64-bit integer entries
    /// (matching the JSON wire convention where 64-bit integers are decimal strings).
    pub fn get_str(&self, key: &str) -> Option<String> {
        match self.get(key)? {
            NvValue::String(s) => Some(s.clone()),
            NvValue::Uint64(v) => Some(v.to_string()),
            NvValue::Int64(v) | NvValue::HrTime(v) => Some(v.to_string()),
            _ => None,
        }
    }

    pub fn get_u64(&self, key: &str) -> Option<u64> {
        match self.get(key)? {
            NvValue::Uint64(v) => Some(*v),
            NvValue::String(s) => s.parse().ok(),
            _ => None,
        }
    }

    pub fn get_nvlist(&self, key: &str) -> Option<&NvList> {
        match self.get(key)? {
            NvValue::NvList(sub) => Some(sub),
            _ => None,
        }
    }

    /// Walk a borrowed `nvlist_t *` directly via `libnvpair` without any intermediate
    /// string formatting or JSON parsing.
    ///
    /// # Safety
    /// `nvl` must be either null or a valid, live `nvlist_t *`.
    pub(crate) unsafe fn from_raw_ptr(nvl: *mut nvlist_t) -> Self {
        unsafe { Self::from_raw_depth(nvl, 0) }
    }

    unsafe fn from_raw_depth(nvl: *mut nvlist_t, depth: usize) -> Self {
        if nvl.is_null() || depth >= MAX_NVLIST_DEPTH {
            return Self::new();
        }

        let mut entries = Vec::new();
        let mut elem: *mut nvpair_t = ptr::null_mut();

        loop {
            elem = unsafe { nvlist_next_nvpair(nvl, elem.cast_const()) };
            if elem.is_null() {
                break;
            }

            let name_ptr = unsafe { nvpair_name(elem.cast_const()) };
            let name = if name_ptr.is_null() {
                String::new()
            } else {
                unsafe { CStr::from_ptr(name_ptr) }
                    .to_string_lossy()
                    .into_owned()
            };

            let dtype = unsafe { nvpair_type(elem.cast_const()) };
            let value = unsafe { read_nvpair_value(elem, dtype, depth) };
            entries.push((name, value));
        }

        Self(entries)
    }
}

unsafe fn read_nvpair_value(elem: *mut nvpair_t, dtype: data_type_t, depth: usize) -> NvValue {
    let celem = elem.cast_const();
    match dtype {
        data_type_t::DATA_TYPE_BOOLEAN => NvValue::Bool(true),
        data_type_t::DATA_TYPE_BOOLEAN_VALUE => {
            let mut v: boolean_t = 0;
            let _ = unsafe { nvpair_value_boolean_value(celem, &mut v) };
            NvValue::Bool(v != 0)
        }
        data_type_t::DATA_TYPE_BYTE => {
            let mut v: uchar_t = 0;
            let _ = unsafe { nvpair_value_byte(celem, &mut v) };
            NvValue::Byte(v)
        }
        data_type_t::DATA_TYPE_INT8 => {
            let mut v: i8 = 0;
            let _ = unsafe { nvpair_value_int8(celem, &mut v) };
            NvValue::Int8(v)
        }
        data_type_t::DATA_TYPE_UINT8 => {
            let mut v: u8 = 0;
            let _ = unsafe { nvpair_value_uint8(celem, &mut v) };
            NvValue::Uint8(v)
        }
        data_type_t::DATA_TYPE_INT16 => {
            let mut v: i16 = 0;
            let _ = unsafe { nvpair_value_int16(celem, &mut v) };
            NvValue::Int16(v)
        }
        data_type_t::DATA_TYPE_UINT16 => {
            let mut v: u16 = 0;
            let _ = unsafe { nvpair_value_uint16(celem, &mut v) };
            NvValue::Uint16(v)
        }
        data_type_t::DATA_TYPE_INT32 => {
            let mut v: i32 = 0;
            let _ = unsafe { nvpair_value_int32(celem, &mut v) };
            NvValue::Int32(v)
        }
        data_type_t::DATA_TYPE_UINT32 => {
            let mut v: u32 = 0;
            let _ = unsafe { nvpair_value_uint32(celem, &mut v) };
            NvValue::Uint32(v)
        }
        data_type_t::DATA_TYPE_INT64 => {
            let mut v: i64 = 0;
            let _ = unsafe { nvpair_value_int64(celem, &mut v) };
            NvValue::Int64(v)
        }
        data_type_t::DATA_TYPE_UINT64 => {
            let mut v: u64 = 0;
            let _ = unsafe { nvpair_value_uint64(celem, &mut v) };
            NvValue::Uint64(v)
        }
        data_type_t::DATA_TYPE_HRTIME => {
            let mut v: hrtime_t = 0;
            let _ = unsafe { nvpair_value_hrtime(elem, &mut v) };
            NvValue::HrTime(v)
        }
        data_type_t::DATA_TYPE_DOUBLE => {
            let mut v: f64 = 0.0;
            let _ = unsafe { nvpair_value_double(celem, &mut v) };
            NvValue::Double(v)
        }
        data_type_t::DATA_TYPE_STRING => {
            let mut s_ptr: *const c_char = ptr::null();
            let _ = unsafe { nvpair_value_string(celem, &mut s_ptr) };
            let s = if s_ptr.is_null() {
                String::new()
            } else {
                unsafe { CStr::from_ptr(s_ptr) }
                    .to_string_lossy()
                    .into_owned()
            };
            NvValue::String(s)
        }
        data_type_t::DATA_TYPE_NVLIST => {
            let mut sub: *mut nvlist_t = ptr::null_mut();
            let _ = unsafe { nvpair_value_nvlist(elem, &mut sub) };
            if sub.is_null() {
                NvValue::Null
            } else {
                NvValue::NvList(unsafe { NvList::from_raw_depth(sub, depth + 1) })
            }
        }
        data_type_t::DATA_TYPE_NVLIST_ARRAY => {
            let mut arr: *mut *mut nvlist_t = ptr::null_mut();
            let mut count: uint_t = 0;
            let _ = unsafe { nvpair_value_nvlist_array(elem, &mut arr, &mut count) };
            let slice = unsafe { raw_slice(arr, count) };
            let items = slice
                .iter()
                .map(|&p| unsafe { NvList::from_raw_depth(p, depth + 1) })
                .collect();
            NvValue::NvListArray(items)
        }
        data_type_t::DATA_TYPE_STRING_ARRAY => {
            let mut arr: *mut *const c_char = ptr::null_mut();
            let mut count: uint_t = 0;
            let _ = unsafe { nvpair_value_string_array(elem, &mut arr, &mut count) };
            let slice = unsafe { raw_slice(arr, count) };
            let items = slice
                .iter()
                .map(|&p| {
                    if p.is_null() {
                        String::new()
                    } else {
                        unsafe { CStr::from_ptr(p) }.to_string_lossy().into_owned()
                    }
                })
                .collect();
            NvValue::StringArray(items)
        }
        data_type_t::DATA_TYPE_UINT64_ARRAY => {
            let mut arr: *mut u64 = ptr::null_mut();
            let mut count: uint_t = 0;
            let _ = unsafe { nvpair_value_uint64_array(elem, &mut arr, &mut count) };
            NvValue::Uint64Array(unsafe { raw_slice(arr, count) }.to_vec())
        }
        data_type_t::DATA_TYPE_INT64_ARRAY => {
            let mut arr: *mut i64 = ptr::null_mut();
            let mut count: uint_t = 0;
            let _ = unsafe { nvpair_value_int64_array(elem, &mut arr, &mut count) };
            NvValue::Int64Array(unsafe { raw_slice(arr, count) }.to_vec())
        }
        data_type_t::DATA_TYPE_UINT32_ARRAY => {
            let mut arr: *mut u32 = ptr::null_mut();
            let mut count: uint_t = 0;
            let _ = unsafe { nvpair_value_uint32_array(elem, &mut arr, &mut count) };
            NvValue::Uint32Array(unsafe { raw_slice(arr, count) }.to_vec())
        }
        data_type_t::DATA_TYPE_INT32_ARRAY => {
            let mut arr: *mut i32 = ptr::null_mut();
            let mut count: uint_t = 0;
            let _ = unsafe { nvpair_value_int32_array(elem, &mut arr, &mut count) };
            NvValue::Int32Array(unsafe { raw_slice(arr, count) }.to_vec())
        }
        data_type_t::DATA_TYPE_UINT16_ARRAY => {
            let mut arr: *mut u16 = ptr::null_mut();
            let mut count: uint_t = 0;
            let _ = unsafe { nvpair_value_uint16_array(elem, &mut arr, &mut count) };
            NvValue::Uint16Array(unsafe { raw_slice(arr, count) }.to_vec())
        }
        data_type_t::DATA_TYPE_INT16_ARRAY => {
            let mut arr: *mut i16 = ptr::null_mut();
            let mut count: uint_t = 0;
            let _ = unsafe { nvpair_value_int16_array(elem, &mut arr, &mut count) };
            NvValue::Int16Array(unsafe { raw_slice(arr, count) }.to_vec())
        }
        data_type_t::DATA_TYPE_UINT8_ARRAY => {
            let mut arr: *mut u8 = ptr::null_mut();
            let mut count: uint_t = 0;
            let _ = unsafe { nvpair_value_uint8_array(elem, &mut arr, &mut count) };
            NvValue::Uint8Array(unsafe { raw_slice(arr, count) }.to_vec())
        }
        data_type_t::DATA_TYPE_INT8_ARRAY => {
            let mut arr: *mut i8 = ptr::null_mut();
            let mut count: uint_t = 0;
            let _ = unsafe { nvpair_value_int8_array(elem, &mut arr, &mut count) };
            NvValue::Int8Array(unsafe { raw_slice(arr, count) }.to_vec())
        }
        data_type_t::DATA_TYPE_BYTE_ARRAY => {
            let mut arr: *mut uchar_t = ptr::null_mut();
            let mut count: uint_t = 0;
            let _ = unsafe { nvpair_value_byte_array(elem, &mut arr, &mut count) };
            NvValue::ByteArray(unsafe { raw_slice(arr, count) }.to_vec())
        }
        data_type_t::DATA_TYPE_BOOLEAN_ARRAY => {
            let mut arr: *mut boolean_t = ptr::null_mut();
            let mut count: uint_t = 0;
            let _ = unsafe { nvpair_value_boolean_array(elem, &mut arr, &mut count) };
            let items = unsafe { raw_slice(arr, count) }
                .iter()
                .map(|&b| b != 0)
                .collect();
            NvValue::BoolArray(items)
        }
        _ => NvValue::Null,
    }
}

unsafe fn raw_slice<'a, T>(ptr: *mut T, count: uint_t) -> &'a [T] {
    if ptr.is_null() || count == 0 {
        &[]
    } else {
        unsafe { std::slice::from_raw_parts(ptr.cast_const(), count as usize) }
    }
}

/* ---- Serde & OpenAPI JsonSchema ---- */

pub fn any_json_schema(_gen: &mut schemars::r#gen::SchemaGenerator) -> schemars::schema::Schema {
    schemars::schema::Schema::Bool(true)
}

impl JsonSchema for NvList {
    fn is_referenceable() -> bool {
        false
    }

    fn schema_name() -> String {
        "AnyValue".to_owned()
    }

    fn json_schema(_gen: &mut schemars::r#gen::SchemaGenerator) -> schemars::schema::Schema {
        schemars::schema::Schema::Bool(true)
    }
}

impl Serialize for NvList {
    fn serialize<S: Serializer>(&self, serializer: S) -> Result<S::Ok, S::Error> {
        let mut map = serializer.serialize_map(Some(self.0.len()))?;
        for (k, v) in &self.0 {
            map.serialize_entry(k, v)?;
        }
        map.end()
    }
}

struct DecimalStr<T>(T);

impl<T: fmt::Display> Serialize for DecimalStr<T> {
    fn serialize<S: Serializer>(&self, serializer: S) -> Result<S::Ok, S::Error> {
        serializer.collect_str(&self.0)
    }
}

impl Serialize for NvValue {
    fn serialize<S: Serializer>(&self, serializer: S) -> Result<S::Ok, S::Error> {
        match self {
            NvValue::Bool(v) => serializer.serialize_bool(*v),
            NvValue::Byte(v) | NvValue::Uint8(v) => serializer.serialize_u8(*v),
            NvValue::Int8(v) => serializer.serialize_i8(*v),
            NvValue::Int16(v) => serializer.serialize_i16(*v),
            NvValue::Uint16(v) => serializer.serialize_u16(*v),
            NvValue::Int32(v) => serializer.serialize_i32(*v),
            NvValue::Uint32(v) => serializer.serialize_u32(*v),
            NvValue::Int64(v) | NvValue::HrTime(v) => serializer.collect_str(v),
            NvValue::Uint64(v) => serializer.collect_str(v),
            NvValue::Double(v) => serializer.serialize_f64(*v),
            NvValue::String(s) => serializer.serialize_str(s),
            NvValue::NvList(nvl) => nvl.serialize(serializer),
            NvValue::BoolArray(arr) => arr.serialize(serializer),
            NvValue::ByteArray(arr) | NvValue::Uint8Array(arr) => arr.serialize(serializer),
            NvValue::Int8Array(arr) => arr.serialize(serializer),
            NvValue::Int16Array(arr) => arr.serialize(serializer),
            NvValue::Uint16Array(arr) => arr.serialize(serializer),
            NvValue::Int32Array(arr) => arr.serialize(serializer),
            NvValue::Uint32Array(arr) => arr.serialize(serializer),
            NvValue::Int64Array(arr) => {
                let mut seq = serializer.serialize_seq(Some(arr.len()))?;
                for &v in arr {
                    seq.serialize_element(&DecimalStr(v))?;
                }
                seq.end()
            }
            NvValue::Uint64Array(arr) => {
                let mut seq = serializer.serialize_seq(Some(arr.len()))?;
                for &v in arr {
                    seq.serialize_element(&DecimalStr(v))?;
                }
                seq.end()
            }
            NvValue::StringArray(arr) => arr.serialize(serializer),
            NvValue::NvListArray(arr) => arr.serialize(serializer),
            NvValue::Null => serializer.serialize_none(),
        }
    }
}

impl<'de> Deserialize<'de> for NvList {
    fn deserialize<D: Deserializer<'de>>(deserializer: D) -> Result<Self, D::Error> {
        struct NvListVisitor;

        impl<'de> Visitor<'de> for NvListVisitor {
            type Value = NvList;

            fn expecting(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
                f.write_str("a map representing an nvlist")
            }

            fn visit_map<M: MapAccess<'de>>(self, mut access: M) -> Result<Self::Value, M::Error> {
                let mut entries = Vec::with_capacity(access.size_hint().unwrap_or(0));
                while let Some((k, v)) = access.next_entry::<String, NvValue>()? {
                    entries.push((k, v));
                }
                Ok(NvList(entries))
            }
        }

        deserializer.deserialize_map(NvListVisitor)
    }
}

impl<'de> Deserialize<'de> for NvValue {
    fn deserialize<D: Deserializer<'de>>(deserializer: D) -> Result<Self, D::Error> {
        struct NvValueVisitor;

        impl<'de> Visitor<'de> for NvValueVisitor {
            type Value = NvValue;

            fn expecting(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
                f.write_str("any JSON-compatible nvlist value")
            }

            fn visit_bool<E>(self, v: bool) -> Result<Self::Value, E> {
                Ok(NvValue::Bool(v))
            }

            fn visit_i64<E>(self, v: i64) -> Result<Self::Value, E> {
                if let Ok(i32_v) = i32::try_from(v) {
                    Ok(NvValue::Int32(i32_v))
                } else {
                    Ok(NvValue::Int64(v))
                }
            }

            fn visit_u64<E>(self, v: u64) -> Result<Self::Value, E> {
                if let Ok(u32_v) = u32::try_from(v) {
                    Ok(NvValue::Uint32(u32_v))
                } else {
                    Ok(NvValue::Uint64(v))
                }
            }

            fn visit_f64<E>(self, v: f64) -> Result<Self::Value, E> {
                Ok(NvValue::Double(v))
            }

            fn visit_str<E>(self, v: &str) -> Result<Self::Value, E> {
                Ok(NvValue::String(v.to_owned()))
            }

            fn visit_string<E>(self, v: String) -> Result<Self::Value, E> {
                Ok(NvValue::String(v))
            }

            fn visit_none<E>(self) -> Result<Self::Value, E> {
                Ok(NvValue::Null)
            }

            fn visit_unit<E>(self) -> Result<Self::Value, E> {
                Ok(NvValue::Null)
            }

            fn visit_seq<A: SeqAccess<'de>>(self, mut seq: A) -> Result<Self::Value, A::Error> {
                let mut elems: Vec<NvValue> = Vec::with_capacity(seq.size_hint().unwrap_or(0));
                while let Some(item) = seq.next_element::<NvValue>()? {
                    elems.push(item);
                }
                if elems.is_empty() {
                    return Ok(NvValue::StringArray(Vec::new()));
                }
                if elems.iter().all(|e| matches!(e, NvValue::NvList(_))) {
                    return Ok(NvValue::NvListArray(
                        elems
                            .into_iter()
                            .map(|e| match e {
                                NvValue::NvList(n) => n,
                                _ => unreachable!(),
                            })
                            .collect(),
                    ));
                }
                if elems.iter().all(|e| matches!(e, NvValue::String(_))) {
                    return Ok(NvValue::StringArray(
                        elems
                            .into_iter()
                            .map(|e| match e {
                                NvValue::String(s) => s,
                                _ => unreachable!(),
                            })
                            .collect(),
                    ));
                }
                if elems.iter().all(|e| matches!(e, NvValue::Bool(_))) {
                    return Ok(NvValue::BoolArray(
                        elems
                            .into_iter()
                            .map(|e| match e {
                                NvValue::Bool(b) => b,
                                _ => unreachable!(),
                            })
                            .collect(),
                    ));
                }
                if elems.iter().all(|e| matches!(e, NvValue::Uint32(_))) {
                    return Ok(NvValue::Uint32Array(
                        elems
                            .into_iter()
                            .map(|e| match e {
                                NvValue::Uint32(n) => n,
                                _ => unreachable!(),
                            })
                            .collect(),
                    ));
                }
                if elems
                    .iter()
                    .all(|e| matches!(e, NvValue::Int32(_) | NvValue::Uint32(_)))
                {
                    return Ok(NvValue::Int64Array(
                        elems
                            .into_iter()
                            .map(|e| match e {
                                NvValue::Int32(n) => i64::from(n),
                                NvValue::Uint32(n) => i64::from(n),
                                _ => unreachable!(),
                            })
                            .collect(),
                    ));
                }
                Ok(NvValue::StringArray(
                    elems.into_iter().map(|e| format!("{e:?}")).collect(),
                ))
            }

            fn visit_map<M: MapAccess<'de>>(self, mut access: M) -> Result<Self::Value, M::Error> {
                let mut entries = Vec::with_capacity(access.size_hint().unwrap_or(0));
                while let Some((k, v)) = access.next_entry::<String, NvValue>()? {
                    entries.push((k, v));
                }
                Ok(NvValue::NvList(NvList(entries)))
            }
        }

        deserializer.deserialize_any(NvValueVisitor)
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn nvlist_serializes_u64_as_decimal_strings_and_roundtrips() {
        let nvl = NvList(vec![
            ("version".into(), NvValue::Uint64(5000)),
            ("name".into(), NvValue::String("test-pool".into())),
            ("active".into(), NvValue::Bool(true)),
            ("ashift".into(), NvValue::Uint32(12)),
            (
                "txg_list".into(),
                NvValue::Uint64Array(vec![1, 18446744073709551615]),
            ),
            (
                "features_for_read".into(),
                NvValue::NvList(NvList(vec![(
                    "com.delphix:embedded_data".into(),
                    NvValue::Bool(true),
                )])),
            ),
        ]);

        let json = serde_json::to_string(&nvl).expect("should serialize");
        let parsed: serde_json::Value = serde_json::from_str(&json).expect("valid JSON");

        assert_eq!(parsed["version"], "5000");
        assert_eq!(parsed["name"], "test-pool");
        assert_eq!(parsed["active"], true);
        assert_eq!(parsed["ashift"], 12);
        assert_eq!(
            parsed["txg_list"],
            serde_json::json!(["1", "18446744073709551615"])
        );
        assert_eq!(
            parsed["features_for_read"]["com.delphix:embedded_data"],
            true
        );

        let roundtrip: NvList = serde_json::from_str(&json).expect("should deserialize");
        assert_eq!(roundtrip.get_str("name").as_deref(), Some("test-pool"));
        assert_eq!(roundtrip.get_u64("version"), Some(5000));
        assert!(roundtrip.get_nvlist("features_for_read").is_some());
    }
}
