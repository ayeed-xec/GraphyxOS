// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

//! C++ vtable patching, following the six kxld rules in
//! `Docs/design/w2d/design-kernel-collection.md` section 2.5. The caller
//! supplies the parent and child tables; this module performs the decisions
//! and reports every rebinding so the caller can update its relocation ledger.
//! The rules are pinned by the unit tests here; wiring into the collection
//! builder lands with C++ kext metadata.

#![allow(dead_code)]

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct VTableEntry {
    pub symbol: String,
    pub defined: bool,
}

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct VTable {
    pub name: String,
    pub entries: Vec<VTableEntry>,
}

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Patch {
    pub index: usize,
    pub from: String,
    pub to: String,
}

fn is_pure_virtual(name: &str) -> bool {
    name == "___cxa_pure_virtual"
        || name == "__cxa_pure_virtual"
        || name.ends_with("___cxa_pure_virtual")
}

fn is_pad_slot(name: &str) -> bool {
    name.contains("_RESERVED")
}

/// The prefix owned by the class of a vtable symbol: `__ZTV4Base` ->
/// `__ZN4Base`, `_ZTVN3Foo3BarE` -> `_ZNN3Foo3BarE`? The nested form maps to
/// the mangled class prefix `_ZN3Foo3Bar`.
pub fn function_prefix(vtable_name: &str) -> Option<String> {
    for (vtable_prefix, function_prefix) in [("__ZTV", "__ZN"), ("_ZTV", "_ZN")] {
        if let Some(rest) = vtable_name.strip_prefix(vtable_prefix) {
            if let Some(inner) = rest
                .strip_prefix('N')
                .and_then(|inner| inner.strip_suffix('E'))
            {
                return Some(format!("{function_prefix}{inner}"));
            }
            return Some(format!("{function_prefix}{rest}"));
        }
    }
    None
}

fn demangle_hint(name: &str) -> &str {
    name
}

/// Applies rules 1-6 for one child table against an already patched parent.
/// Returns the entries rebound by rule 6, or the exact kxld error for a rule
/// 4 or rule 5 failure.
pub fn patch_child(
    child: &mut VTable,
    parent: &VTable,
    strict: bool,
) -> Result<Vec<Patch>, String> {
    if child.entries.len() < parent.entries.len() {
        return Err(format!(
            "vtable '{}' has {} entries, fewer than its super class vtable '{}' ({}); malformed vtable",
            child.name,
            child.entries.len(),
            parent.name,
            parent.entries.len()
        ));
    }
    let class_prefix = function_prefix(&child.name);
    let mut patches = Vec::new();
    for index in 0..parent.entries.len() {
        let child_entry = &child.entries[index];
        let parent_entry = &parent.entries[index];
        // 1. A locally defined entry is kept.
        if child_entry.defined {
            continue;
        }
        // 2. A pure virtual entry is kept.
        if is_pure_virtual(&child_entry.symbol) {
            continue;
        }
        // 3. The same symbol name as the parent entry is kept.
        if child_entry.symbol == parent_entry.symbol {
            continue;
        }
        // 4. A parent pad slot the child no longer matches means stale headers.
        if is_pad_slot(&parent_entry.symbol) {
            return Err(format!(
                "The super class vtable '{}' for vtable '{}' is out of date. Make sure your kext has been built against the correct headers.",
                demangle_hint(&parent.name),
                demangle_hint(&child.name)
            ));
        }
        // 5. Under strict patching, a declared-but-unimplemented own method is refused.
        if strict && !child_entry.defined {
            if let Some(prefix) = &class_prefix {
                if child_entry.symbol.starts_with(prefix) {
                    return Err(format!(
                        "The {} is unpatchable because its class declares the method '{}' without providing an implementation.",
                        demangle_hint(&child.name),
                        demangle_hint(&child_entry.symbol)
                    ));
                }
            }
        }
        // 6. Otherwise rebind the child entry to the parent's symbol.
        patches.push(Patch {
            index,
            from: child_entry.symbol.clone(),
            to: parent_entry.symbol.clone(),
        });
        child.entries[index].symbol = parent_entry.symbol.clone();
        child.entries[index].defined = parent_entry.defined;
    }
    Ok(patches)
}

