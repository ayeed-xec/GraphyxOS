// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors
use std::collections::BTreeMap;

const FENCES: &[(&str, &[&str])] = &[
    ("bootloader", &[]),
    ("kernel", &[]),
    ("foundation", &["kernel"]),
    ("frameworks", &["foundation"]),
    ("server", &["frameworks", "foundation"]),
    ("apps", &["frameworks", "foundation", "server"]),
    ("commands", &["frameworks", "foundation", "server"]),
    ("compat", &["kernel"]),
    ("build-toolchain", &[]),
    (
        "test",
        &[
            "bootloader",
            "kernel",
            "foundation",
            "frameworks",
            "server",
            "apps",
            "commands",
            "compat",
            "build-toolchain",
        ],
    ),
];

pub fn is_layer(name: &str) -> bool {
    FENCES.iter().any(|(l, _)| *l == name)
}

pub fn each_layer(f: impl FnMut(&'static str)) {
    FENCES.iter().map(|(l, _)| *l).for_each(f);
}

fn may_depend(from: &str, to: &str) -> bool {
    FENCES
        .iter()
        .find(|(l, _)| *l == from)
        .map(|(_, allowed)| to == from || allowed.contains(&to))
        .unwrap_or(false)
}

/// A framework, command or server compiles against SDK headers installed by the
/// kernel (`sys/_types`, Mach) from a header-only component (ADR-182, ADR-190,
/// ADR-200, ADR-251). Kernel code and libraries stay fenced.
fn header_dependency(
    from_layer: &str,
    dep_layer: &str,
    dep_kind: &str,
    dep_compiles: bool,
    dep_has_libs: bool,
    dep_has_install_list: bool,
) -> bool {
    (from_layer == "frameworks" || from_layer == "commands" || from_layer == "server")
        && dep_layer == "kernel"
        && dep_kind == "data"
        && !dep_compiles
        && !dep_has_libs
        && dep_has_install_list
}

fn edge_allowed(m: &crate::manifest::Manifest, dep_m: &crate::manifest::Manifest) -> bool {
    may_depend(&m.layer, &dep_m.layer)
        || header_dependency(
            &m.layer,
            &dep_m.layer,
            &dep_m.kind,
            !dep_m.sources.is_empty(),
            !dep_m.exports.libs.is_empty(),
            !dep_m.install_list.is_empty(),
        )
}

pub fn resolve(
    manifests: &BTreeMap<String, crate::manifest::Manifest>,
) -> Result<BTreeMap<String, Vec<String>>, String> {
    let mut graph = BTreeMap::new();
    for m in manifests.values() {
        for dep in &m.deps.internal {
            let Some(dep_m) = manifests.get(dep) else {
                return Err(format!(
                    "error: E-DEP-UNKNOWN: {} declares dependency '{}' but no manifest defines it",
                    m.name, dep
                ));
            };
            if !edge_allowed(m, dep_m) {
                return Err(format!(
                    "error: E-LAYER: {} -> {} (private) violates layer rules\n       {} may not depend on {} layer\n       (02-architecture.md, layer table)",
                    m.name, dep, m.layer, dep_m.layer
                ));
            }
        }
        for dep in &m.deps.upward {
            if !manifests.contains_key(dep) {
                return Err(format!(
                    "error: E-DEP-UNKNOWN: {} declares upward dependency '{}' but no manifest defines it",
                    m.name, dep
                ));
            }
        }
        for dep in &m.deps.runtime {
            if !manifests.contains_key(dep) {
                return Err(format!(
                    "error: E-DEP-UNKNOWN: {} declares runtime dependency '{}' but no manifest defines it",
                    m.name, dep
                ));
            }
        }
        graph.insert(m.name.clone(), m.deps.internal.clone());
    }
    // A runtime dependency orders nothing, so it joins the graph only for the
    // upward rule below.
    let mut needs = graph.clone();
    for m in manifests.values() {
        if let Some(deps) = needs.get_mut(&m.name) {
            deps.extend(m.deps.runtime.iter().cloned());
        }
    }
    let mut state = BTreeMap::new();
    for comp in graph.keys() {
        visit(comp, &graph, &mut state)?;
    }
    for m in manifests.values() {
        for up in &m.deps.upward {
            if *up == m.name {
                return Err(format!(
                    "error: E-DEP-UPWARD: {} declares itself as an upward dependency",
                    m.name
                ));
            }
            if !reaches(&needs, up, &m.name) {
                return Err(format!(
                    "error: E-DEP-UPWARD: {} links {up} upward, but {up} does not depend on {}; \
                     an upward link goes to a component that depends on this one (S01)",
                    m.name, m.name
                ));
            }
        }
    }
    Ok(graph)
}

/// Whether `from` depends on `to` through the edges of `graph`.
fn reaches(graph: &BTreeMap<String, Vec<String>>, from: &str, to: &str) -> bool {
    let mut seen = std::collections::BTreeSet::new();
    let mut stack = vec![from];
    while let Some(comp) = stack.pop() {
        for dep in &graph[comp] {
            if dep == to {
                return true;
            }
            if seen.insert(dep.as_str()) {
                stack.push(dep);
            }
        }
    }
    false
}

pub fn rejected_edges(
    manifests: &BTreeMap<String, crate::manifest::Manifest>,
) -> Vec<(String, String)> {
    let mut rejected = Vec::new();
    for m in manifests.values() {
        for dep in &m.deps.internal {
            if let Some(dep_m) = manifests.get(dep) {
                if !edge_allowed(m, dep_m) {
                    rejected.push((m.name.clone(), dep.clone()));
                }
            }
        }
    }
    rejected
}

fn visit(
    comp: &str,
    graph: &BTreeMap<String, Vec<String>>,
    state: &mut BTreeMap<String, u8>,
) -> Result<(), String> {
    match state.get(comp) {
        Some(2) => return Ok(()),
        Some(1) => return Err(format!("error: E-CYCLE: dependency cycle through '{comp}'")),
        _ => {}
    }
    state.insert(comp.to_string(), 1);
    for dep in &graph[comp] {
        visit(dep, graph, state)?;
    }
    state.insert(comp.to_string(), 2);
    Ok(())
}

pub fn closure(
    graph: &BTreeMap<String, Vec<String>>,
    selected: &std::collections::BTreeSet<String>,
    order: &mut Vec<String>,
) -> Result<(), String> {
    let mut state = BTreeMap::new();
    for comp in selected {
        emit(comp, graph, &mut state, order)?;
    }
    Ok(())
}

fn emit(
    comp: &str,
    graph: &BTreeMap<String, Vec<String>>,
    state: &mut BTreeMap<String, u8>,
    order: &mut Vec<String>,
) -> Result<(), String> {
    match state.get(comp).copied().unwrap_or(0) {
        2 => return Ok(()),
        1 => return Err(format!("error: E-CYCLE: dependency cycle through '{comp}'")),
        _ => {}
    }
    state.insert(comp.to_string(), 1);
    for dep in &graph[comp] {
        emit(dep, graph, state, order)?;
    }
    state.insert(comp.to_string(), 2);
    order.push(comp.to_string());
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn allowed_edges_follow_the_layer_table() {
        assert!(may_depend("apps", "foundation"));
        assert!(may_depend("apps", "frameworks"));
        assert!(may_depend("apps", "server"));
        assert!(may_depend("frameworks", "foundation"));
        assert!(may_depend("foundation", "kernel"));
        assert!(may_depend("server", "foundation"));
        assert!(may_depend("server", "frameworks"));
        assert!(may_depend("compat", "kernel"));
    }

    #[test]
    fn upward_edges_are_rejected() {
        assert!(!may_depend("foundation", "frameworks"));
        assert!(!may_depend("frameworks", "apps"));
        assert!(!may_depend("apps", "kernel"));
        assert!(!may_depend("apps", "compat"));
        assert!(!may_depend("server", "kernel"));
        assert!(!may_depend("kernel", "foundation"));
        assert!(!may_depend("compat", "foundation"));
    }

    #[test]
    fn frameworks_may_depend_on_kernel_header_only_components() {
        assert!(header_dependency(
            "frameworks",
            "kernel",
            "data",
            false,
            false,
            true
        ));
        assert!(!header_dependency(
            "frameworks",
            "kernel",
            "data",
            true,
            false,
            true
        ));
        assert!(!header_dependency(
            "frameworks",
            "kernel",
            "data",
            false,
            true,
            true
        ));
        assert!(!header_dependency(
            "frameworks",
            "kernel",
            "dylib",
            false,
            false,
            true
        ));
        assert!(!header_dependency(
            "frameworks",
            "kernel",
            "data",
            false,
            false,
            false
        ));
        assert!(!header_dependency(
            "apps", "kernel", "data", false, false, true
        ));
    }

    #[test]
    fn commands_may_depend_on_kernel_header_only_components() {
        assert!(header_dependency(
            "commands", "kernel", "data", false, false, true
        ));
        assert!(!header_dependency(
            "commands", "kernel", "data", true, false, true
        ));
        assert!(!header_dependency(
            "commands", "kernel", "dylib", false, false, true
        ));
    }

    #[test]
    fn servers_may_depend_on_kernel_header_only_components() {
        assert!(header_dependency(
            "server", "kernel", "data", false, false, true
        ));
        assert!(!header_dependency(
            "server", "kernel", "data", true, false, true
        ));
        assert!(!header_dependency(
            "server", "kernel", "dylib", false, false, true
        ));
        assert!(!header_dependency(
            "server", "kernel", "data", false, true, true
        ));
        assert!(!header_dependency(
            "server", "kernel", "data", false, false, false
        ));
    }

    #[test]
    fn unknown_layers_depend_on_nothing() {
        assert!(!may_depend("no-such-layer", "kernel"));
        assert!(!may_depend("kernel", "no-such-layer"));
    }

    #[test]
    fn same_layer_edges_are_allowed() {
        for (layer, _) in FENCES {
            assert!(may_depend(layer, layer), "{layer} must depend on itself");
        }
    }

    #[test]
    fn all_ten_layers_are_declared() {
        assert_eq!(FENCES.len(), 10);
        for (layer, _) in FENCES {
            assert!(is_layer(layer));
        }
    }

    #[test]
    fn test_layer_may_depend_on_any_layer() {
        for (layer, _) in FENCES {
            assert!(may_depend("test", layer), "test must depend on {layer}");
        }
        for (layer, _) in FENCES {
            if *layer != "test" {
                assert!(
                    !may_depend(layer, "test"),
                    "{layer} must not depend on test"
                );
            }
        }
    }

    #[test]
    fn build_toolchain_is_fenced_to_itself() {
        assert!(may_depend("build-toolchain", "build-toolchain"));
        assert!(!may_depend("build-toolchain", "foundation"));
        assert!(!may_depend("apps", "build-toolchain"));
    }

    fn manifest(name: &str, layer: &str, internal: &[&str]) -> crate::manifest::Manifest {
        let deps: Vec<String> = internal.iter().map(|dep| format!("\"{dep}\"")).collect();
        let text = format!(
            "name = \"{name}\"\nlayer = \"{layer}\"\nkind = \"dylib\"\nlicense = \"BSD-2-Clause\"\nstate = \"working\"\nsources = []\ndeps.internal = [{}]\n",
            deps.join(", ")
        );
        toml::from_str(&text).expect("minimal manifest")
    }

    /// S01: an upward link goes to a component that depends on this one,
    /// directly or through others.
    #[test]
    fn an_upward_link_needs_a_dependent_target() {
        let with_upward = |name: &str, internal: &[&str], upward: &str| {
            let mut m = manifest(name, "foundation", internal);
            m.deps.upward = vec![upward.to_string()];
            m
        };
        let graph = |ms: Vec<crate::manifest::Manifest>| {
            let map: BTreeMap<String, _> = ms.into_iter().map(|m| (m.name.clone(), m)).collect();
            resolve(&map)
        };
        graph(vec![
            with_upward("lo", &[], "top"),
            manifest("mid", "foundation", &["lo"]),
            manifest("top", "foundation", &["mid"]),
        ])
        .expect("top reaches lo through mid");
        let err = graph(vec![with_upward("lo", &[], "lo")]).unwrap_err();
        assert!(err.contains("E-DEP-UPWARD: lo declares itself"), "{err}");
        let err = graph(vec![
            with_upward("lo", &[], "other"),
            manifest("other", "foundation", &[]),
        ])
        .unwrap_err();
        assert!(err.contains("E-DEP-UPWARD: lo links other upward"), "{err}");
    }

    /// A runtime dependency satisfies the upward rule and orders nothing.
    #[test]
    fn a_runtime_dependency_allows_an_upward_link_without_an_edge() {
        let mut lo = manifest("lo", "foundation", &[]);
        lo.deps.upward = vec![String::from("kernel")];
        let mut kernel = manifest("kernel", "foundation", &[]);
        kernel.deps.runtime = vec![String::from("lo")];
        let resolve_two = |kernel: crate::manifest::Manifest| {
            let map: BTreeMap<String, _> = [lo.clone(), kernel]
                .into_iter()
                .map(|m| (m.name.clone(), m))
                .collect();
            resolve(&map)
        };
        let graph = resolve_two(kernel.clone()).expect("kernel needs lo at run time");
        assert!(graph["kernel"].is_empty());
        kernel.deps.runtime = vec![String::from("nowhere")];
        let err = resolve_two(kernel).unwrap_err();
        assert!(err.contains("E-DEP-UNKNOWN"), "{err}");
    }

    #[test]
    fn rejected_edges_lists_only_fenced_internal_edges() {
        let mut manifests = BTreeMap::new();
        for m in [
            manifest("base", "foundation", &["fw"]),
            manifest("fw", "frameworks", &["base"]),
            manifest("app", "apps", &["base"]),
        ] {
            manifests.insert(m.name.clone(), m);
        }
        assert_eq!(
            rejected_edges(&manifests),
            vec![("base".to_string(), "fw".to_string())]
        );
    }
}
