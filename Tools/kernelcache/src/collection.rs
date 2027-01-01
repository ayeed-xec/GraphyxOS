// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

//! MH_FILESET prelinked collection builder (ADR-84, x86_64 first target).

use std::collections::{BTreeMap, BTreeSet, HashMap};
use std::fs;
use std::path::{Path, PathBuf};

use crate::chain;
use crate::macho::*;
use crate::plist::Plist;
use crate::sha256::sha256;
use crate::util::*;
use crate::version;

mod arm64;

pub struct BuildOptions {
    pub kernel: PathBuf,
    pub pseudo: Option<PathBuf>,
    pub kexts: Vec<PathBuf>,
    pub arch: String,
    pub unsafe_omit_linkedit: bool,
}

#[derive(Debug)]
pub struct BuildOutput {
    pub bytes: Vec<u8>,
    pub map: String,
    pub summary: String,
}

fn fail(what: &str) -> String {
    format!("error: E-KERNELCACHE: {what}")
}

/// The most memory a member's segment may have beyond its bytes in the file.
/// The collection holds every segment's memory as file bytes, so this bounds
/// what one member can make the tool write. xnu's own segments stay under
/// 2 MiB of it.
pub(crate) const SEGMENT_FILL_LIMIT: u64 = 64 << 20;

/// Refuses a segment that asks for more memory beyond its file bytes than
/// `SEGMENT_FILL_LIMIT`, and names it.
pub(crate) fn check_segment_fill(who: &str, segment: &Segment) -> Result<(), String> {
    if segment.vmsize > segment.filesize && segment.vmsize - segment.filesize > SEGMENT_FILL_LIMIT {
        return Err(fail(&format!(
            "{who}: segment {} has 0x{:x} bytes more memory than its file, above the limit 0x{SEGMENT_FILL_LIMIT:x}",
            segment.name,
            segment.vmsize - segment.filesize
        )));
    }
    Ok(())
}

#[derive(Clone)]
struct Pseudo {
    plist: Plist,
    version: u64,
    compat: Option<u64>,
    version_str: String,
    compat_str: String,
}

#[derive(Clone)]
struct SetEntry {
    name: String,
    value: u64,
}

#[derive(Clone)]
struct SymbolSet {
    version: u64,
    compat: u64,
    version_str: String,
    compat_str: String,
    entries: Vec<SetEntry>,
}

struct SymbolSets {
    sets: HashMap<String, SymbolSet>,
    weak_fallback: String,
}

#[derive(Clone)]
struct Kext {
    id: String,
    plist: Plist,
    version: u64,
    compat: Option<u64>,
    libs: Vec<Library>,
    bundle_path: String,
    exec_rel: String,
    exec_name: String,
    mach: MachFile,
    symbols: Vec<Symbol>,
    old_base: u64,
    old_segments: Vec<Segment>,
    old_symtab: Symtab,
    old_linkedit_data: Vec<LinkeditData>,
    old_relocs: Vec<Relocation>,
    old_kmod_fileoff: usize,
    old_kmod_va: u64,
    mapped_size: u64,
    new_base: u64,
    delta: u64,
    placement_index: usize,
    /// Final addresses of the 8-byte places that hold an address of the collection.
    fixup_sites: Vec<u64>,
    final_bytes: Vec<u8>,
    final_segments: Vec<Segment>,
    symtab_blob: Vec<u8>,
    blob_strtab: Vec<u8>,
    blob_funcs: Vec<u8>,
    blob_funcs_len: usize,
    blob_data_in_code: Vec<u8>,
    blob_data_in_code_len: usize,
    blob_len: usize,
    blob_slice_off: usize,
    blob_slice_va: u64,
    blob_sym_off: usize,
    blob_str_off: usize,
    blob_funcs_off: usize,
    blob_data_in_code_off: usize,
}

fn parse_version_field(value: &str, what: &str) -> Result<u64, String> {
    version::parse(value).ok_or_else(|| {
        fail(&format!(
            "{what}: version '{value}' is not a valid OSKext version"
        ))
    })
}

fn info_plist_path(bundle: &Path) -> PathBuf {
    let contents = bundle.join("Contents").join("Info.plist");
    if contents.is_file() {
        contents
    } else {
        bundle.join("Info.plist")
    }
}

fn read_plist(path: &Path, what: &str) -> Result<Plist, String> {
    let bytes = fs::read(path)
        .map_err(|error| fail(&format!("{what}: cannot read {}: {error}", path.display())))?;
    Plist::parse(&bytes).map_err(|error| fail(&format!("{what}: {}: {error}", path.display())))
}

fn pseudo_plugin_dir(root: &Path) -> PathBuf {
    let plugins = root.join("PlugIns");
    if plugins.is_dir() {
        plugins
    } else {
        root.to_path_buf()
    }
}

/// An entry of the collection that has no code.
fn pseudo_kext(plist: Plist, path: &Path) -> Result<(String, Pseudo), String> {
    let id = plist
        .get_str("CFBundleIdentifier")
        .filter(|value| !value.is_empty())
        .ok_or_else(|| {
            fail(&format!(
                "pseudo-kext {}: missing CFBundleIdentifier",
                path.display()
            ))
        })?
        .to_string();
    let version_str = plist
        .get_str("CFBundleVersion")
        .ok_or_else(|| fail(&format!("pseudo-kext {id}: missing CFBundleVersion")))?
        .to_string();
    // Codeless pseudo kexts such as AppleNMI carry no
    // OSBundleCompatibleVersion, and the kernel's own carry a Darwin
    // version string.
    let compat_str = plist
        .get_str("OSBundleCompatibleVersion")
        .unwrap_or(&version_str)
        .to_string();
    let pseudo_version = |value: &str, what: &str| {
        version::parse(value)
            .or_else(|| version::parse_kernel_version(value))
            .ok_or_else(|| {
                fail(&format!(
                    "pseudo-kext {id} {what}: version '{value}' is not a valid OSKext or kernel version"
                ))
            })
    };
    let version = pseudo_version(&version_str, "CFBundleVersion")?;
    let compat = match plist.get_str("OSBundleCompatibleVersion") {
        Some(value) => Some(pseudo_version(value, "OSBundleCompatibleVersion")?),
        None => None,
    };
    Ok((
        id,
        Pseudo {
            plist,
            version,
            compat,
            version_str,
            compat_str,
        },
    ))
}

fn load_pseudo(root: Option<&Path>) -> Result<BTreeMap<String, Pseudo>, String> {
    let mut pseudos = BTreeMap::new();
    let Some(root) = root else {
        return Ok(pseudos);
    };
    let dir = pseudo_plugin_dir(root);
    let entries = fs::read_dir(&dir).map_err(|error| {
        fail(&format!(
            "cannot read pseudo-kext directory {}: {error}",
            dir.display()
        ))
    })?;
    let mut paths = Vec::new();
    for entry in entries {
        let entry = entry.map_err(|error| fail(&format!("pseudo-kext directory: {error}")))?;
        let path = entry.path();
        if path.is_dir() && path.extension().map(|ext| ext == "kext").unwrap_or(false) {
            paths.push(path);
        }
    }
    paths.sort();
    for path in paths {
        let info = info_plist_path(&path);
        if !info.is_file() {
            return Err(fail(&format!(
                "pseudo-kext {} has no Info.plist",
                path.display()
            )));
        }
        let plist = read_plist(&info, "pseudo-kext")?;
        let (id, pseudo) = pseudo_kext(plist, &path)?;
        if pseudos.insert(id.clone(), pseudo).is_some() {
            return Err(fail(&format!("duplicate pseudo-kext id {id}")));
        }
    }
    Ok(pseudos)
}

fn parse_symbol_sets(
    plist: &Plist,
    kernel_ext: &HashMap<String, u64>,
) -> Result<SymbolSets, String> {
    let sets_array = plist
        .get("SymbolsSets")
        .and_then(|value| value.as_array())
        .ok_or_else(|| fail("kernel symbol sets: missing SymbolsSets array"))?;
    let weak_fallback = match plist.get("WeakRefFallbackSymbol") {
        Some(value) => value
            .get_str("SymbolName")
            .ok_or_else(|| fail("kernel symbol sets: WeakRefFallbackSymbol has no SymbolName"))?
            .to_string(),
        None => "_gOSKextUnresolved".to_string(),
    };
    let mut sets = HashMap::new();
    for set_value in sets_array {
        let id = set_value
            .get_str("CFBundleIdentifier")
            .filter(|value| !value.is_empty())
            .ok_or_else(|| fail("kernel symbol set: missing CFBundleIdentifier"))?
            .to_string();
        if sets.contains_key(&id) {
            return Err(fail(&format!("duplicate symbol set id {id}")));
        }
        let version_str = set_value
            .get_str("CFBundleVersion")
            .ok_or_else(|| fail(&format!("symbol set {id}: missing CFBundleVersion")))?
            .to_string();
        let compat_str = set_value
            .get_str("OSBundleCompatibleVersion")
            .ok_or_else(|| {
                fail(&format!(
                    "symbol set {id}: missing OSBundleCompatibleVersion"
                ))
            })?
            .to_string();
        let kernel_set_version = |value: &str, what: &str| {
            version::parse(value).or_else(|| version::parse_kernel_version(value)).ok_or_else(|| {
                fail(&format!(
                    "symbol set {id} {what}: version '{value}' is not a valid OSKext or kernel version"
                ))
            })
        };
        let version = kernel_set_version(&version_str, "CFBundleVersion")?;
        let compat = kernel_set_version(&compat_str, "OSBundleCompatibleVersion")?;
        let symbols = set_value
            .get("Symbols")
            .and_then(|value| value.as_array())
            .ok_or_else(|| fail(&format!("symbol set {id}: missing Symbols array")))?;
        let mut entries = Vec::new();
        let mut seen: HashMap<String, u64> = HashMap::new();
        let mut add = |name: String, value: u64| -> Result<(), String> {
            if let Some(old) = seen.get(&name) {
                if *old != value {
                    return Err(fail(&format!(
                        "symbol set {id}: symbol {name} is listed with two different addresses"
                    )));
                }
                return Ok(());
            }
            seen.insert(name.clone(), value);
            entries.push(SetEntry { name, value });
            Ok(())
        };
        for entry in symbols {
            match (
                entry.get_str("SymbolName"),
                entry.get_str("SymbolPrefix"),
                entry.get_str("AliasTarget"),
            ) {
                (Some(_), Some(_), _) => {
                    return Err(fail(&format!(
                        "symbol set {id}: an entry has both SymbolName and SymbolPrefix"
                    )));
                }
                (None, None, _) => {
                    return Err(fail(&format!(
                        "symbol set {id}: an entry has neither SymbolName nor SymbolPrefix"
                    )));
                }
                (None, Some(prefix), _) => {
                    let mut matches: Vec<(String, u64)> = kernel_ext
                        .iter()
                        .filter(|(name, _)| name.starts_with(prefix))
                        .map(|(name, value)| (name.clone(), *value))
                        .collect();
                    matches.sort();
                    if matches.is_empty() {
                        return Err(fail(&format!(
                            "symbol set {id}: prefix {prefix} matches no kernel symbol"
                        )));
                    }
                    for (name, value) in matches {
                        add(name, value)?;
                    }
                }
                (Some(name), None, alias) => {
                    let name = name.trim().to_string();
                    let alias = alias.map(str::trim);
                    if let Some(target) = alias {
                        let value = kernel_ext.get(target).copied().ok_or_else(|| {
                            fail(&format!(
                                "symbol set {id}: alias {name} targets {target}, which is not in the kernel symbol table"
                            ))
                        })?;
                        add(name, value)?;
                    } else {
                        let value = kernel_ext.get(&name).copied().ok_or_else(|| {
                            fail(&format!(
                                "symbol set {id}: symbol {name} is not in the kernel symbol table"
                            ))
                        })?;
                        add(name, value)?;
                    }
                }
            }
        }
        sets.insert(
            id.clone(),
            SymbolSet {
                version,
                compat,
                version_str,
                compat_str,
                entries,
            },
        );
    }
    Ok(SymbolSets {
        sets,
        weak_fallback,
    })
}

fn check_pseudo_versions(
    pseudos: &BTreeMap<String, Pseudo>,
    sets: &SymbolSets,
) -> Result<(), String> {
    for (id, set) in &sets.sets {
        if let Some(pseudo) = pseudos.get(id) {
            if pseudo.version != set.version {
                return Err(fail(&format!(
                    "pseudo-kext {id}: CFBundleVersion {} disagrees with symbol set version {}",
                    pseudo.version_str, set.version_str
                )));
            }
            if pseudo.compat.unwrap_or(pseudo.version) != set.compat {
                return Err(fail(&format!(
                    "pseudo-kext {id}: OSBundleCompatibleVersion {} disagrees with symbol set compatible version {}",
                    pseudo.compat_str, set.compat_str
                )));
            }
        }
    }
    Ok(())
}

fn file_type_name(filetype: u32) -> &'static str {
    match filetype {
        MH_OBJECT => "MH_OBJECT",
        MH_EXECUTE => "MH_EXECUTE",
        MH_BUNDLE => "MH_BUNDLE",
        MH_KEXT_BUNDLE => "MH_KEXT_BUNDLE",
        MH_FILESET => "MH_FILESET",
        6 => "MH_DYLIB",
        _ => "unknown file type",
    }
}

/// Name, requested version as written, and as a number.
type Library = (String, String, u64);

fn libraries(plist: &Plist, id: &str) -> Result<Vec<Library>, String> {
    let mut libs = Vec::new();
    if let Some(libraries) = plist.get("OSBundleLibraries") {
        let dict = libraries
            .as_dict()
            .ok_or_else(|| fail(&format!("kext {id}: OSBundleLibraries is not a dictionary")))?;
        for (library, requested) in dict {
            let requested_str = requested.as_str().ok_or_else(|| {
                fail(&format!(
                    "kext {id}: OSBundleLibraries entry {library} is not a version string"
                ))
            })?;
            let requested_version = parse_version_field(
                requested_str,
                &format!("kext {id} OSBundleLibraries {library}"),
            )?;
            libs.push((
                library.clone(),
                requested_str.to_string(),
                requested_version,
            ));
        }
    }
    Ok(libs)
}

/// Where the bundle is on the system the collection is for.
fn installed_path(bundle: &Path) -> String {
    let name = bundle
        .file_name()
        .map(|name| name.to_string_lossy().into_owned())
        .unwrap_or_default();
    format!("/System/Library/Extensions/{name}")
}

/// The Info.plist of a bundle that has personalities and no code, or None for one with
/// an executable. IOHIDFamily keeps the personalities of its event driver this way.
/// What looks like the executable of a bundle that names none: `Contents/MacOS`, or in a flat
/// bundle a file that starts as a Mach-O file does.
fn forgotten_code(path: &Path) -> Result<Option<String>, String> {
    if path.join("Contents").join("MacOS").exists() {
        return Ok(Some("Contents/MacOS".to_string()));
    }
    let cannot_read =
        |error: std::io::Error| fail(&format!("kext {}: cannot read: {error}", path.display()));
    for entry in fs::read_dir(path).map_err(cannot_read)? {
        let file = entry.map_err(cannot_read)?.path();
        if !file.is_file() {
            continue;
        }
        let bytes = fs::read(&file).map_err(cannot_read)?;
        if bytes.len() >= 4
            && matches!(
                rd32(&bytes, 0),
                0xfeed_facf | 0xfeed_face | 0xcafe_babe | 0xbeba_feca
            )
        {
            return Ok(file
                .file_name()
                .map(|name| name.to_string_lossy().into_owned()));
        }
    }
    Ok(None)
}