#[cfg(test)]
mod tests {
    use super::*;

    fn entry(name: &str, defined: bool) -> VTableEntry {
        VTableEntry {
            symbol: name.to_string(),
            defined,
        }
    }

    fn table(name: &str, entries: &[(&str, bool)]) -> VTable {
        VTable {
            name: name.to_string(),
            entries: entries
                .iter()
                .map(|(symbol, defined)| entry(symbol, *defined))
                .collect(),
        }
    }

    #[test]
    fn rule_1_keeps_locally_defined_entries() {
        let parent = table("__ZTV4Base", &[("__ZN4Base3fooEv", false)]);
        let mut child = table("__ZTV7Derived", &[("__ZN7Derived3fooEv", true)]);
        let patches = patch_child(&mut child, &parent, true).unwrap();
        assert!(patches.is_empty());
        assert_eq!(child.entries[0].symbol, "__ZN7Derived3fooEv");
    }

    #[test]
    fn rule_2_keeps_pure_virtual_entries() {
        let parent = table("__ZTV4Base", &[("__ZN4Base3fooEv", false)]);
        let mut child = table("__ZTV7Derived", &[("___cxa_pure_virtual", false)]);
        let patches = patch_child(&mut child, &parent, true).unwrap();
        assert!(patches.is_empty());
        assert_eq!(child.entries[0].symbol, "___cxa_pure_virtual");
    }

    #[test]
    fn rule_3_keeps_matching_names() {
        let parent = table("__ZTV4Base", &[("__ZN4Base3fooEv", false)]);
        let mut child = table("__ZTV7Derived", &[("__ZN4Base3fooEv", false)]);
        let patches = patch_child(&mut child, &parent, true).unwrap();
        assert!(patches.is_empty());
    }

    #[test]
    fn rule_4_refuses_a_stale_parent_pad_slot() {
        let parent = table("__ZTV4Base", &[("__ZN4Base8_RESERVEDEv", false)]);
        let mut child = table("__ZTV7Derived", &[("__ZN4Base3fooEv", false)]);
        let error = patch_child(&mut child, &parent, true).unwrap_err();
        assert_eq!(
            error,
            "The super class vtable '__ZTV4Base' for vtable '__ZTV7Derived' is out of date. Make sure your kext has been built against the correct headers."
        );
    }

    #[test]
    fn rule_5_refuses_declared_but_unimplemented_own_method() {
        let parent = table("__ZTV4Base", &[("__ZN4Base3fooEv", false)]);
        let mut child = table("__ZTV7Derived", &[("__ZN7Derived3barEv", false)]);
        let error = patch_child(&mut child, &parent, true).unwrap_err();
        assert_eq!(
            error,
            "The __ZTV7Derived is unpatchable because its class declares the method '__ZN7Derived3barEv' without providing an implementation."
        );
    }

    #[test]
    fn rule_6_rebinds_an_inherited_slot() {
        let parent = table("__ZTV4Base", &[("__ZN4Base3fooEv", true)]);
        let mut child = table("__ZTV7Derived", &[("__ZN7Derived3fooEv", false)]);
        let patches = patch_child(&mut child, &parent, false).unwrap();
        assert_eq!(patches.len(), 1);
        assert_eq!(patches[0].index, 0);
        assert_eq!(patches[0].to, "__ZN4Base3fooEv");
        assert_eq!(child.entries[0].symbol, "__ZN4Base3fooEv");
        assert!(child.entries[0].defined);
    }

    #[test]
    fn nested_class_prefix_is_derived_for_rule_5() {
        assert_eq!(
            function_prefix("__ZTVN3Foo3BarE").as_deref(),
            Some("__ZN3Foo3Bar")
        );
        assert_eq!(function_prefix("_ZTV4Base").as_deref(), Some("_ZN4Base"));
        assert_eq!(function_prefix("_ZTS4Base"), None);
    }
}