fn codeless_plist(path: &Path) -> Result<Option<Plist>, String> {
    let info_path = info_plist_path(path);
    if !info_path.is_file() {
        return Ok(None); // load_kext says what is wrong with it
    }
    let mut plist = read_plist(&info_path, "kext")?;
    if plist.get("CFBundleExecutable").is_some() {
        return Ok(None);
    }
    let id = plist.get_str("CFBundleIdentifier").unwrap_or("");
    // A name left out by mistake would lose the driver without a word.
    if let Some(code) = forgotten_code(path)? {
        return Err(fail(&format!(
            "kext {id}: has {code} and no CFBundleExecutable"
        )));
    }
    if !matches!(plist.get("IOKitPersonalities"), Some(Plist::Dict(rules)) if !rules.is_empty()) {
        return Err(fail(&format!(
            "kext {id}: has no code and no IOKitPersonalities, so it does nothing"
        )));
    }
    // The kernel's own entries may have a Darwin version, and only they.
    for key in ["CFBundleVersion", "OSBundleCompatibleVersion"] {
        if let Some(value) = plist.get_str(key) {
            parse_version_field(value, &format!("kext {id} {key}"))?;
        }
    }
    if plist.get_str("CFBundlePackageType") != Some("KEXT") {
        return Err(fail(&format!("kext {id}: CFBundlePackageType is not KEXT")));
    }
    plist.insert("_PrelinkBundlePath", Plist::String(installed_path(path)));
    Ok(Some(plist))
}

/// The kexts with code, and the order to link them in. Those without join `pseudos`,
/// which are entries without code already.
fn load_members(
    paths: &[PathBuf],
    cpu: u32,
    pseudos: &mut BTreeMap<String, Pseudo>,
    sets: &SymbolSets,
) -> Result<(Vec<Kext>, Vec<usize>), String> {
    let mut kexts = Vec::new();
    let mut codeless = Vec::new();
    for path in paths {
        let Some(plist) = codeless_plist(path)? else {
            kexts.push(load_kext(path, cpu)?);
            continue;
        };
        let (id, pseudo) = pseudo_kext(plist, path)?;
        codeless.push(id.clone());
        if pseudos.insert(id.clone(), pseudo).is_some() {
            return Err(fail(&format!("duplicate kext id {id}")));
        }
    }
    if let Some(kext) = kexts.iter().find(|kext| codeless.contains(&kext.id)) {
        return Err(fail(&format!("duplicate kext id {}", kext.id)));
    }
    let order = resolve_dependencies(pseudos, sets, &mut kexts)?;
    let index_by_id = index_by_id(&kexts);
    for id in &codeless {
        for library in &libraries(&pseudos[id].plist, id)? {
            check_library(id, library, &kexts, &index_by_id, pseudos, sets)?;
        }
    }
    check_codeless_cycles(&codeless, &kexts, &index_by_id, pseudos)?;
    Ok((kexts, order))
}

/// A loop that goes through a kext without code; `resolve_dependencies` finds the others. xnu
/// refuses to load any kext of a loop.
fn check_codeless_cycles(
    codeless: &[String],
    kexts: &[Kext],
    index_by_id: &HashMap<String, usize>,
    pseudos: &BTreeMap<String, Pseudo>,
) -> Result<(), String> {
    for start in codeless {
        let mut seen = BTreeSet::new();
        let mut waiting = vec![start.clone()];
        while let Some(id) = waiting.pop() {
            let needs = match (index_by_id.get(&id), pseudos.get(&id)) {
                (Some(index), _) => kexts[*index].libs.clone(),
                (None, Some(pseudo)) if codeless.contains(&id) => libraries(&pseudo.plist, &id)?,
                _ => continue,
            };
            for (library, _, _) in needs {
                if library == *start {
                    return Err(fail(&format!(
                        "dependency cycle among kexts: {start} needs itself through {id}"
                    )));
                }
                if seen.insert(library.clone()) {
                    waiting.push(library);
                }
            }
        }
    }
    Ok(())
}

fn load_kext(path: &Path, expected_cpu: u32) -> Result<Kext, String> {
    if !path.is_dir() {
        return Err(fail(&format!(
            "kext {}: not a bundle directory",
            path.display()
        )));
    }
    let info_path = info_plist_path(path);
    if !info_path.is_file() {
        return Err(fail(&format!("kext {}: no Info.plist", path.display())));
    }
    let plist = read_plist(&info_path, "kext")?;
    let id = plist
        .get_str("CFBundleIdentifier")
        .filter(|value| !value.is_empty())
        .ok_or_else(|| {
            fail(&format!(
                "kext {}: missing CFBundleIdentifier",
                path.display()
            ))
        })?
        .to_string();
    let package_type = plist
        .get_str("CFBundlePackageType")
        .ok_or_else(|| fail(&format!("kext {id}: missing CFBundlePackageType")))?;
    if package_type != "KEXT" {
        return Err(fail(&format!(
            "kext {id}: CFBundlePackageType is {package_type}, not KEXT"
        )));
    }
    let version_str = plist
        .get_str("CFBundleVersion")
        .ok_or_else(|| fail(&format!("kext {id}: missing CFBundleVersion")))?;
    let version = parse_version_field(version_str, &format!("kext {id} CFBundleVersion"))?;
    let compat = match plist.get_str("OSBundleCompatibleVersion") {
        Some(value) => Some(parse_version_field(
            value,
            &format!("kext {id} OSBundleCompatibleVersion"),
        )?),
        None => None,
    };
    let exec_name = match plist.get("CFBundleExecutable") {
        Some(value) => Some(
            value
                .as_str()
                .filter(|name| !name.is_empty())
                .ok_or_else(|| fail(&format!("kext {id}: CFBundleExecutable is not a string")))?
                .to_string(),
        ),
        None => None,
    };
    let exec_name = exec_name.filter(|name| !name.is_empty());
    let (exec_path, exec_rel) = match &exec_name {
        Some(name) => {
            let rel = format!("Contents/MacOS/{name}");
            let full = path.join(&rel);
            if !full.is_file() {
                return Err(fail(&format!("kext {id}: executable {rel} is missing")));
            }
            (full, rel)
        }
        None => {
            return Err(fail(&format!(
                "kext {id}: codeless kext bundle is not a kext input"
            )))
        }
    };
    let exec_name =
        exec_name.ok_or_else(|| fail(&format!("kext {id}: missing CFBundleExecutable")))?;
    let bytes = fs::read(&exec_path).map_err(|error| {
        fail(&format!(
            "kext {id}: cannot read {}: {error}",
            exec_path.display()
        ))
    })?;
    if bytes.len() >= 4 && matches!(rd32(&bytes, 0), 0xcafe_babe | 0xbeba_feca) {
        return Err(fail(&format!("kext {id}: fat binaries are refused")));
    }
    let mach = MachFile::parse(&id, bytes)?;
    if mach.filetype != MH_KEXT_BUNDLE {
        return Err(fail(&format!(
            "kext {id}: {} is {}, not MH_KEXT_BUNDLE",
            exec_rel,
            file_type_name(mach.filetype)
        )));
    }
    if mach.flags & MH_DYLIB_IN_CACHE != 0 {
        return Err(fail(&format!(
            "kext {id}: already marked MH_DYLIB_IN_CACHE"
        )));
    }
    if mach.cputype != expected_cpu {
        return Err(fail(&format!(
            "kext {id}: cpu type 0x{:x} does not match the kernel cpu 0x{:x}",
            mach.cputype, expected_cpu
        )));
    }
    if mach.cputype == CPU_TYPE_ARM64 && (mach.cpusubtype & 0xff) == 2 {
        return Err(fail(&format!("kext {id}: arm64e cputype is refused")));
    }
    let first = mach
        .first_segment()
        .cloned()
        .ok_or_else(|| fail(&format!("kext {id}: has no segments")))?;
    if first.name != "__TEXT" || first.cmd_off != 32 {
        return Err(fail(&format!(
            "kext {id}: first load command is not __TEXT"
        )));
    }
    if first.vmaddr != 0 {
        return Err(fail(&format!(
            "kext {id}: linked at 0x{:x}, not at 0",
            first.vmaddr
        )));
    }
    // Every sum of an address or an offset and a size that follows is below this.
    for segment in &mach.segments {
        check_segment_fill(&format!("kext {id}"), segment)?;
        let ends = [
            segment.vmaddr.checked_add(segment.vmsize),
            segment.fileoff.checked_add(segment.filesize),
        ];
        if ends.iter().any(|end| end.is_none_or(|end| end > 1 << 32)) {
            return Err(fail(&format!(
                "kext {id}: segment {} ends past 4 GiB",
                segment.name
            )));
        }
    }
    if !mach.dyld_infos.is_empty() {
        return Err(fail(&format!("kext {id}: LC_DYLD_INFO is not supported")));
    }
    if mach
        .linkedit_data
        .iter()
        .any(|entry| entry.cmd == LC_DYLD_CHAINED_FIXUPS)
    {
        return Err(fail(&format!(
            "kext {id}: LC_DYLD_CHAINED_FIXUPS is not supported"
        )));
    }
    let uuid = mach
        .uuid
        .ok_or_else(|| fail(&format!("kext {id}: missing LC_UUID")))?;
    let _ = uuid;
    let old_symtab = mach
        .symtab
        .clone()
        .ok_or_else(|| fail(&format!("kext {id}: missing symbol table")))?;
    let symbols = mach.symbols()?;
    let kmod = symbols
        .iter()
        .find(|symbol| symbol.name == "_kmod_info" && symbol.is_defined_any())
        .cloned()
        .ok_or_else(|| fail(&format!("kext {id}: does not define _kmod_info")))?;
    if kmod.n_type & N_TYPE != N_SECT {
        return Err(fail(&format!(
            "kext {id}: _kmod_info is not a section-based symbol"
        )));
    }
    let old_kmod_fileoff = mach
        .vm_to_file(kmod.n_value)
        .ok_or_else(|| fail(&format!("kext {id}: _kmod_info is outside mapped segments")))?;
    if old_kmod_fileoff + 196 > mach.bytes.len() {
        return Err(fail(&format!("kext {id}: _kmod_info runs past the file")));
    }
    let info_version = rd_i32(&mach.bytes, old_kmod_fileoff + 8);
    if info_version != 1 {
        return Err(fail(&format!(
            "kext {id}: _kmod_info info_version is {info_version}, not 1"
        )));
    }
    let old_relocs = mach.relocations()?;
    for reloc in &old_relocs {
        let supported = if reloc.external {
            (reloc.kind == X86_64_RELOC_UNSIGNED && reloc.length == 3 && !reloc.pcrel)
                || (reloc.kind == X86_64_RELOC_BRANCH
                    && reloc.length == 2
                    && reloc.pcrel
                    && mach.cputype == CPU_TYPE_X86_64)
        } else {
            reloc.kind == X86_64_RELOC_UNSIGNED && reloc.length == 3 && !reloc.pcrel
        };
        if !supported {
            return Err(fail(&format!(
                "kext {id}: unsupported relocation type {} (length {}, pcrel {}) at 0x{:x}",
                reloc.kind, reloc.length, reloc.pcrel as u8, reloc.address
            )));
        }
    }
    let libs = libraries(&plist, &id)?;
    let old_segments = mach.segments.clone();
    let old_linkedit_data = mach.linkedit_data.clone();
    Ok(Kext {
        id,
        plist,
        version,
        compat,
        libs,
        bundle_path: installed_path(path),
        exec_rel,
        exec_name,
        mach,
        symbols,
        old_base: 0,
        old_segments,
        old_symtab,
        old_linkedit_data,
        old_relocs,
        old_kmod_fileoff,
        old_kmod_va: kmod.n_value,
        mapped_size: 0,
        new_base: 0,
        delta: 0,
        placement_index: 0,
        fixup_sites: Vec::new(),
        final_bytes: Vec::new(),
        final_segments: Vec::new(),
        symtab_blob: Vec::new(),
        blob_strtab: Vec::new(),
        blob_funcs: Vec::new(),
        blob_funcs_len: 0,
        blob_data_in_code: Vec::new(),
        blob_data_in_code_len: 0,
        blob_len: 0,
        blob_slice_off: 0,
        blob_slice_va: 0,
        blob_sym_off: 0,
        blob_str_off: 0,
        blob_funcs_off: 0,
        blob_data_in_code_off: 0,
    })
}

fn index_by_id(kexts: &[Kext]) -> HashMap<String, usize> {
    kexts
        .iter()
        .enumerate()
        .map(|(index, kext)| (kext.id.clone(), index))
        .collect()
}

/// A library is there, and in a version that serves the one that asks for it.
fn check_library(
    id: &str,
    (library, requested_str, requested): &Library,
    kexts: &[Kext],
    index_by_id: &HashMap<String, usize>,
    pseudos: &BTreeMap<String, Pseudo>,
    sets: &SymbolSets,
) -> Result<(), String> {
    if library == "com.apple.kernel" {
        return Err(fail(&format!(
            "kext {}: dependency on com.apple.kernel is refused",
            id
        )));
    }
    let (available_version, compatible_version) = if let Some(other) = index_by_id.get(library) {
        (kexts[*other].version, kexts[*other].compat)
    } else if let Some(pseudo) = pseudos.get(library) {
        (pseudo.version, pseudo.compat)
    } else if let Some(set) = sets.sets.get(library) {
        (set.version, Some(set.compat))
    } else {
        return Err(fail(&format!("kext {}: missing library {library}", id)));
    };
    if *requested > available_version {
        return Err(fail(&format!(
            "kext {}: library {library} version too new: requested {requested_str}, available version does not satisfy it",
            id
        )));
    }
    // OSKext::isCompatibleWithVersion says no to every request then.
    let compatible_version = compatible_version.ok_or_else(|| {
        fail(&format!(
            "kext {id}: library {library} has no OSBundleCompatibleVersion, so nothing can link against it"
        ))
    })?;
    if *requested < compatible_version {
        return Err(fail(&format!(
            "kext {}: library {library} compat too old: requested {requested_str}, library compatible version is newer",
            id
        )));
    }
    Ok(())
}

fn resolve_dependencies(
    pseudos: &BTreeMap<String, Pseudo>,
    sets: &SymbolSets,
    kexts: &mut [Kext],
) -> Result<Vec<usize>, String> {
    let index_by_id = index_by_id(kexts);
    if index_by_id.len() != kexts.len() {
        let mut seen = BTreeSet::new();
        for kext in kexts.iter() {
            if !seen.insert(kext.id.clone()) {
                return Err(fail(&format!("duplicate kext id {}", kext.id)));
            }
        }
    }
    let mut edges: Vec<BTreeSet<usize>> = vec![BTreeSet::new(); kexts.len()];
    let mut indegree = vec![0usize; kexts.len()];
    for (index, kext) in kexts.iter().enumerate() {
        for needed in &kext.libs {
            let (library, _, _) = needed;
            check_library(&kext.id, needed, kexts, &index_by_id, pseudos, sets)?;
            if let Some(dep_index) = index_by_id.get(library) {
                if *dep_index != index && edges[*dep_index].insert(index) {
                    indegree[index] += 1;
                }
            }
        }
    }
    let mut ready: BTreeSet<(String, usize)> = BTreeSet::new();
    for (index, kext) in kexts.iter().enumerate() {
        if indegree[index] == 0 {
            ready.insert((kext.id.clone(), index));
        }
    }
    let mut order = Vec::new();
    while let Some((_, index)) = ready.iter().next().cloned() {
        ready.remove(&(kexts[index].id.clone(), index));
        order.push(index);
        for dependent in edges[index].iter().cloned().collect::<Vec<_>>() {
            indegree[dependent] -= 1;
            if indegree[dependent] == 0 {
                ready.insert((kexts[dependent].id.clone(), dependent));
            }
        }
    }
    if order.len() != kexts.len() {
        let mut cycle: Vec<String> = kexts
            .iter()
            .enumerate()
            .filter(|(index, _)| indegree[*index] > 0)
            .map(|(_, kext)| kext.id.clone())
            .collect();
        cycle.sort();
        return Err(fail(&format!(
            "dependency cycle among kexts: {}",
            cycle.join(", ")
        )));
    }
    Ok(order)
}

fn shift_offset(
    old_segments: &[Segment],
    base: u64,
    old_off: u32,
    size: u32,
    what: &str,
) -> Result<u32, String> {
    if old_off == 0 && size == 0 {
        return Ok(0);
    }
    let off = old_off as u64;
    for segment in old_segments {
        if segment.filesize == 0 {
            continue;
        }
        let start = segment.fileoff;
        let end = segment.fileoff + segment.filesize;
        if off >= start && off < end {
            let within = off - start;
            if within + size as u64 > segment.filesize {
                return Err(fail(&format!(
                    "{what}: range runs past segment {}",
                    segment.name
                )));
            }
            let new_off = segment.vmaddr - base + within;
            return u32::try_from(new_off)
                .map_err(|_| fail(&format!("{what}: file offset does not fit in 32 bits")));
        }
    }
    if size == 0 {
        return Ok(0);
    }
    Err(fail(&format!(
        "{what}: file offset 0x{old_off:x} is outside every mapped segment"
    )))
}

fn is_zerofill_flags(flags: u32) -> bool {
    matches!(flags & 0xff, 0x1 | 0xc | 0x12)
}

fn validate_kernel(
    kernel: &MachFile,
    arch: &str,
    base: u64,
) -> Result<(u64, HashMap<String, u64>), String> {
    if kernel.filetype != MH_EXECUTE {
        return Err(fail(&format!(
            "kernel is {}, not MH_EXECUTE",
            file_type_name(kernel.filetype)
        )));
    }
    if kernel.flags & MH_DYLIB_IN_CACHE != 0 {
        return Err(fail("kernel is already marked MH_DYLIB_IN_CACHE"));
    }
    let expected_cpu = match arch {
        "x86_64" => CPU_TYPE_X86_64,
        "arm64" => CPU_TYPE_ARM64,
        other => return Err(fail(&format!("unknown architecture {other}"))),
    };
    if kernel.cputype != expected_cpu {
        return Err(fail(&format!(
            "kernel cpu type 0x{:x} does not match {arch}",
            kernel.cputype
        )));
    }
    let first = kernel
        .first_segment()
        .ok_or_else(|| fail("kernel has no segments"))?;
    if first.name != "__TEXT" || first.cmd_off != 32 {
        return Err(fail("kernel first load command is not __TEXT (C3)"));
    }
    if kernel.symtab.is_none()
        || kernel
            .symtab
            .as_ref()
            .map(|table| table.nsyms == 0)
            .unwrap_or(true)
    {
        return Err(fail("kernel is stripped (no symbol table)"));
    }
    for segment in &kernel.segments {
        check_segment_fill("kernel", segment)?;
        if segment.vmaddr < base {
            return Err(fail(&format!(
                "kernel segment {} lies below the x86_64 kernel base",
                segment.name
            )));
        }
        let end = segment
            .vmaddr
            .checked_add(segment.vmsize)
            .ok_or_else(|| fail("kernel segment address overflows"))?;
        if end > base + 0x1_0000_0000 {
            return Err(fail(&format!(
                "kernel segment {} lies above the 4 GiB physical window",
                segment.name
            )));
        }
    }
    let symbols = kernel.symbols()?;
    let mut ext = HashMap::new();
    for symbol in &symbols {
        if symbol.is_stab() || symbol.name.is_empty() {
            continue;
        }
        if symbol.n_type & N_EXT != 0 && matches!(symbol.n_type & N_TYPE, N_SECT | N_ABS) {
            ext.entry(symbol.name.clone()).or_insert(symbol.n_value);
        }
    }
    Ok((first.vmaddr, ext))
}

struct KernelRewrite {
    header_va: u64,
    kernel_end_va: u64,
}

fn rewrite_kernel(kernel: &mut MachFile, base: u64) -> Result<KernelRewrite, String> {
    let old_segments = kernel.segments.clone();
    let header_va = old_segments
        .first()
        .ok_or_else(|| fail("kernel has no segments"))?
        .vmaddr;
    let mut kernel_end_va = 0u64;
    for segment in &old_segments {
        let end = segment.vmaddr + segment.vmsize;
        kernel_end_va = kernel_end_va.max(align_up_u64(end, PAGE_SIZE as u64));
    }
    let mut section_updates = Vec::new();
    for (seg_index, segment) in old_segments.iter().enumerate() {
        let new_fileoff = segment
            .vmaddr
            .checked_sub(base)
            .ok_or_else(|| fail("kernel segment below base"))?;
        for (sec_index, section) in segment.sections.iter().enumerate() {
            let new_offset = if is_zerofill_flags(section.flags) || section.offset == 0 {
                0
            } else {
                let shift = new_fileoff as i128 - segment.fileoff as i128;
                let value = section.offset as i128 + shift;
                if value < 0 || value > u32::MAX as i128 {
                    return Err(fail(&format!(
                        "kernel section {},{} offset does not fit",
                        section.segname, section.sectname
                    )));
                }
                value as u32
            };
            section_updates.push((seg_index, sec_index, new_offset));
        }
        kernel.set_segment_fileoff(seg_index, new_fileoff);
    }
    for (seg_index, sec_index, new_offset) in section_updates {
        kernel.set_section_offset(seg_index, sec_index, new_offset);
    }
    if let Some(table) = kernel.symtab.clone() {
        let nsyms = table.nsyms;
        let symoff = shift_offset(
            &old_segments,
            base,
            table.symoff,
            nsyms.saturating_mul(16),
            "kernel LC_SYMTAB symoff",
        )?;
        let stroff = shift_offset(
            &old_segments,
            base,
            table.stroff,
            table.strsize,
            "kernel LC_SYMTAB stroff",
        )?;
        kernel.set_symtab(symoff, nsyms, stroff, table.strsize);
    }
    if let Some(table) = kernel.dysymtab.clone() {
        let indirectsymoff = if table.nindirectsyms > 0 {
            shift_offset(
                &old_segments,
                base,
                table.indirectsymoff,
                table.nindirectsyms.saturating_mul(4),
                "kernel LC_DYSYMTAB indirectsymoff",
            )?
        } else {
            0
        };
        let extreloff = if table.nextrel > 0 {
            shift_offset(
                &old_segments,
                base,
                table.extreloff,
                table.nextrel.saturating_mul(8),
                "kernel LC_DYSYMTAB extreloff",
            )?
        } else {
            0
        };
        let locreloff = if table.nlocrel > 0 {
            shift_offset(
                &old_segments,
                base,
                table.locreloff,
                table.nlocrel.saturating_mul(8),
                "kernel LC_DYSYMTAB locreloff",
            )?
        } else {
            0
        };
        if let Some(dysym) = kernel.dysymtab.as_mut() {
            dysym.indirectsymoff = indirectsymoff;
            dysym.extreloff = extreloff;
            dysym.locreloff = locreloff;
            let cmd_off = dysym.cmd_off;
            put_u32(&mut kernel.bytes, cmd_off + 56, indirectsymoff);
            put_u32(&mut kernel.bytes, cmd_off + 64, extreloff);
            put_u32(&mut kernel.bytes, cmd_off + 72, locreloff);
        }
    }
    for index in 0..old_segments_amount(&kernel.linkedit_data) {
        let entry = kernel.linkedit_data[index].clone();
        let new_off = if entry.datasize > 0 {
            shift_offset(
                &old_segments,
                base,
                entry.dataoff,
                entry.datasize,
                &format!("kernel linkedit data 0x{:x}", entry.cmd),
            )?
        } else {
            0
        };
        kernel.set_linkedit_data(
            index,
            new_off,
            if entry.datasize > 0 {
                entry.datasize
            } else {
                0
            },
        );
    }
    for index in 0..kernel.dyld_infos.len() {
        let info = kernel.dyld_infos[index].clone();
        for (pair_index, (off, size)) in info.pairs.iter().enumerate() {
            let new_off = if *size > 0 {
                shift_offset(
                    &old_segments,
                    base,
                    *off,
                    *size,
                    &format!("kernel dyld info pair {pair_index}"),
                )?
            } else {
                0
            };
            kernel.dyld_infos[index].pairs[pair_index] = (new_off, *size);
            let base_off = info.cmd_off + 8 + pair_index * 8;
            put_u32(&mut kernel.bytes, base_off, new_off);
        }
    }
    kernel.or_flags(MH_DYLIB_IN_CACHE);
    Ok(KernelRewrite {
        header_va,
        kernel_end_va,
    })
}

fn old_segments_amount(entries: &[LinkeditData]) -> usize {
    entries.len()
}

fn prepare_linkedit_blobs(kext: &mut Kext) -> Result<(), String> {
    let table = &kext.old_symtab;
    let sym_bytes = table.nsyms as usize * 16;
    let mut symtab = kext
        .mach
        .file_slice(table.symoff as u64, sym_bytes as u64)
        .map_err(|_| {
            fail(&format!(
                "kext {}: symbol table runs past the file",
                kext.id
            ))
        })?
        .to_vec();
    for symbol in &kext.symbols {
        if symbol.is_stab() {
            continue;
        }
        if symbol.n_type & N_TYPE == N_SECT {
            let new_value = symbol.n_value + kext.delta;
            put_u64(&mut symtab, symbol.index * 16 + 8, new_value);
        }
    }
    let strtab = if table.strsize == 0 {
        vec![0u8]
    } else {
        kext.mach
            .file_slice(table.stroff as u64, table.strsize as u64)
            .map_err(|_| {
                fail(&format!(
                    "kext {}: string table runs past the file",
                    kext.id
                ))
            })?
            .to_vec()
    };
    let mut funcs = Vec::new();
    let mut data_in_code = Vec::new();
    for entry in &kext.old_linkedit_data {
        if entry.datasize == 0 {
            continue;
        }
        let data = kext
            .mach
            .file_slice(entry.dataoff as u64, entry.datasize as u64)
            .map_err(|_| {
                fail(&format!(
                    "kext {}: linkedit data runs past the file",
                    kext.id
                ))
            })?
            .to_vec();
        match entry.cmd {
            LC_FUNCTION_STARTS => funcs = data,
            LC_DATA_IN_CODE => data_in_code = data,
            _ => {}
        }
    }
    let mut cursor = 0usize;
    let blob_sym_off = cursor;
    cursor += symtab.len();
    let blob_str_off = cursor;
    cursor += strtab.len();
    cursor = round_up(cursor, 8);
    let blob_funcs_off = cursor;
    let blob_funcs_len = funcs.len();
    cursor += funcs.len();
    cursor = round_up(cursor, 8);
    let blob_data_in_code_off = cursor;
    let blob_data_in_code_len = data_in_code.len();
    cursor += data_in_code.len();
    if cursor > u32::MAX as usize {
        return Err(fail(&format!(
            "kext {}: linkedit slice is too large",
            kext.id
        )));
    }
    kext.symtab_blob = symtab;
    kext.blob_strtab = strtab;
    kext.blob_funcs = funcs;
    kext.blob_funcs_len = blob_funcs_len;
    kext.blob_data_in_code = data_in_code;
    kext.blob_data_in_code_len = blob_data_in_code_len;
    kext.blob_len = cursor;
    kext.blob_sym_off = blob_sym_off;
    kext.blob_str_off = blob_str_off;
    kext.blob_funcs_off = blob_funcs_off;
    kext.blob_data_in_code_off = blob_data_in_code_off;
    Ok(())
}

/// What every kext defines for itself: its identity, and the names of its
/// start and stop functions (libkern/kmod). They are no interface.
const KEXT_OWN_SYMBOLS: [&str; 3] = ["_kmod_info", "__realmain", "__antimain"];

fn kext_final_exports(kext: &Kext) -> HashMap<String, u64> {
    let mut out = HashMap::new();
    for symbol in &kext.symbols {
        if symbol.is_stab()
            || symbol.name.is_empty()
            || KEXT_OWN_SYMBOLS.contains(&symbol.name.as_str())
        {
            continue;
        }
        if symbol.n_type & N_EXT != 0 && symbol.n_type & N_PEXT == 0 {
            match symbol.n_type & N_TYPE {
                N_SECT => {
                    out.entry(symbol.name.clone())
                        .or_insert(symbol.n_value + kext.delta);
                }
                N_ABS => {
                    out.entry(symbol.name.clone()).or_insert(symbol.n_value);
                }
                _ => {}
            }
        }
    }
    out
}

/// The address of the symbol that a relocation names. A symbol of the kext itself is that one
/// and no other: a `static` function can have the name of an import or of an export, and only
/// the entry in the symbol table tells them apart.
fn own_symbol(symbol: &Symbol, delta: u64) -> Option<u64> {
    match symbol.n_type & N_TYPE {
        N_SECT => Some(symbol.n_value.wrapping_add(delta)),
        N_ABS => Some(symbol.n_value),
        _ => None,
    }
}

fn lookup_visible(
    name: &str,
    visible: &HashMap<String, u64>,
    kext: &Kext,
    sets: &SymbolSets,
    kernel_ext: &HashMap<String, u64>,
    weak: bool,
) -> Result<u64, String> {
    if let Some(value) = visible.get(name) {
        return Ok(*value);
    }
    if weak {
        if let Some(value) = kernel_ext.get(&sets.weak_fallback) {
            return Ok(*value);
        }
        return Err(fail(&format!(
            "kext {}: weak symbol {name} has no fallback: {} is not in the kernel symbol table",
            kext.id, sets.weak_fallback
        )));
    }
    let libs = if kext.libs.is_empty() {
        "none".to_string()
    } else {
        kext.libs
            .iter()
            .map(|(library, _, _)| library.clone())
            .collect::<Vec<_>>()
            .join(", ")
    };
    Err(fail(&format!(
        "kext {}: undefined symbol {name} (not exported by any of: {libs})",
        kext.id
    )))
}

struct BindLog {
    lines: Vec<String>,
}

fn relocate_kext(
    kext: &mut Kext,
    visible: &HashMap<String, u64>,
    sets: &SymbolSets,
    kernel_ext: &HashMap<String, u64>,
    base: u64,
) -> Result<(Vec<u8>, BindLog), String> {
    let mut working = kext.mach.bytes.clone();
    let mut log = BindLog { lines: Vec::new() };
    for reloc in kext.old_relocs.clone() {
        let site_va = kext.old_base + reloc.address;
        let fileoff = kext.mach.vm_to_file(site_va).ok_or_else(|| {
            fail(&format!(
                "kext {}: relocation at 0x{:x} is outside mapped bytes",
                kext.id, site_va
            ))
        })?;
        if reloc.external {
            let symbol = kext.symbols.get(reloc.symbol_num as usize).ok_or_else(|| {
                fail(&format!(
                    "kext {}: relocation at 0x{:x} names symbol index {} out of range",
                    kext.id, site_va, reloc.symbol_num
                ))
            })?;
            if symbol.name.is_empty() {
                return Err(fail(&format!(
                    "kext {}: relocation at 0x{:x} names an unnamed symbol",
                    kext.id, site_va
                )));
            }
            let target = match own_symbol(symbol, kext.delta) {
                Some(address) => address,
                None => lookup_visible(
                    &symbol.name,
                    visible,
                    kext,
                    sets,
                    kernel_ext,
                    symbol.is_weak_ref(),
                )?,
            };
            if reloc.kind == X86_64_RELOC_UNSIGNED {
                if site_va - kext.old_base + 8 > kext.mapped_size.max(kext.mach.bytes.len() as u64)
                {
                    // Bounds are checked against the file slice below.
                }
                if fileoff + 8 > working.len() {
                    return Err(fail(&format!(
                        "kext {}: UNSIGNED relocation at 0x{:x} runs past the file",
                        kext.id, site_va
                    )));
                }
                let addend = rd64(&working, fileoff) as i64 as i128;
                let value = target as i128 + addend;
                if value < 0 || value > u64::MAX as i128 {
                    return Err(fail(&format!(
                        "kext {}: UNSIGNED relocation at 0x{:x} overflows",
                        kext.id, site_va
                    )));
                }
                put_u64(&mut working, fileoff, value as u64);
                kext.fixup_sites.push(site_va + kext.delta);
                log.lines.push(format!(
                    "  bind  0x{:016x} {:<48} = 0x{:016x}",
                    site_va + kext.delta,
                    symbol.name,
                    value as u64
                ));
            } else {
                if fileoff + 4 > working.len() {
                    return Err(fail(&format!(
                        "kext {}: BRANCH relocation at 0x{:x} runs past the file",
                        kext.id, site_va
                    )));
                }
                let addend = rd_i32(&working, fileoff) as i128;
                let final_site = (site_va + kext.delta) as i128;
                let displacement = target as i128 + addend - (final_site + 4);
                if displacement < i32::MIN as i128 || displacement > i32::MAX as i128 {
                    return Err(fail(&format!(
                        "kext {}: BRANCH relocation at 0x{:x} to {} does not fit in rel32",
                        kext.id, site_va, symbol.name
                    )));
                }
                put_i32(&mut working, fileoff, displacement as i32);
                log.lines.push(format!(
                    "  branch 0x{:016x} {:<48} -> 0x{:016x}",
                    site_va + kext.delta,
                    symbol.name,
                    target
                ));
            }
        } else {
            if fileoff + 8 > working.len() {
                return Err(fail(&format!(
                    "kext {}: local relocation at 0x{:x} runs past the file",
                    kext.id, site_va
                )));
            }
            let value = rd64(&working, fileoff);
            let moved = (value as u128) + (kext.delta as u128);
            if moved > u64::MAX as u128 {
                return Err(fail(&format!(
                    "kext {}: local relocation at 0x{:x} overflows",
                    kext.id, site_va
                )));
            }
            put_u64(&mut working, fileoff, moved as u64);
            kext.fixup_sites.push(site_va + kext.delta);
            log.lines.push(format!(
                "  rebase 0x{:016x} -> 0x{:016x}",
                site_va + kext.delta,
                moved as u64
            ));
        }
    }
    let kmod_final = kext.old_kmod_va + kext.delta;
    let _ = base;
    // kmod_info.address is the one address in a kext that is not chained:
    // xnu adds the slide to it by hand when it reads the kext's entry in the
    // prelink info (OSKext::initWithPrelinkedInfoDict), so a chained one
    // would be moved twice.
    put_u64(&mut working, kext.old_kmod_fileoff + 156, kext.new_base);
    kext.fixup_sites.retain(|site| *site != kmod_final + 156);
    put_u64(&mut working, kext.old_kmod_fileoff + 164, kext.mapped_size);
    Ok((working, log))
}

fn finish_kext(kext: &mut Kext, base: u64, working: Vec<u8>) -> Result<(), String> {
    let mut final_mach = kext.mach.clone();
    final_mach.bytes = working;
    let old_segments = kext.old_segments.clone();
    let mut section_ops = Vec::new();
    for (seg_index, old_segment) in old_segments.iter().enumerate() {
        if old_segment.name == "__LINKEDIT" {
            continue;
        }
        let new_vm = old_segment
            .vmaddr
            .checked_add(kext.delta)
            .ok_or_else(|| fail(&format!("kext {}: segment address overflows", kext.id)))?;
        let new_fo = new_vm
            .checked_sub(base)
            .ok_or_else(|| fail(&format!("kext {}: segment lies below base", kext.id)))?;
        for (sec_index, section) in old_segment.sections.iter().enumerate() {
            let new_addr = section
                .addr
                .checked_add(kext.delta)
                .ok_or_else(|| fail(&format!("kext {}: section address overflows", kext.id)))?;
            let new_offset = if is_zerofill_flags(section.flags) || section.offset == 0 {
                0
            } else {
                let shift = new_fo as i128 - old_segment.fileoff as i128;
                let value = section.offset as i128 + shift;
                if value < 0 || value > u32::MAX as i128 {
                    return Err(fail(&format!(
                        "kext {}: section {},{} offset does not fit",
                        kext.id, section.segname, section.sectname
                    )));
                }
                value as u32
            };
            section_ops.push((seg_index, sec_index, new_addr, new_offset));
        }
        final_mach.set_segment_vmaddr(seg_index, new_vm);
        final_mach.set_segment_fileoff(seg_index, new_fo);
    }
    for (seg_index, sec_index, new_addr, new_offset) in section_ops {
        final_mach.set_section_addr(seg_index, sec_index, new_addr);
        final_mach.set_section_offset(seg_index, sec_index, new_offset);
    }
    let linkedit_index = old_segments
        .iter()
        .position(|segment| segment.name == "__LINKEDIT")
        .ok_or_else(|| fail(&format!("kext {}: has no __LINKEDIT segment", kext.id)))?;
    if !old_segments[linkedit_index].sections.is_empty() {
        return Err(fail(&format!("kext {}: __LINKEDIT has sections", kext.id)));
    }
    let slice_fileoff = kext
        .blob_slice_va
        .checked_sub(base)
        .ok_or_else(|| fail(&format!("kext {}: linkedit slice below base", kext.id)))?;
    final_mach.set_segment_vmaddr(linkedit_index, kext.blob_slice_va);
    final_mach.set_segment_fileoff(linkedit_index, slice_fileoff);
    final_mach.set_segment_filesize(linkedit_index, kext.blob_len as u64);
    final_mach.set_segment_vmsize(
        linkedit_index,
        round_up(kext.blob_len.max(1), PAGE_SIZE) as u64,
    );
    let symoff = u32::try_from(slice_fileoff + kext.blob_sym_off as u64)
        .map_err(|_| fail(&format!("kext {}: symoff overflows", kext.id)))?;
    let stroff = u32::try_from(slice_fileoff + kext.blob_str_off as u64)
        .map_err(|_| fail(&format!("kext {}: stroff overflows", kext.id)))?;
    final_mach.set_symtab(
        symoff,
        kext.old_symtab.nsyms,
        stroff,
        kext.blob_strtab.len() as u32,
    );
    for index in 0..kext.old_linkedit_data.len() {
        let cmd = kext.old_linkedit_data[index].cmd;
        let (dataoff, datasize) = match cmd {
            LC_FUNCTION_STARTS => (
                u32::try_from(slice_fileoff + kext.blob_funcs_off as u64).map_err(|_| {
                    fail(&format!(
                        "kext {}: function starts offset overflows",
                        kext.id
                    ))
                })?,
                kext.blob_funcs_len as u32,
            ),
            LC_DATA_IN_CODE if kext.blob_data_in_code_len > 0 => (
                u32::try_from(slice_fileoff + kext.blob_data_in_code_off as u64).map_err(|_| {
                    fail(&format!("kext {}: data-in-code offset overflows", kext.id))
                })?,
                kext.blob_data_in_code_len as u32,
            ),
            _ => (0, 0),
        };
        final_mach.set_linkedit_data(index, dataoff, datasize);
    }
    for index in 0..final_mach.dyld_infos.len() {
        final_mach.clear_dyld_info(index);
    }
    final_mach.clear_relocations();
    final_mach.or_flags(MH_DYLIB_IN_CACHE);
    kext.final_bytes = final_mach.bytes;
    kext.final_segments = final_mach.segments;
    Ok(())
}

fn prelink_entry(kext: &Kext, placeholder: bool) -> Plist {
    let mut dict = kext.plist.clone();
    let (load, size, kmod) = if placeholder {
        (0u64, 0u64, 0u64)
    } else {
        (
            kext.new_base,
            kext.mapped_size,
            kext.old_kmod_va + kext.delta,
        )
    };
    dict.insert(
        "_PrelinkBundlePath",
        Plist::String(kext.bundle_path.clone()),
    );
    dict.insert(
        "_PrelinkExecutableRelativePath",
        Plist::String(kext.exec_rel.clone()),
    );
    dict.insert("_PrelinkExecutableLoadAddr", Plist::HexInteger(load));
    dict.insert("_PrelinkExecutableSourceAddr", Plist::HexInteger(load));
    dict.insert("_PrelinkExecutableSize", Plist::HexInteger(size));
    dict.insert("_PrelinkKmodInfo", Plist::HexInteger(kmod));
    dict
}

fn build_prelink_xml(
    pseudos: &BTreeMap<String, Pseudo>,
    kexts: &[Kext],
    order: &[usize],
    kcid: [u8; 16],
    placeholder: bool,
) -> String {
    let mut entries = Vec::new();
    for pseudo in pseudos.values() {
        entries.push(pseudo.plist.clone());
    }
    for index in order {
        entries.push(prelink_entry(&kexts[*index], placeholder));
    }
    let root = Plist::Dict(vec![
        ("_PrelinkInfoDictionary".to_string(), Plist::Array(entries)),
        ("_PrelinkKCID".to_string(), Plist::Data(kcid.to_vec())),
    ]);
    root.to_xml()
}

#[allow(clippy::too_many_arguments)]
fn append_top_segment(
    commands: &mut Vec<u8>,
    name: &str,
    vmaddr: u64,
    vmsize: u64,
    fileoff: u64,
    filesize: u64,
    maxprot: u32,
    initprot: u32,
    sections: &[(&str, &str, u64, u64, u32)],
) {
    let mut command = vec![0u8; 72 + sections.len() * 80];
    let command_len = command.len() as u32;
    put_u32(&mut command, 0, LC_SEGMENT_64);
    put_u32(&mut command, 4, command_len);
    command[8..8 + name.len()].copy_from_slice(name.as_bytes());
    put_u64(&mut command, 24, vmaddr);
    put_u64(&mut command, 32, vmsize);
    put_u64(&mut command, 40, fileoff);
    put_u64(&mut command, 48, filesize);
    put_u32(&mut command, 56, maxprot);
    put_u32(&mut command, 60, initprot);
    put_u32(&mut command, 64, sections.len() as u32);
    for (index, (segname, sectname, addr, size, offset)) in sections.iter().enumerate() {
        let base = 72 + index * 80;
        command[base..base + sectname.len()].copy_from_slice(sectname.as_bytes());
        command[base + 16..base + 16 + segname.len()].copy_from_slice(segname.as_bytes());
        put_u64(&mut command, base + 32, *addr);
        put_u64(&mut command, base + 40, *size);
        put_u32(&mut command, base + 48, *offset);
    }
    commands.extend_from_slice(&command);
}

fn append_fileset_entry(commands: &mut Vec<u8>, id: &str, vmaddr: u64, fileoff: u64) {
    let size = round_up(32 + id.len() + 1, 8);
    let mut command = vec![0u8; size];
    put_u32(&mut command, 0, LC_FILESET_ENTRY);
    put_u32(&mut command, 4, size as u32);
    put_u64(&mut command, 8, vmaddr);
    put_u64(&mut command, 16, fileoff);
    put_u32(&mut command, 24, 32);
    command[32..32 + id.len()].copy_from_slice(id.as_bytes());
    commands.extend_from_slice(&command);
}

struct HeaderParams<'a> {
    cputype: u32,
    cpusubtype: u32,
    hdr_va: u64,
    base: u64,
    hdr_region: usize,
    info_va: u64,
    info_region: usize,
    info_section_size: usize,
    ptext_va: u64,
    ptext_region: u64,
    linkedit_va: u64,
    linkedit_region: u64,
    members: &'a [(String, u64)],
    omit_linkedit: bool,
    /// The kernel's lowest segment: listed so that the collection's lowest
    /// top-level address, which xnu counts chained addresses from, is the
    /// start of the kernel. None when its name is one of the collection's own.
    low: Option<&'a Segment>,
    /// File offset and size of the chain data, when the collection has chains.
    chain: Option<(u64, usize)>,
}

fn build_header(params: &HeaderParams) -> Result<Vec<u8>, String> {
    let mut commands = Vec::new();
    append_top_segment(
        &mut commands,
        "__TEXT",
        params.hdr_va,
        params.hdr_region as u64,
        params.hdr_va - params.base,
        params.hdr_region as u64,
        VM_PROT_READ,
        VM_PROT_READ,
        &[],
    );
    append_top_segment(
        &mut commands,
        "__PRELINK_INFO",
        params.info_va,
        params.info_region as u64,
        params.info_va - params.base,
        params.info_region as u64,
        VM_PROT_READ | VM_PROT_WRITE,
        VM_PROT_READ | VM_PROT_WRITE,
        &[(
            "__PRELINK_INFO",
            "__info",
            params.info_va,
            params.info_section_size as u64,
            (params.info_va - params.base) as u32,
        )],
    );
    append_top_segment(
        &mut commands,
        "__PRELINK_TEXT",
        params.ptext_va,
        params.ptext_region,
        params.ptext_va - params.base,
        params.ptext_region,
        VM_PROT_READ | VM_PROT_WRITE | VM_PROT_EXECUTE,
        VM_PROT_READ | VM_PROT_EXECUTE,
        &[],
    );
    if !params.omit_linkedit {
        append_top_segment(
            &mut commands,
            "__LINKEDIT",
            params.linkedit_va,
            params.linkedit_region,
            params.linkedit_va - params.base,
            params.linkedit_region,
            VM_PROT_READ,
            VM_PROT_READ,
            &[],
        );
    }
    let mut command_count = 0u32;
    if let Some(low) = params.low {
        append_top_segment(
            &mut commands,
            &low.name,
            low.vmaddr,
            low.vmsize,
            low.vmaddr - params.base,
            low.filesize,
            low.maxprot,
            low.initprot,
            &[],
        );
        command_count += 1;
    }
    if let Some((dataoff, datasize)) = params.chain {
        let mut command = vec![0u8; 16];
        put_u32(&mut command, 0, LC_DYLD_CHAINED_FIXUPS);
        put_u32(&mut command, 4, 16);
        put_u32(
            &mut command,
            8,
            u32::try_from(dataoff).map_err(|_| fail("chain data lies past 4 GiB"))?,
        );
        put_u32(&mut command, 12, datasize as u32);
        commands.extend_from_slice(&command);
        command_count += 1;
    }
    for (id, vmaddr) in params.members {
        append_fileset_entry(&mut commands, id, *vmaddr, *vmaddr - params.base);
    }
    let mut uuid = vec![0u8; 24];
    put_u32(&mut uuid, 0, LC_UUID);
    put_u32(&mut uuid, 4, 24);
    commands.extend_from_slice(&uuid);
    let header_total = 32 + commands.len();
    if header_total > params.hdr_region {
        return Err(fail(
            "collection load commands do not fit in the header region",
        ));
    }
    let mut region = vec![0u8; params.hdr_region];
    put_u32(&mut region, 0, MH_MAGIC_64);
    put_u32(&mut region, 4, params.cputype);
    put_u32(&mut region, 8, params.cpusubtype);
    put_u32(&mut region, 12, MH_FILESET);
    let ncmds = (if params.omit_linkedit { 3u32 } else { 4u32 })
        + command_count
        + params.members.len() as u32
        + 1;
    put_u32(&mut region, 16, ncmds);
    put_u32(&mut region, 20, commands.len() as u32);
    put_u32(&mut region, 24, 0);
    put_u32(&mut region, 28, 0);
    region[32..32 + commands.len()].copy_from_slice(&commands);
    Ok(region)
}

fn insert_import(
    visible: &mut HashMap<String, u64>,
    name: String,
    value: u64,
    kext_id: &str,
) -> Result<(), String> {
    if let Some(old) = visible.get(&name) {
        if *old != value {
            return Err(fail(&format!(
                "kext {kext_id}: libraries export {name} at two different addresses"
            )));
        }
        return Ok(());
    }
    visible.insert(name, value);
    Ok(())
}

pub fn build(options: &BuildOptions) -> Result<BuildOutput, String> {
    let kernel_bytes = fs::read(&options.kernel).map_err(|error| {
        fail(&format!(
            "cannot read kernel {}: {error}",
            options.kernel.display()
        ))
    })?;
    let kernel_name = options
        .kernel
        .file_name()
        .map(|name| name.to_string_lossy().into_owned())
        .unwrap_or_else(|| "kernel".to_string());
    build_inner(
        kernel_bytes,
        &kernel_name,
        options.pseudo.as_deref(),
        &options.kexts,
        &options.arch,
        options.unsafe_omit_linkedit,
    )
}

pub fn build_inner(
    kernel_bytes: Vec<u8>,
    kernel_name: &str,
    pseudo_path: Option<&Path>,
    kext_paths: &[PathBuf],
    arch: &str,
    unsafe_omit_linkedit: bool,
) -> Result<BuildOutput, String> {
    if unsafe_omit_linkedit && !cfg!(feature = "negative-fixtures") {
        return Err(fail(
            "--unsafe-omit-linkedit exists only with the negative-fixtures feature",
        ));
    }
    if arch == "arm64" {
        if unsafe_omit_linkedit {
            return Err(fail(
                "--unsafe-omit-linkedit is an x86_64 negative fixture only",
            ));
        }
        return arm64::build(kernel_bytes, kernel_name, pseudo_path, kext_paths);
    }
    let base = X86_KERNEL_BASE;
    let mut kernel = MachFile::parse(kernel_name, kernel_bytes)?;
    let (_, kernel_ext) = validate_kernel(&kernel, arch, base)?;
    let sets = match kernel.section("__LINKINFO", "__symbolsets") {
        Some(section) => {
            let bytes = kernel.section_bytes(section)?;
            let plist = Plist::parse(bytes)
                .map_err(|error| fail(&format!("kernel __LINKINFO,__symbolsets: {error}")))?;
            parse_symbol_sets(&plist, &kernel_ext)?
        }
        None if kext_paths.is_empty() => SymbolSets {
            sets: HashMap::new(),
            weak_fallback: "_gOSKextUnresolved".to_string(),
        },
        None => return Err(fail("kernel has no __LINKINFO,__symbolsets section")),
    };
    let mut pseudos = load_pseudo(pseudo_path)?;
    check_pseudo_versions(&pseudos, &sets)?;
    let (mut kexts, order) = load_members(kext_paths, kernel.cputype, &mut pseudos, &sets)?;
    for kext in &kexts {
        if !kext
            .old_segments
            .iter()
            .any(|segment| segment.name == "__LINKEDIT")
        {
            return Err(fail(&format!(
                "kext {}: has no __LINKEDIT segment",
                kext.id
            )));
        }
    }
    let kernel_old_segments = kernel.segments.clone();
    let kernel_rewrite = rewrite_kernel(&mut kernel, base)?;
    let hdr_va = align_up_u64(kernel_rewrite.kernel_end_va, PAGE_SIZE as u64);
    let top_segment_commands = if unsafe_omit_linkedit { 3usize } else { 4usize };
    // The four segments of the collection, the kernel's lowest segment, the
    // chain command and the UUID.
    let mut cmds_estimate = (top_segment_commands + 1) * 72 + 80 + 16 + 24;
    let kernel_entry_size = round_up(32 + "com.apple.kernel".len() + 1, 8);
    cmds_estimate += kernel_entry_size;
    for index in &order {
        cmds_estimate += round_up(32 + kexts[*index].id.len() + 1, 8);
    }
    let hdr_region = round_up(32 + cmds_estimate, PAGE_SIZE);
    let info_va = hdr_va + hdr_region as u64;
    let placeholder_xml = build_prelink_xml(&pseudos, &kexts, &order, [0u8; 16], true);
    let xml_len = placeholder_xml.len();
    let info_section_size = xml_len + 1;
    let info_region = round_up(info_section_size, PAGE_SIZE);
    let ptext_va = info_va + info_region as u64;

    let mut cursor_va = ptext_va;
    for (position, index) in order.iter().enumerate() {
        let kext = &mut kexts[*index];
        let final_base = align_up_u64(cursor_va, PAGE_SIZE as u64);
        let old_base = kext.old_base;
        let mut mapped_size = 0u64;
        for segment in &kext.old_segments {
            if segment.name == "__LINKEDIT" {
                continue;
            }
            if segment.vmaddr < old_base {
                return Err(fail(&format!(
                    "kext {}: segment {} lies below the first segment",
                    kext.id, segment.name
                )));
            }
            mapped_size = mapped_size.max(segment.vmaddr - old_base + segment.vmsize);
        }
        if mapped_size == 0 {
            return Err(fail(&format!("kext {}: has no mapped segments", kext.id)));
        }
        if mapped_size >= (1u64 << 32) {
            return Err(fail(&format!(
                "kext {}: mapped size 0x{mapped_size:x} does not fit _PrelinkExecutableSize",
                kext.id
            )));
        }
        let delta = final_base
            .checked_sub(old_base)
            .ok_or_else(|| fail(&format!("kext {}: placement below link address", kext.id)))?;
        kext.new_base = final_base;
        kext.delta = delta;
        kext.mapped_size = mapped_size;
        kext.placement_index = position;
        cursor_va = final_base + align_up_u64(mapped_size, PAGE_SIZE as u64);
    }
    let ptext_end = cursor_va;
    let ptext_region = ptext_end - ptext_va;
    let linkedit_va = align_up_u64(ptext_end, PAGE_SIZE as u64);
    let mut linkedit_cursor = 0usize;
    for index in &order {
        let kext = &mut kexts[*index];
        prepare_linkedit_blobs(kext)?;
        let slice_off = round_up(linkedit_cursor, PAGE_SIZE);
        kext.blob_slice_off = slice_off;
        kext.blob_slice_va = linkedit_va + slice_off as u64;
        linkedit_cursor = slice_off + round_up(kext.blob_len.max(1), PAGE_SIZE);
    }
    // Every kext is in __PRELINK_TEXT, the third top-level segment, and its
    // places are chained there; the kernel proper keeps its own relocation
    // records, which the loader applies (BOOT-TRUST.md section 10).
    // xnu counts a chained address from the collection's lowest top-level
    // segment. The header lies above the kernel (ADR-86), so the kernel's
    // lowest segment, __HIB in xnu, is listed beside the collection's own
    // four. A kernel whose lowest segment has one of their names cannot be
    // listed: xnu finds the collection's __TEXT and __LINKEDIT by name. Its
    // kexts can then hold no address below the header, and a kext that does
    // is refused where its chain is written.
    let low = kernel
        .segments
        .iter()
        .filter(|segment| segment.vmsize != 0)
        .min_by_key(|segment| segment.vmaddr)
        .filter(|segment| {
            !["__TEXT", "__PRELINK_INFO", "__PRELINK_TEXT", "__LINKEDIT"]
                .contains(&segment.name.as_str())
        })
        .cloned();
    let chain_base = low.as_ref().map_or(hdr_va, |segment| segment.vmaddr);
    let chain_segments = top_segment_commands + usize::from(low.is_some());
    let chain_regions = [chain::Region {
        index: 2,
        vmaddr: ptext_va,
        vmsize: ptext_region,
    }];
    let chain_size = chain::blob_size(
        &chain::Frame {
            header_va: hdr_va,
            file_va: base,
            target_base: chain_base,
            end_va: 0,
            page_size: PAGE_SIZE as u64,
            format: chain::PTR_X86_64_KERNEL_CACHE,
            segment_count: chain_segments,
        },
        &chain_regions,
    )?;
    let chain_slice_off = round_up(linkedit_cursor, PAGE_SIZE);
    if !unsafe_omit_linkedit {
        linkedit_cursor = chain_slice_off + round_up(chain_size, PAGE_SIZE);
    }
    let linkedit_region = if unsafe_omit_linkedit {
        0u64
    } else {
        round_up(linkedit_cursor.max(PAGE_SIZE), PAGE_SIZE) as u64
    };
    let total_end_va = linkedit_va + linkedit_region;
    if total_end_va > base + 0x1_0000_0000 {
        return Err(fail("collection does not fit below 4 GiB physical"));
    }
    let file_size = usize::try_from(total_end_va - base)
        .map_err(|_| fail("collection file size overflows this host"))?;

    let dep_index: HashMap<String, usize> = kexts
        .iter()
        .enumerate()
        .map(|(index, kext)| (kext.id.clone(), index))
        .collect();
    let export_maps: Vec<HashMap<String, u64>> = kexts.iter().map(kext_final_exports).collect();
    let mut member_logs: Vec<Vec<String>> = vec![Vec::new(); kexts.len()];
    for index in &order {
        let kext = &mut kexts[*index];
        let mut visible = HashMap::new();
        for (library, _, _) in &kext.libs {
            if let Some(set) = sets.sets.get(library) {
                for entry in &set.entries {
                    insert_import(&mut visible, entry.name.clone(), entry.value, &kext.id)?;
                }
            } else if let Some(other) = dep_index.get(library) {
                if *other != *index {
                    for (name, value) in &export_maps[*other] {
                        insert_import(&mut visible, name.clone(), *value, &kext.id)?;
                    }
                }
            } else if pseudos.contains_key(library) {
                // Codeless pseudo-kext without a symbol set exports nothing.
            }
        }
        let (working, log) = relocate_kext(kext, &visible, &sets, &kernel_ext, base)?;
        finish_kext(kext, base, working)?;
        member_logs[*index] = log.lines;
    }
    let final_xml = build_prelink_xml(&pseudos, &kexts, &order, [0u8; 16], false);
    if final_xml.len() != xml_len {
        return Err(fail(
            "prelink plist changed length between placeholder and final generation",
        ));
    }
    let mut members: Vec<(String, u64)> = Vec::new();
    members.push(("com.apple.kernel".to_string(), kernel_rewrite.header_va));
    for index in &order {
        members.push((kexts[*index].id.clone(), kexts[*index].new_base));
    }
    let header_params = HeaderParams {
        cputype: kernel.cputype,
        cpusubtype: kernel.cpusubtype,
        hdr_va,
        base,
        hdr_region,
        info_va,
        info_region,
        info_section_size,
        ptext_va,
        ptext_region,
        linkedit_va,
        linkedit_region,
        members: &members,
        omit_linkedit: unsafe_omit_linkedit,
        low: low.as_ref(),
        chain: (!unsafe_omit_linkedit)
            .then_some((linkedit_va - base + chain_slice_off as u64, chain_size)),
    };
    let header_bytes = build_header(&header_params)?;
    let mut file = vec![0u8; file_size];
    for segment in &kernel_old_segments {
        if segment.filesize == 0 {
            continue;
        }
        let src_start = segment.fileoff as usize;
        let src_len = segment.filesize as usize;
        let src_end = src_start
            .checked_add(src_len)
            .filter(|end| *end <= kernel.bytes.len())
            .ok_or_else(|| {
                fail(&format!(
                    "kernel segment {} runs past the file",
                    segment.name
                ))
            })?;
        let dest = usize::try_from(segment.vmaddr - base)
            .map_err(|_| fail("kernel segment file offset overflows"))?;
        if dest + src_len > file.len() {
            return Err(fail(&format!(
                "kernel segment {} runs past the collection",
                segment.name
            )));
        }
        file[dest..dest + src_len].copy_from_slice(&kernel.bytes[src_start..src_end]);
    }
    let hdr_off = usize::try_from(hdr_va - base).unwrap();
    file[hdr_off..hdr_off + hdr_region].copy_from_slice(&header_bytes);
    let info_off = usize::try_from(info_va - base).unwrap();
    file[info_off..info_off + final_xml.len()].copy_from_slice(final_xml.as_bytes());
    file[info_off + final_xml.len()] = 0;
    for index in &order {
        let kext = &kexts[*index];
        for (old_segment, new_segment) in kext.old_segments.iter().zip(kext.final_segments.iter()) {
            if old_segment.name == "__LINKEDIT" || old_segment.filesize == 0 {
                continue;
            }
            let src_start = old_segment.fileoff as usize;
            let src_len = old_segment.filesize as usize;
            let src_end = src_start + src_len;
            let dest = new_segment.fileoff as usize;
            if src_end > kext.final_bytes.len() || dest + src_len > file.len() {
                return Err(fail(&format!(
                    "kext {}: segment {} copy runs out of bounds",
                    kext.id, old_segment.name
                )));
            }
            file[dest..dest + src_len].copy_from_slice(&kext.final_bytes[src_start..src_end]);
        }
    }
    if !unsafe_omit_linkedit {
        for index in &order {
            let kext = &kexts[*index];
            let dest = usize::try_from(kext.blob_slice_va - base).unwrap();
            let end = dest
                .checked_add(kext.blob_len)
                .filter(|end| *end <= file.len())
                .ok_or_else(|| {
                    fail(&format!(
                        "kext {}: linkedit slice runs out of bounds",
                        kext.id
                    ))
                })?;
            file[dest + kext.blob_sym_off..dest + kext.blob_sym_off + kext.symtab_blob.len()]
                .copy_from_slice(&kext.symtab_blob);
            file[dest + kext.blob_str_off..dest + kext.blob_str_off + kext.blob_strtab.len()]
                .copy_from_slice(&kext.blob_strtab);
            if kext.blob_funcs_len > 0 {
                file[dest + kext.blob_funcs_off..dest + kext.blob_funcs_off + kext.blob_funcs_len]
                    .copy_from_slice(&kext.blob_funcs);
            }
            if kext.blob_data_in_code_len > 0 {
                file[dest + kext.blob_data_in_code_off
                    ..dest + kext.blob_data_in_code_off + kext.blob_data_in_code_len]
                    .copy_from_slice(&kext.blob_data_in_code);
            }
            let _ = end;
        }
    }
    if !unsafe_omit_linkedit {
        let sites: Vec<u64> = order
            .iter()
            .flat_map(|index| kexts[*index].fixup_sites.iter().copied())
            .collect();
        let blob = chain::write(
            &mut file,
            &chain::Frame {
                header_va: hdr_va,
                file_va: base,
                target_base: chain_base,
                end_va: total_end_va,
                page_size: PAGE_SIZE as u64,
                format: chain::PTR_X86_64_KERNEL_CACHE,
                segment_count: chain_segments,
            },
            &chain_regions,
            &sites,
        )?;
        let dest = usize::try_from(linkedit_va - base).unwrap() + chain_slice_off;
        file[dest..dest + blob.len()].copy_from_slice(&blob);
    }
    let digest = sha256(&file);
    let mut kcid = [0u8; 16];
    kcid.copy_from_slice(&digest[..16]);
    kcid[6] = (kcid[6] & 0x0f) | 0x80;
    kcid[8] = (kcid[8] & 0x3f) | 0x80;
    patch_uuid(&mut file[hdr_off..hdr_off + hdr_region], kcid)?;
    let kcid_xml = build_prelink_xml(&pseudos, &kexts, &order, kcid, false);
    if kcid_xml.len() != xml_len {
        return Err(fail("prelink plist changed length when writing KCID"));
    }
    file[info_off..info_off + kcid_xml.len()].copy_from_slice(kcid_xml.as_bytes());
    file[info_off + kcid_xml.len()] = 0;
    if !unsafe_omit_linkedit {
        crate::check::check_collection(&file)?;
    }
    let mut map = String::new();
    map.push_str(&format!(
        "collection {} bytes, base 0x{base:016x}\n",
        file.len()
    ));
    map.push_str(&format!(
        "  header       0x{hdr_va:016x} size 0x{hdr_region:x}\n"
    ));
    map.push_str(&format!(
        "  prelink_info 0x{info_va:016x} size 0x{info_region:x}\n"
    ));
    map.push_str(&format!(
        "  prelink_text 0x{ptext_va:016x} size 0x{ptext_region:x}\n"
    ));
    map.push_str(&format!(
        "  linkedit     0x{linkedit_va:016x} size 0x{linkedit_region:x}\n"
    ));
    map.push_str(&format!(
        "  kernel       0x{:016x} file 0x{:x}\n",
        kernel_rewrite.header_va,
        kernel_rewrite.header_va - base
    ));
    for index in &order {
        let kext = &kexts[*index];
        map.push_str(&format!(
            "  kext {:<48} 0x{:016x} size 0x{:x} id {}\n",
            kext.exec_name, kext.new_base, kext.mapped_size, kext.id
        ));
        for line in &member_logs[*index] {
            map.push_str(line);
            map.push('\n');
        }
    }
    let uuid_text = kcid
        .iter()
        .map(|byte| format!("{byte:02x}"))
        .collect::<String>();
    let summary = format!(
        "collection: {} members, {} bytes, KCID {uuid_text}",
        members.len(),
        file.len()
    );
    Ok(BuildOutput {
        bytes: file,
        map,
        summary,
    })
}

fn patch_uuid(header: &mut [u8], uuid: [u8; 16]) -> Result<(), String> {
    let ncmds = rd32(header, 16) as usize;
    let mut offset = 32usize;
    for _ in 0..ncmds {
        if offset + 8 > header.len() {
            return Err(fail("collection header load commands are truncated"));
        }
        let cmd = rd32(header, offset);
        let size = rd32(header, offset + 4) as usize;
        if size < 8 || offset + size > header.len() {
            return Err(fail("collection header load command has a bad size"));
        }
        if cmd == LC_UUID && size >= 24 {
            header[offset + 8..offset + 24].copy_from_slice(&uuid);
            return Ok(());
        }
        offset += size;
    }
    Err(fail("collection header has no LC_UUID"))
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::check::check_collection;
    use crate::testkit::*;
    use std::sync::atomic::{AtomicUsize, Ordering};

    static NEXT_DIR: AtomicUsize = AtomicUsize::new(0);

    const KERNEL_TEXT_VA: u64 = X86_KERNEL_BASE + 0x10_0000;
    const KERNEL_PRINT_VA: u64 = KERNEL_TEXT_VA + 0x300;
    const KEXT_ID: &str = "org.graphyx.testkext";
    const KPI_ID: &str = "org.graphyx.testkernel.kpi";

    struct TestDir {
        path: PathBuf,
    }

    impl TestDir {
        fn new(tag: &str) -> TestDir {
            let path = std::env::temp_dir().join(format!(
                "forge-kernelcache-{}-{}-{}",
                std::process::id(),
                tag,
                NEXT_DIR.fetch_add(1, Ordering::SeqCst)
            ));
            fs::create_dir_all(&path).unwrap();
            TestDir { path }
        }

        fn write(&self, rel: &str, bytes: &[u8]) -> PathBuf {
            let path = self.path.join(rel);
            if let Some(parent) = path.parent() {
                fs::create_dir_all(parent).unwrap();
            }
            fs::write(&path, bytes).unwrap();
            path
        }
    }

    impl Drop for TestDir {
        fn drop(&mut self) {
            let _ = fs::remove_dir_all(&self.path);
        }
    }

    fn symbol_sets_xml(id: &str, version: &str, compat: &str, symbols: &[&str]) -> String {
        let entries = symbols
            .iter()
            .map(|name| format!("<dict><key>SymbolName</key><string>{name}</string></dict>"))
            .collect::<Vec<_>>()
            .join("");
        format!(
            "<?xml version=\"1.0\" encoding=\"UTF-8\"?><plist version=\"1.0\"><dict>\
<key>SymbolsSets</key><array><dict>\
<key>CFBundleIdentifier</key><string>{id}</string>\
<key>CFBundleVersion</key><string>{version}</string>\
<key>OSBundleCompatibleVersion</key><string>{compat}</string>\
<key>Symbols</key><array>{entries}</array>\
</dict></array>\
<key>WeakRefFallbackSymbol</key><dict><key>SymbolName</key><string>_gOSKextUnresolved</string></dict>\
</dict></plist>"
        )
    }

    fn kernel_fixture() -> Vec<u8> {
        kernel_fixture_with(&[
            ("_tk_print", KERNEL_PRINT_VA),
            ("_gOSKextUnresolved", KERNEL_PRINT_VA + 8),
        ])
    }

    fn kernel_fixture_with(symbols: &[(&str, u64)]) -> Vec<u8> {
        let xml = symbol_sets_xml(
            KPI_ID,
            "1.0",
            "1.0",
            &symbols.iter().map(|(name, _)| *name).collect::<Vec<_>>(),
        );
        kernel_fixture_with_xml(&xml, symbols)
    }

    fn kernel_fixture_with_xml(xml: &str, symbols: &[(&str, u64)]) -> Vec<u8> {
        kernel_fixture_shaped(xml, symbols, true)
    }

    /// `low`: as in xnu, a segment below the one that holds the header.
    fn kernel_fixture_shaped(xml: &str, symbols: &[(&str, u64)], low: bool) -> Vec<u8> {
        let body = vec![0x90u8; 32];
        let mut spec = FixtureSpec::new(MH_EXECUTE).segment(
            SegmentSpec::new("__TEXT", KERNEL_TEXT_VA, 5, 5, &body).section(
                "__text",
                0,
                body.len(),
            ),
        );
        if low {
            spec = spec.segment(SegmentSpec::new(
                "__HIB",
                X86_KERNEL_BASE + 0xf_0000,
                5,
                5,
                &[0x90u8; 16],
            ));
        }
        let mut spec = spec
            .segment(
                SegmentSpec::new(
                    "__LINKINFO",
                    X86_KERNEL_BASE + 0x12_0000,
                    1,
                    1,
                    xml.as_bytes(),
                )
                .section("__symbolsets", 0, xml.len()),
            )
            .segment(SegmentSpec::new(
                "__LINKEDIT",
                X86_KERNEL_BASE + 0x13_0000,
                1,
                1,
                &[],
            ))
            .uuid([
                0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x47, 0x08, 0x89, 0x0a, 0x0b, 0x0c, 0x0d, 0x0e,
                0x0f, 0x10,
            ]);
        for (name, value) in symbols {
            spec = spec.symbol(name, N_SECT | N_EXT, 1, 0, *value);
        }
        spec.build()
    }

    fn bundle_info_xml(id: &str, exe: &str, libraries: &[(&str, &str)]) -> String {
        let libs = libraries
            .iter()
            .map(|(name, version)| format!("<key>{name}</key><string>{version}</string>"))
            .collect::<Vec<_>>()
            .join("");
        format!(
            "<?xml version=\"1.0\" encoding=\"UTF-8\"?><plist version=\"1.0\"><dict>\
<key>CFBundleIdentifier</key><string>{id}</string>\
<key>CFBundleVersion</key><string>1.0</string>\
<key>OSBundleCompatibleVersion</key><string>1.0</string>\
<key>CFBundlePackageType</key><string>KEXT</string>\
<key>CFBundleExecutable</key><string>{exe}</string>\
<key>OSBundleLibraries</key><dict>{libs}</dict>\
</dict></plist>"
        )
    }

    fn kext_fixture_with(
        undefined_symbol: &str,
        uuid: Option<[u8; 16]>,
        define_kmod: bool,
        chained: bool,
    ) -> Vec<u8> {
        let mut data = vec![0u8; 0x120];
        put_i32(&mut data, 8, 1);
        data[16..24].copy_from_slice(b"testkext");
        data[80..88].copy_from_slice(b"1.0\0\0\0\0\0");
        put_u64(&mut data, 172, 196);
        put_u64(&mut data, 0x100, 0x1108);
        let text_body = vec![0x90u8; 32];
        let mut spec = FixtureSpec::new(MH_KEXT_BUNDLE)
            .segment(SegmentSpec::new("__TEXT", 0, 5, 5, &text_body).section(
                "__text",
                0,
                text_body.len(),
            ))
            .segment(SegmentSpec::new("__DATA", 0x1000, 3, 3, &data).section(
                "__data",
                0,
                data.len(),
            ))
            .segment(SegmentSpec::new("__LINKEDIT", 0x2000, 1, 1, &[]))
            .symbol(undefined_symbol, N_UNDF | N_EXT, 0, 0, 0)
            .symbol("_testkext_symbol", N_SECT | N_EXT, 1, 0, 0x300)
            .locreloc(
                0x1100,
                reloc_info(0, false, 3, false, X86_64_RELOC_UNSIGNED),
            )
            .extreloc(0x1108, reloc_info(0, false, 3, true, X86_64_RELOC_UNSIGNED))
            .extreloc(0x1110, reloc_info(0, true, 2, true, X86_64_RELOC_BRANCH));
        if define_kmod {
            spec = spec.symbol("_kmod_info", N_SECT | N_EXT, 2, 0, 0x1000);
        }
        if let Some(uuid) = uuid {
            spec = spec.uuid(uuid);
        }
        if chained {
            spec = spec.command(linkedit_command(LC_DYLD_CHAINED_FIXUPS, 0, 0));
        }
        spec.build()
    }

    fn fixture_uuid() -> [u8; 16] {
        let mut uuid = [0x20u8; 16];
        uuid[6] = 0x40;
        uuid[8] = 0x80;
        uuid
    }

    fn kext_fixture(undefined_symbol: &str) -> Vec<u8> {
        kext_fixture_with(undefined_symbol, Some(fixture_uuid()), true, false)
    }

    fn write_kext(
        dir: &TestDir,
        bundle: &str,
        id: &str,
        exe: &str,
        binary: &[u8],
        libraries: &[(&str, &str)],
    ) -> PathBuf {
        let root = dir.path.join(bundle);
        let plist = bundle_info_xml(id, exe, libraries);
        fs::create_dir_all(root.join("Contents").join("MacOS")).unwrap();
        fs::write(root.join("Contents").join("Info.plist"), plist).unwrap();
        fs::write(root.join("Contents").join("MacOS").join(exe), binary).unwrap();
        root
    }

    fn write_pseudo(dir: &TestDir, id: &str, version: &str, compat: &str) -> PathBuf {
        let root = dir
            .path
            .join("PlugIns")
            .join(format!("{id}.kext"))
            .join("Contents");
        fs::create_dir_all(&root).unwrap();
        let plist = format!(
            "<?xml version=\"1.0\" encoding=\"UTF-8\"?><plist version=\"1.0\"><dict>\
<key>CFBundleIdentifier</key><string>{id}</string>\
<key>CFBundleVersion</key><string>{version}</string>\
<key>OSBundleCompatibleVersion</key><string>{compat}</string>\
<key>CFBundlePackageType</key><string>KEXT</string>\
</dict></plist>"
        );
        fs::write(root.join("Info.plist"), plist).unwrap();
        dir.path.join("PlugIns")
    }

    fn build_collection(
        kernel: Vec<u8>,
        pseudo: Option<&Path>,
        kexts: Vec<PathBuf>,
    ) -> Result<BuildOutput, String> {
        build_inner(kernel, "kernel", pseudo, &kexts, "x86_64", false)
    }

    fn find_header(bytes: &[u8]) -> usize {
        let mut offset = 0usize;
        while offset + 32 <= bytes.len() {
            if rd32(bytes, offset) == MH_MAGIC_64 && rd32(bytes, offset + 12) == MH_FILESET {
                return offset;
            }
            offset += PAGE_SIZE;
        }
        panic!("no collection header found");
    }

    fn prelink_xml(bytes: &[u8]) -> String {
        let hdr = find_header(bytes);
        let top = MachFile::parse_at("collection", bytes.to_vec(), hdr).unwrap();
        let section = top.section("__PRELINK_INFO", "__info").unwrap();
        let raw = &bytes[section.offset as usize..section.offset as usize + section.size as usize];
        let end = raw.iter().position(|byte| *byte == 0).unwrap();
        String::from_utf8(raw[..end].to_vec()).unwrap()
    }

    #[test]
    fn zero_kext_collection_is_valid_and_deterministic() {
        let out = build_collection(kernel_fixture(), None, Vec::new()).unwrap();
        check_collection(&out.bytes).unwrap();
        let again = build_collection(kernel_fixture(), None, Vec::new()).unwrap();
        assert_eq!(out.bytes, again.bytes);
        assert!(out.map.contains("prelink_info"));
        assert!(out.summary.contains("1 members"));
        assert!(out.summary.contains("KCID"));
        let hdr = find_header(&out.bytes);
        let top = MachFile::parse_at("collection", out.bytes.clone(), hdr).unwrap();
        assert_eq!(top.filesets.len(), 1);
        assert_eq!(top.filesets[0].entry_id, "com.apple.kernel");
        assert_eq!(top.segment("__PRELINK_TEXT").unwrap().vmsize, 0);
    }

    #[test]
    fn one_kext_collection_relocates_binds_and_checks() {
        let dir = TestDir::new("one-kext");
        let kext = write_kext(
            &dir,
            "testkext.kext",
            KEXT_ID,
            "testkext",
            &kext_fixture("_tk_print"),
            &[(KPI_ID, "1.0")],
        );
        let pseudo = write_pseudo(&dir, KPI_ID, "1.0", "1.0");
        let out = build_collection(kernel_fixture(), Some(&pseudo), vec![kext]).unwrap();
        check_collection(&out.bytes).unwrap();

        let hdr = find_header(&out.bytes);
        let top = MachFile::parse_at("collection", out.bytes.clone(), hdr).unwrap();
        assert_eq!(top.filesets.len(), 2);
        let entry = &top.filesets[1];
        assert_eq!(entry.entry_id, KEXT_ID);
        let new_base = entry.vmaddr;
        assert!(
            new_base > KERNEL_TEXT_VA + 0x20000,
            "new_base=0x{new_base:x}"
        );
        let member =
            MachFile::parse_at(KEXT_ID, out.bytes.clone(), entry.fileoff as usize).unwrap();
        assert_eq!(member.flags & MH_DYLIB_IN_CACHE, MH_DYLIB_IN_CACHE);
        let text = member.segment("__TEXT").unwrap();
        assert_eq!(text.vmaddr, new_base);

        let read_at = |va: u64| (va - X86_KERNEL_BASE) as usize;
        // The file holds the kext's two addresses chained, and kmod_info's
        // address plain, because xnu moves that one by hand; xnu's walk at slide 0
        // gives the addresses themselves, and changes nothing else.
        let walked = crate::check::resolve_chains(&out.bytes).unwrap();
        let mut differing = Vec::new();
        for at in (0..out.bytes.len()).step_by(8) {
            if out.bytes[at..at + 8] != walked[at..at + 8] {
                differing.push(at);
            }
        }
        assert_eq!(
            differing,
            [read_at(new_base + 0x1100), read_at(new_base + 0x1108)]
        );
        assert_eq!(top.linkedit_data.len(), 1);
        assert_eq!(top.linkedit_data[0].cmd, LC_DYLD_CHAINED_FIXUPS);
        let kmod = &walked[read_at(new_base + 0x1000)..read_at(new_base + 0x1000) + 196];
        assert_eq!(rd_i32(kmod, 8), 1);
        assert_eq!(rd64(kmod, 156), new_base);
        assert_eq!(rd64(kmod, 164), 0x2000);
        assert_eq!(rd64(&walked, read_at(new_base + 0x1100)), new_base + 0x1108);
        assert_eq!(rd64(&walked, read_at(new_base + 0x1108)), KERNEL_PRINT_VA);
        let branch = rd_i32(&out.bytes, read_at(new_base + 0x1110)) as i64;
        let expected = KERNEL_PRINT_VA as i64 - (new_base as i64 + 0x1110 + 4);
        assert_eq!(branch, expected);

        let symbols = member.symbols().unwrap();
        let exported = symbols
            .iter()
            .find(|symbol| symbol.name == "_testkext_symbol")
            .unwrap();
        assert_eq!(exported.n_value, new_base + 0x300);

        let xml = prelink_xml(&out.bytes);
        assert!(xml.contains(KEXT_ID));
        assert!(xml.contains(KPI_ID));
        assert!(xml.contains("_PrelinkExecutableLoadAddr"));
        assert!(xml.contains("_PrelinkKmodInfo"));
        assert!(xml.contains("_PrelinkKCID"));
        assert_eq!(xml.matches("_PrelinkBundlePath").count(), 1);
    }

    #[test]
    fn a_kext_may_link_against_two_others() {
        let dir = TestDir::new("two-libraries");
        let ids = ["org.graphyx.a", "org.graphyx.b", "org.graphyx.c"];
        let kexts = ids
            .iter()
            .enumerate()
            .map(|(index, id)| {
                let mut libraries = vec![(KPI_ID, "1.0")];
                if index == 2 {
                    libraries.extend([(ids[0], "1.0"), (ids[1], "1.0")]);
                }
                let name = &id[12..];
                let file = format!("{name}.kext");
                // Each has a function of its own beside the names all kexts have.
                let mut binary = kext_fixture("_tk_print");
                let symbol = b"_testkext_symbol";
                let at = binary
                    .windows(symbol.len())
                    .position(|bytes| bytes == symbol)
                    .unwrap();
                binary[at + symbol.len() - 1] = name.as_bytes()[0];
                write_kext(&dir, &file, id, name, &binary, &libraries)
            })
            .collect();
        let pseudo = write_pseudo(&dir, KPI_ID, "1.0", "1.0");
        let out = build_collection(kernel_fixture(), Some(&pseudo), kexts).unwrap();
        check_collection(&out.bytes).unwrap();
    }

    fn write_codeless(
        dir: &TestDir,
        bundle: &str,
        id: &str,
        libraries: &[(&str, &str)],
    ) -> PathBuf {
        let root = dir.path.join(bundle);
        let plist = bundle_info_xml(id, "none", libraries).replace(
            "<key>CFBundleExecutable</key><string>none</string>",
            "<key>IOKitPersonalities</key><dict><key>Keys</key><dict/></dict>",
        );
        fs::create_dir_all(root.join("Contents")).unwrap();
        fs::write(root.join("Contents").join("Info.plist"), plist).unwrap();
        root
    }

    #[test]
    fn a_kext_without_code_is_an_entry_and_no_member() {
        let dir = TestDir::new("codeless");
        let binary = kext_fixture("_tk_print");
        let family = write_kext(&dir, "f.kext", KEXT_ID, "f", &binary, &[(KPI_ID, "1.0")]);
        let pseudo = write_pseudo(&dir, KPI_ID, "1.0", "1.0");
        let build = |rules: &PathBuf| {
            build_collection(
                kernel_fixture(),
                Some(&pseudo),
                vec![rules.clone(), family.clone()],
            )
        };

        let needs = [(KEXT_ID, "1.0"), (KPI_ID, "1.0")];
        let rules = write_codeless(&dir, "rules.kext", "org.graphyx.rules", &needs);
        let out = build(&rules).unwrap();
        check_collection(&out.bytes).unwrap();
        let xml = prelink_xml(&out.bytes);
        assert_eq!(xml.matches("IOKitPersonalities").count(), 1);
        assert!(xml.contains("/System/Library/Extensions/rules.kext"));
        assert_eq!(xml.matches("_PrelinkExecutableLoadAddr").count(), 1);

        let absent = [("org.example.absent", "1.0")];
        let rules = write_codeless(&dir, "absent.kext", "org.graphyx.rules", &absent);
        let err = build(&rules).unwrap_err();
        assert!(err.contains("missing library org.example.absent"), "{err}");

        let newer = [(KEXT_ID, "2.0")];
        let rules = write_codeless(&dir, "newer.kext", "org.graphyx.rules", &newer);
        let err = build(&rules).unwrap_err();
        assert!(err.contains("version too new"), "{err}");

        for id in [KEXT_ID, KPI_ID] {
            let rules = write_codeless(&dir, &format!("{id}-2.kext"), id, &[]);
            let err = build(&rules).unwrap_err();
            assert!(err.contains("duplicate kext id"), "{err}");
        }

        let rules = write_codeless(&dir, "forgotten.kext", "org.graphyx.rules", &needs);
        fs::create_dir_all(rules.join("Contents").join("MacOS")).unwrap();
        let err = build(&rules).unwrap_err();
        assert!(err.contains("no CFBundleExecutable"), "{err}");
    }

    #[test]
    fn a_kext_without_code_that_would_be_lost_is_refused() {
        let dir = TestDir::new("codeless-lost");
        let binary = kext_fixture("_tk_print");
        let pseudo = write_pseudo(&dir, KPI_ID, "1.0", "1.0");
        let kpi = [(KPI_ID, "1.0")];
        let edit = |root: &Path, from: &str, to: &str| {
            let path = root.join("Contents").join("Info.plist");
            let text = fs::read_to_string(&path).unwrap();
            assert!(text.contains(from), "{text}");
            fs::write(&path, text.replace(from, to)).unwrap();
        };
        let refused = |kexts: Vec<PathBuf>, why: &str| {
            let err = build_collection(kernel_fixture(), Some(&pseudo), kexts).unwrap_err();
            assert!(err.contains(why), "{err}");
        };

        let darwin = write_codeless(&dir, "darwin.kext", "org.graphyx.a", &kpi);
        edit(
            &darwin,
            "<key>CFBundleVersion</key><string>1.0<",
            "<key>CFBundleVersion</key><string>12377.121.6<",
        );
        refused(vec![darwin], "not a valid OSKext version");

        let idle = write_codeless(&dir, "idle.kext", "org.graphyx.a", &kpi);
        edit(
            &idle,
            "<dict><key>Keys</key><dict/></dict>",
            "<dict></dict>",
        );
        refused(vec![idle], "no IOKitPersonalities");

        let a = write_codeless(&dir, "a.kext", "org.graphyx.a", &[("org.graphyx.b", "1.0")]);
        let b = write_codeless(&dir, "b.kext", "org.graphyx.b", &[("org.graphyx.a", "1.0")]);
        refused(vec![a, b], "dependency cycle");

        let rules = write_codeless(&dir, "rules.kext", "org.graphyx.a", &[(KEXT_ID, "1.0")]);
        let needs = [(KPI_ID, "1.0"), ("org.graphyx.a", "1.0")];
        let family = write_kext(&dir, "family.kext", KEXT_ID, "f", &binary, &needs);
        refused(vec![rules, family], "dependency cycle");

        let library = write_codeless(&dir, "library.kext", "org.graphyx.a", &kpi);
        edit(
            &library,
            "<key>OSBundleCompatibleVersion</key><string>1.0</string>",
            "",
        );
        let user = write_codeless(
            &dir,
            "user.kext",
            "org.graphyx.b",
            &[("org.graphyx.a", "1.0")],
        );
        refused(vec![library, user], "has no OSBundleCompatibleVersion");

        let flat = dir.path.join("flat.kext");
        fs::create_dir_all(&flat).unwrap();
        fs::write(flat.join("driver"), &binary).unwrap();
        let named = write_codeless(&dir, "named.kext", "org.graphyx.a", &kpi);
        fs::copy(named.join("Contents/Info.plist"), flat.join("Info.plist")).unwrap();
        refused(vec![flat], "has driver and no CFBundleExecutable");
    }

    /// A kext whose data at 0x1108 is the address of its third symbol.
    fn kext_with_a_pointer(name: &str, own: (u8, u8, u64), target: (u8, u8, u64)) -> Vec<u8> {
        let mut data = vec![0u8; 0x120];
        put_i32(&mut data, 8, 1);
        put_u64(&mut data, 172, 196);
        FixtureSpec::new(MH_KEXT_BUNDLE)
            .segment(SegmentSpec::new("__TEXT", 0, 5, 5, &[0x90u8; 32]).section("__text", 0, 32))
            .segment(SegmentSpec::new("__DATA", 0x1000, 3, 3, &data).section("__data", 0, 0x120))
            .segment(SegmentSpec::new("__LINKEDIT", 0x2000, 1, 1, &[]))
            .symbol(name, own.0, own.1, 0, own.2)
            .symbol("_kmod_info", N_SECT | N_EXT, 2, 0, 0x1000)
            .symbol(name, target.0, target.1, 0, target.2)
            .extreloc(0x1108, reloc_info(2, false, 3, true, X86_64_RELOC_UNSIGNED))
            .uuid(fixture_uuid())
            .build()
    }

    #[test]
    fn a_static_name_hides_no_import_and_no_export() {
        let dir = TestDir::new("static-name");
        let pseudo = write_pseudo(&dir, KPI_ID, "1.0", "1.0");
        let bound = |bundle: &str, binary: &[u8]| {
            let kext = write_kext(&dir, bundle, KEXT_ID, "f", binary, &[(KPI_ID, "1.0")]);
            let out = build_collection(kernel_fixture(), Some(&pseudo), vec![kext]).unwrap();
            let line = out
                .map
                .lines()
                .find(|line| line.contains("  bind "))
                .unwrap();
            u64::from_str_radix(line.rsplit("0x").next().unwrap(), 16).unwrap()
        };

        let import = kext_with_a_pointer("_tk_print", (N_SECT, 1, 0x10), (N_UNDF | N_EXT, 0, 0));
        assert_eq!(bound("import.kext", &import), KERNEL_PRINT_VA);

        let export = kext_with_a_pointer("_helper", (N_SECT, 1, 0x8), (N_SECT | N_EXT, 1, 0x18));
        assert_eq!(bound("export.kext", &export) & 0xfff, 0x18);
    }

    #[test]
    fn segments_that_overlap_or_wrap_are_refused() {
        let dir = TestDir::new("overlap");
        let pseudo = write_pseudo(&dir, KPI_ID, "1.0", "1.0");
        let build = |bundle: &str, second: u64| {
            let mut data = vec![0u8; 0x120];
            put_i32(&mut data, 8, 1);
            put_u64(&mut data, 172, 196);
            let binary = FixtureSpec::new(MH_KEXT_BUNDLE)
                .segment(
                    SegmentSpec::new("__TEXT", 0, 5, 5, &[0x90u8; 32]).section("__text", 0, 32),
                )
                .segment(
                    SegmentSpec::new("__DATA", 0x1000, 3, 3, &data).section("__data", 0, 0x120),
                )
                .segment(SegmentSpec::new("__DATA2", second, 3, 3, &[1u8; 8]).section("__x", 0, 8))
                .segment(SegmentSpec::new("__LINKEDIT", 0x3000, 1, 1, &[]))
                .symbol("_kmod_info", N_SECT | N_EXT, 2, 0, 0x1000)
                .uuid(fixture_uuid())
                .build();
            let kext = write_kext(&dir, bundle, KEXT_ID, "f", &binary, &[(KPI_ID, "1.0")]);
            build_collection(kernel_fixture(), Some(&pseudo), vec![kext])
                .and_then(|out| check_collection(&out.bytes))
        };

        build("apart.kext", 0x2000).unwrap();
        let err = build("overlap.kext", 0x1000).unwrap_err();
        assert!(err.contains("overlaps"), "{err}");
        let err = build("wrap.kext", u64::MAX - 0xfff).unwrap_err();
        assert!(err.contains("ends past 4 GiB"), "{err}");
    }

    #[test]
    fn the_chain_base_is_the_kernels_lowest_segment() {
        let dir = TestDir::new("chain-base");
        let pseudo = write_pseudo(&dir, KPI_ID, "1.0", "1.0");
        let kext = |name: &str| {
            write_kext(
                &dir,
                name,
                KEXT_ID,
                "testkext",
                &kext_fixture("_tk_print"),
                &[(KPI_ID, "1.0")],
            )
        };
        let xml = symbol_sets_xml(KPI_ID, "1.0", "1.0", &["_tk_print"]);
        let symbols = [("_tk_print", KERNEL_PRINT_VA)];

        // The collection lists the kernel's lowest segment, and xnu counts
        // from the lowest segment listed.
        let out = build_collection(
            kernel_fixture_shaped(&xml, &symbols, true),
            Some(&pseudo),
            vec![kext("listed.kext")],
        )
        .unwrap();
        let top =
            MachFile::parse_at("collection", out.bytes.clone(), find_header(&out.bytes)).unwrap();
        let lowest = top.segments.iter().map(|segment| segment.vmaddr).min();
        assert_eq!(lowest, Some(X86_KERNEL_BASE + 0xf_0000));
        assert_eq!(
            top.segments.iter().filter(|s| s.name == "__TEXT").count(),
            1
        );

        // A kernel that starts with its __TEXT cannot be listed under that
        // name, and a kext that holds an address of it cannot be chained.
        let err = build_collection(
            kernel_fixture_shaped(&xml, &symbols, false),
            Some(&pseudo),
            vec![kext("below.kext")],
        )
        .err()
        .unwrap();
        assert!(err.contains("the address xnu counts from"), "{err}");
    }

    #[test]
    fn a_segment_with_far_more_memory_than_file_is_refused() {
        let dir = TestDir::new("zerofill");
        let pseudo = write_pseudo(&dir, KPI_ID, "1.0", "1.0");
        let build = |bundle: &str, memory: u64| {
            let mut data = vec![0u8; 0x120];
            put_i32(&mut data, 8, 1);
            put_u64(&mut data, 172, 196);
            let binary = FixtureSpec::new(MH_KEXT_BUNDLE)
                .segment(
                    SegmentSpec::new("__TEXT", 0, 5, 5, &[0x90u8; 32]).section("__text", 0, 32),
                )
                .segment(
                    SegmentSpec::new("__DATA", 0x1000, 3, 3, &data).section("__data", 0, 0x120),
                )
                .segment(
                    SegmentSpec::new("__BIG", 0x2000, 3, 3, &[1u8; 8])
                        .vmsize(memory)
                        .section("__x", 0, 8),
                )
                .segment(SegmentSpec::new("__LINKEDIT", 0x2000 + memory, 1, 1, &[]))
                .symbol("_kmod_info", N_SECT | N_EXT, 2, 0, 0x1000)
                .uuid(fixture_uuid())
                .build();
            let kext = write_kext(&dir, bundle, KEXT_ID, "f", &binary, &[(KPI_ID, "1.0")]);
            build_collection(kernel_fixture(), Some(&pseudo), vec![kext])
        };

        build("fits.kext", 0x4000).unwrap();
        let err = build("huge.kext", 0x1000 + SEGMENT_FILL_LIMIT + 0x1000)
            .err()
            .unwrap();
        assert!(
            err.contains("segment __BIG") && err.contains("more memory than its file"),
            "{err}"
        );
    }

    #[test]
    fn build_errors_are_specific() {
        let dir = TestDir::new("errors");
        let kernel = || kernel_fixture();

        let missing_lib = write_kext(
            &dir,
            "missing.kext",
            KEXT_ID,
            "testkext",
            &kext_fixture("_tk_print"),
            &[("org.example.absent", "1.0")],
        );
        let err = build_collection(kernel(), None, vec![missing_lib]).unwrap_err();
        assert!(err.contains("missing library org.example.absent"), "{err}");

        let too_new = write_kext(
            &dir,
            "new.kext",
            KEXT_ID,
            "testkext",
            &kext_fixture("_tk_print"),
            &[(KPI_ID, "2.0")],
        );
        let err = build_collection(kernel(), None, vec![too_new]).unwrap_err();
        assert!(err.contains("version too new"), "{err}");

        let undefined = write_kext(
            &dir,
            "undefined.kext",
            KEXT_ID,
            "testkext",
            &kext_fixture("_not_exported"),
            &[(KPI_ID, "1.0")],
        );
        let err = build_collection(kernel(), None, vec![undefined]).unwrap_err();
        assert!(err.contains("undefined symbol _not_exported"), "{err}");

        let chained = write_kext(
            &dir,
            "chained.kext",
            KEXT_ID,
            "testkext",
            &kext_fixture_with("_tk_print", Some([0x40; 16]), true, true),
            &[(KPI_ID, "1.0")],
        );
        let err = build_collection(kernel(), None, vec![chained]).unwrap_err();
        assert!(err.contains("LC_DYLD_CHAINED_FIXUPS"), "{err}");

        let no_uuid = write_kext(
            &dir,
            "nouuid.kext",
            KEXT_ID,
            "testkext",
            &kext_fixture_with("_tk_print", None, true, false),
            &[(KPI_ID, "1.0")],
        );
        let err = build_collection(kernel(), None, vec![no_uuid]).unwrap_err();
        assert!(err.contains("missing LC_UUID"), "{err}");

        let no_kmod = write_kext(
            &dir,
            "nokmod.kext",
            KEXT_ID,
            "testkext",
            &kext_fixture_with("_tk_print", Some([0x40; 16]), false, false),
            &[(KPI_ID, "1.0")],
        );
        let err = build_collection(kernel(), None, vec![no_kmod]).unwrap_err();
        assert!(err.contains("does not define _kmod_info"), "{err}");

        let cycle_a = write_kext(
            &dir,
            "cycle-a.kext",
            "org.graphyx.a",
            "a",
            &kext_fixture("_tk_print"),
            &[("org.graphyx.b", "1.0")],
        );
        let cycle_b = write_kext(
            &dir,
            "cycle-b.kext",
            "org.graphyx.b",
            "b",
            &kext_fixture("_tk_print"),
            &[("org.graphyx.a", "1.0")],
        );
        let err = build_collection(kernel(), None, vec![cycle_a, cycle_b]).unwrap_err();
        assert!(err.contains("dependency cycle"), "{err}");
    }

    #[test]
    fn checker_rejects_planted_defects() {
        let dir = TestDir::new("planted");
        let kext = write_kext(
            &dir,
            "testkext.kext",
            KEXT_ID,
            "testkext",
            &kext_fixture("_tk_print"),
            &[(KPI_ID, "1.0")],
        );
        let pseudo = write_pseudo(&dir, KPI_ID, "1.0", "1.0");
        let out = build_collection(kernel_fixture(), Some(&pseudo), vec![kext]).unwrap();
        let valid = out.bytes;
        check_collection(&valid).unwrap();
        let hdr = find_header(&valid);
        let top = MachFile::parse_at("collection", valid.clone(), hdr).unwrap();

        let mut missing_info = valid.clone();
        let info_cmd = top.segment("__PRELINK_INFO").unwrap().cmd_off;
        missing_info[info_cmd + 8..info_cmd + 24].fill(0);
        let err = check_collection(&missing_info).unwrap_err();
        assert!(err.contains("__PRELINK_INFO"), "{err}");

        let mut wrong_vmaddr = valid.clone();
        let kext_fse = top.filesets[1].cmd_off;
        put_u64(
            &mut wrong_vmaddr,
            fse_vmaddr_off(kext_fse),
            top.filesets[1].vmaddr + 0x1000,
        );
        let err = check_collection(&wrong_vmaddr).unwrap_err();
        assert!(err.contains("vmaddr"), "{err}");

        let mut local_symoff = valid.clone();
        let member =
            MachFile::parse_at(KEXT_ID, valid.clone(), top.filesets[1].fileoff as usize).unwrap();
        let symtab_cmd = member.symtab.as_ref().unwrap().cmd_off;
        put_u32(&mut local_symoff, symtab_cmd + 8, 16);
        let err = check_collection(&local_symoff).unwrap_err();
        assert!(err.contains("symbol table"), "{err}");

        let mut missing_linkedit = valid.clone();
        let linkedit_cmd = top.segment("__LINKEDIT").unwrap().cmd_off;
        missing_linkedit[linkedit_cmd + 8..linkedit_cmd + 24].fill(0);
        let err = check_collection(&missing_linkedit).unwrap_err();
        assert!(err.contains("top-level __LINKEDIT"), "{err}");

        let mut no_cache = valid.clone();
        let kext_header = top.filesets[1].fileoff as usize;
        put_u32(&mut no_cache, kext_header + 24, 0);
        let err = check_collection(&no_cache).unwrap_err();
        assert!(err.contains("MH_DYLIB_IN_CACHE"), "{err}");

        let mut wrong_kcid = valid.clone();
        let xml = prelink_xml(&valid);
        let key = xml.find("_PrelinkKCID</key>").unwrap();
        let start = xml[key..].find("<data>").unwrap() + key + "<data>".len();
        let end = xml[start..].find("</data>").unwrap() + start;
        let mut bytes = xml.clone().into_bytes();
        bytes[start] = if bytes[start] == b'A' { b'B' } else { b'A' };
        write_prelink_xml(&mut wrong_kcid, &top, &bytes);
        let err = check_collection(&wrong_kcid).unwrap_err();
        assert!(err.contains("_PrelinkKCID"), "{err}");

        let mut short_kcid = valid.clone();
        let mut short_xml = String::new();
        short_xml.push_str(&xml[..start]);
        short_xml.push_str("AAAAAAAAAAAAAAAAAAAA");
        short_xml.push_str(&xml[end..]);
        write_prelink_xml(&mut short_kcid, &top, short_xml.as_bytes());
        let err = check_collection(&short_kcid).unwrap_err();
        assert!(err.contains("_PrelinkKCID is 15 bytes"), "{err}");

        let mut stranger_library = valid.clone();
        let mut xml_bytes = xml.clone().into_bytes();
        let libs_at = xml.find("OSBundleLibraries</key>").unwrap();
        let kpi_at = xml[libs_at..].find(KPI_ID).unwrap() + libs_at;
        xml_bytes[kpi_at..kpi_at + "org.graphyx.testkernel.xxx".len()]
            .copy_from_slice(b"org.graphyx.testkernel.xxx");
        write_prelink_xml(&mut stranger_library, &top, &xml_bytes);
        let err = check_collection(&stranger_library).unwrap_err();
        assert!(err.contains("is not a prelink entry"), "{err}");
    }

    #[test]
    fn cli_build_and_check_round_trip() {
        let dir = TestDir::new("cli");
        let kernel = dir.write("kernel", &kernel_fixture());
        let plugins = write_kext(
            &dir,
            "cli.kext",
            KEXT_ID,
            "testkext",
            &kext_fixture("_tk_print"),
            &[(KPI_ID, "1.0")],
        );
        let pseudo = write_pseudo(&dir, KPI_ID, "1.0", "1.0");
        let out = dir.path.join("collection");
        let map = dir.path.join("collection.map");
        let args = vec![
            "-o".to_string(),
            out.display().to_string(),
            "--kernel".to_string(),
            kernel.display().to_string(),
            "--pseudo".to_string(),
            pseudo.display().to_string(),
            "--map".to_string(),
            map.display().to_string(),
            plugins.display().to_string(),
        ];
        crate::run_collection(&args).unwrap();
        assert!(out.exists());
        assert!(map.exists());
        let check = vec!["--check-only".to_string(), out.display().to_string()];
        crate::run_collection(&check).unwrap();
        let bogus = vec!["--bogus".to_string()];
        let err = crate::run_collection(&bogus).unwrap_err();
        assert!(err.contains("E-USAGE"), "{err}");
    }

    fn fse_vmaddr_off(cmd_off: usize) -> usize {
        cmd_off + 8
    }

    fn write_prelink_xml(collection: &mut [u8], top: &MachFile, xml: &[u8]) {
        let section = top.section("__PRELINK_INFO", "__info").unwrap();
        let start = section.offset as usize;
        if xml.len() + 1 > section.size as usize {
            panic!("replacement XML is larger than the prelink section");
        }
        collection[start..start + xml.len()].copy_from_slice(xml);
        for byte in &mut collection[start + xml.len()..start + section.size as usize] {
            *byte = 0;
        }
        put_u64(collection, section.cmd_off + 40, xml.len() as u64 + 1);
    }

    #[test]
    fn symbol_set_names_and_alias_targets_are_trimmed() {
        let xml = symbol_sets_xml(KPI_ID, "1.0", "1.0", &["_tk_print"]).replace(
            "<dict><key>SymbolName</key><string>_tk_print</string></dict>",
            "<dict><key>SymbolName</key><string> _tk_print </string></dict>\
<dict><key>SymbolName</key><string>_trimmed_alias </string>\
<key>AliasTarget</key><string> _tk_print </string></dict>",
        );
        let kernel = kernel_fixture_with_xml(
            &xml,
            &[
                ("_tk_print", KERNEL_PRINT_VA),
                ("_gOSKextUnresolved", KERNEL_PRINT_VA + 8),
            ],
        );
        let out = build_collection(kernel, None, Vec::new()).unwrap();
        check_collection(&out.bytes).unwrap();
        assert!(out.summary.contains("1 members"));
    }

    #[test]
    fn shift_offset_prefers_the_segment_that_starts_at_the_offset() {
        let seg = |name: &str, vmaddr: u64, fileoff: u64, filesize: u64| Segment {
            cmd_off: 0,
            index: 0,
            name: name.to_string(),
            vmaddr,
            vmsize: filesize,
            fileoff,
            filesize,
            maxprot: 1,
            initprot: 1,
            flags: 0,
            sections: Vec::new(),
        };
        let segments = vec![
            seg("__TEXT", 0x1000, 0, 0x100),
            seg("__LINKINFO", 0x1100, 0x100, 0x20),
        ];
        let moved = shift_offset(&segments, 0x1000, 0x100, 4, "test").unwrap();
        assert_eq!(moved, 0x100);
        let moved = shift_offset(&segments, 0x1000, 0x120, 0, "test").unwrap();
        assert_eq!(moved, 0);
    }
}
