// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

//! `forge xcode`: read Apple's Xcode projects and xcconfig files.
//!
//! The survey of pinned trees (Libc first) needs the target graph, per-file
//! flags, build-phase scripts and the variant matrix from the files Apple
//! ships. This is a small OpenStep plist reader for `project.pbxproj` and an
//! xcconfig evaluator; it is read-only and never talks to xcodebuild.

use serde_json::{json, Map, Value as Json};
use std::collections::{BTreeMap, BTreeSet};
use std::path::{Path, PathBuf};

const USAGE: &str =
    "usage: forge xcode survey <project.pbxproj> <target> [--platform <name>] [--arch <name>]";

#[derive(Clone, Debug, PartialEq)]
enum Value {
    Str(String),
    Array(Vec<Value>),
    Dict(BTreeMap<String, Value>),
    Data(String),
}

impl Value {
    fn str(&self) -> Option<&str> {
        match self {
            Value::Str(s) => Some(s),
            _ => None,
        }
    }

    fn array(&self) -> Option<&[Value]> {
        match self {
            Value::Array(a) => Some(a),
            _ => None,
        }
    }

    fn dict(&self) -> Option<&BTreeMap<String, Value>> {
        match self {
            Value::Dict(d) => Some(d),
            _ => None,
        }
    }
}

struct Parser<'a> {
    bytes: &'a [u8],
    pos: usize,
}

impl<'a> Parser<'a> {
    fn new(text: &'a str) -> Parser<'a> {
        Parser {
            bytes: text.as_bytes(),
            pos: 0,
        }
    }

    fn skip(&mut self) {
        loop {
            while self.pos < self.bytes.len() && self.bytes[self.pos].is_ascii_whitespace() {
                self.pos += 1;
            }
            if self.bytes[self.pos..].starts_with(b"/*") {
                if let Some(end) = find(&self.bytes[self.pos + 2..], b"*/") {
                    self.pos += 2 + end + 2;
                    continue;
                }
            }
            if self.bytes[self.pos..].starts_with(b"//") {
                if let Some(end) = self.bytes[self.pos..].iter().position(|b| *b == b'\n') {
                    self.pos += end + 1;
                    continue;
                }
                self.pos = self.bytes.len();
                continue;
            }
            break;
        }
    }

    fn peek(&self) -> Option<u8> {
        self.bytes.get(self.pos).copied()
    }

    fn parse_value(&mut self) -> Result<Value, String> {
        self.skip();
        match self.peek() {
            Some(b'{') => self.parse_dict(),
            Some(b'(') => self.parse_array(),
            Some(b'"') => self.parse_quoted().map(Value::Str),
            Some(b'<') => self.parse_data(),
            Some(_) => self.parse_bare().map(Value::Str),
            None => Err("unexpected end of pbxproj".to_string()),
        }
    }

    fn parse_dict(&mut self) -> Result<Value, String> {
        self.pos += 1;
        let mut map = BTreeMap::new();
        loop {
            self.skip();
            match self.peek() {
                Some(b'}') => {
                    self.pos += 1;
                    return Ok(Value::Dict(map));
                }
                None => return Err("unterminated dictionary".to_string()),
                _ => {}
            }
            let key = match self.peek() {
                Some(b'"') => self.parse_quoted()?,
                Some(_) => self.parse_bare()?,
                None => return Err("unterminated dictionary".to_string()),
            };
            self.skip();
            if self.peek() != Some(b'=') {
                return Err(format!("expected '=' after key {key:?} at {}", self.pos));
            }
            self.pos += 1;
            let value = self.parse_value()?;
            self.skip();
            if self.peek() == Some(b';') {
                self.pos += 1;
            }
            map.insert(key, value);
        }
    }

    fn parse_array(&mut self) -> Result<Value, String> {
        self.pos += 1;
        let mut out = Vec::new();
        loop {
            self.skip();
            match self.peek() {
                Some(b')') => {
                    self.pos += 1;
                    return Ok(Value::Array(out));
                }
                None => return Err("unterminated array".to_string()),
                _ => {}
            }
            out.push(self.parse_value()?);
            self.skip();
            if self.peek() == Some(b',') {
                self.pos += 1;
            }
        }
    }

    fn parse_quoted(&mut self) -> Result<String, String> {
        self.pos += 1;
        let mut out = String::new();
        while let Some(b) = self.peek() {
            self.pos += 1;
            match b {
                b'"' => return Ok(out),
                b'\\' => {
                    let Some(esc) = self.peek() else {
                        return Err("unterminated escape".to_string());
                    };
                    self.pos += 1;
                    match esc {
                        b'n' => out.push('\n'),
                        b'r' => out.push('\r'),
                        b't' => out.push('\t'),
                        b'0' => out.push('\0'),
                        b'U' | b'u' => {
                            if self.pos + 4 <= self.bytes.len() {
                                let hex = std::str::from_utf8(&self.bytes[self.pos..self.pos + 4])
                                    .ok()
                                    .and_then(|h| u32::from_str_radix(h, 16).ok());
                                if let Some(c) = hex.and_then(char::from_u32) {
                                    out.push(c);
                                    self.pos += 4;
                                }
                            }
                        }
                        other => out.push(other as char),
                    }
                }
                other => out.push(other as char),
            }
        }
        Err("unterminated quoted string".to_string())
    }

    fn parse_data(&mut self) -> Result<Value, String> {
        self.pos += 1;
        let start = self.pos;
        while let Some(b) = self.peek() {
            if b == b'>' {
                let text = String::from_utf8_lossy(&self.bytes[start..self.pos]).to_string();
                self.pos += 1;
                return Ok(Value::Data(text));
            }
            self.pos += 1;
        }
        Err("unterminated data value".to_string())
    }

    fn parse_bare(&mut self) -> Result<String, String> {
        let start = self.pos;
        while let Some(b) = self.peek() {
            if b.is_ascii_whitespace()
                || matches!(b, b'=' | b';' | b',' | b'(' | b')' | b'{' | b'}')
            {
                break;
            }
            if self.bytes[self.pos..].starts_with(b"/*")
                || self.bytes[self.pos..].starts_with(b"//")
            {
                break;
            }
            self.pos += 1;
        }
        if self.pos == start {
            return Err(format!("empty token at {}", self.pos));
        }
        Ok(String::from_utf8_lossy(&self.bytes[start..self.pos]).to_string())
    }
}

fn find(haystack: &[u8], needle: &[u8]) -> Option<usize> {
    haystack.windows(needle.len()).position(|w| w == needle)
}

fn parse_pbxproj(text: &str) -> Result<BTreeMap<String, Value>, String> {
    let mut parser = Parser::new(text);
    let root = parser.parse_value()?;
    parser.skip();
    if parser.pos != parser.bytes.len() {
        return Err(format!("trailing text at byte {}", parser.pos));
    }
    root.dict()
        .cloned()
        .ok_or_else(|| "pbxproj root is not a dictionary".to_string())
}

fn objects(root: &BTreeMap<String, Value>) -> Result<&BTreeMap<String, Value>, String> {
    root.get("objects")
        .and_then(Value::dict)
        .ok_or_else(|| "pbxproj has no objects dictionary".to_string())
}

fn field<'a>(v: &'a Value, key: &str) -> Option<&'a Value> {
    v.dict()?.get(key)
}

fn text<'a>(v: &'a Value, key: &str) -> Option<&'a str> {
    field(v, key).and_then(Value::str)
}

fn array<'a>(v: &'a Value, key: &str) -> &'a [Value] {
    field(v, key).and_then(Value::array).unwrap_or(&[])
}

fn id_of(v: &Value) -> Option<&str> {
    v.str()
}

struct Project {
    objects: BTreeMap<String, Value>,
    paths: BTreeMap<String, String>,
    root: PathBuf,
}

impl Project {
    fn load(path: &Path) -> Result<Project, String> {
        let text = std::fs::read_to_string(path)
            .map_err(|e| format!("error: forge xcode: cannot read {}: {e}", path.display()))?;
        let root = parse_pbxproj(&text)
            .map_err(|e| format!("error: forge xcode: {}: {e}", path.display()))?;
        let objects = objects(&root)?.clone();
        let mut project = Project {
            objects,
            paths: BTreeMap::new(),
            root: path
                .parent()
                .and_then(Path::parent)
                .unwrap_or_else(|| Path::new("."))
                .to_path_buf(),
        };
        project.index_paths();
        Ok(project)
    }

    fn obj(&self, id: &str) -> Option<&Value> {
        self.objects.get(id)
    }

    fn index_paths(&mut self) {
        let Some(proj) = self
            .objects
            .values()
            .find(|v| text(v, "isa") == Some("PBXProject"))
        else {
            return;
        };
        let Some(main_group) = field(proj, "mainGroup").and_then(Value::str) else {
            return;
        };
        let mut out = BTreeMap::new();
        self.walk_group(main_group, Path::new(""), &mut out);
        self.paths = out;
    }

    fn walk_group(&self, id: &str, base: &Path, out: &mut BTreeMap<String, String>) {
        let Some(obj) = self.obj(id) else {
            return;
        };
        if text(obj, "isa") == Some("PBXFileReference") {
            let path = text(obj, "path")
                .or_else(|| text(obj, "name"))
                .unwrap_or("");
            if !path.is_empty() {
                out.insert(id.to_string(), join_path(base, path));
            }
            return;
        }
        let component = text(obj, "path").unwrap_or("");
        let here = if component.is_empty() {
            base.to_path_buf()
        } else {
            PathBuf::from(join_path(base, component))
        };
        for child in array(obj, "children") {
            if let Some(child_id) = id_of(child) {
                self.walk_group(child_id, &here, out);
            }
        }
    }

    fn file_path(&self, id: &str) -> String {
        self.paths
            .get(id)
            .cloned()
            .or_else(|| {
                self.obj(id)
                    .and_then(|v| text(v, "path").or_else(|| text(v, "name")))
                    .map(str::to_string)
            })
            .unwrap_or_else(|| id.to_string())
    }

    fn target_ids(&self) -> Vec<(String, String)> {
        let mut out = Vec::new();
        for (id, v) in &self.objects {
            if matches!(
                text(v, "isa"),
                Some("PBXNativeTarget") | Some("PBXAggregateTarget")
            ) {
                if let Some(name) = text(v, "name") {
                    out.push((id.clone(), name.to_string()));
                }
            }
        }
        out.sort_by(|a, b| a.1.cmp(&b.1));
        out
    }

    fn find_target(&self, name: &str) -> Result<String, String> {
        self.target_ids()
            .into_iter()
            .find(|(_, n)| n == name)
            .map(|(id, _)| id)
            .ok_or_else(|| format!("error: forge xcode: target {name:?} not found"))
    }

    fn dependency_ids(&self, target_id: &str) -> Vec<String> {
        let Some(target) = self.obj(target_id) else {
            return Vec::new();
        };
        array(target, "dependencies")
            .iter()
            .filter_map(id_of)
            .filter_map(|dep_id| self.obj(dep_id))
            .filter_map(|dep| field(dep, "target").and_then(id_of).map(str::to_string))
            .collect()
    }

    fn target_name(&self, id: &str) -> String {
        self.obj(id)
            .and_then(|v| text(v, "name"))
            .unwrap_or(id)
            .to_string()
    }

    fn closure_with_self(&self, target_id: &str) -> Vec<String> {
        fn visit(project: &Project, id: &str, seen: &mut BTreeSet<String>, out: &mut Vec<String>) {
            if !seen.insert(id.to_string()) {
                return;
            }
            for dep in project.dependency_ids(id) {
                visit(project, &dep, seen, out);
            }
            out.push(id.to_string());
        }
        let mut seen = BTreeSet::new();
        let mut order = Vec::new();
        visit(self, target_id, &mut seen, &mut order);
        order
    }

    fn sources(&self, target_id: &str, platform: &str) -> Vec<Json> {
        let Some(target) = self.obj(target_id) else {
            return Vec::new();
        };
        let mut out = Vec::new();
        let mut seen = BTreeSet::new();
        for phase_id in array(target, "buildPhases").iter().filter_map(id_of) {
            let Some(phase) = self.obj(phase_id) else {
                continue;
            };
            if text(phase, "isa") != Some("PBXSourcesBuildPhase") {
                continue;
            }
            for build_file_id in array(phase, "files").iter().filter_map(id_of) {
                let Some(build_file) = self.obj(build_file_id) else {
                    continue;
                };
                let Some(file_ref) = field(build_file, "fileRef").and_then(id_of) else {
                    continue;
                };
                let settings = field(build_file, "settings");
                let flags = settings
                    .and_then(|s| text(s, "COMPILER_FLAGS"))
                    .unwrap_or("");
                let attributes = settings
                    .and_then(|s| field(s, "ATTRIBUTES"))
                    .and_then(Value::array)
                    .unwrap_or(&[])
                    .iter()
                    .filter_map(Value::str)
                    .collect::<Vec<_>>()
                    .join(",");
                let path = self.file_path(file_ref);
                seen.insert(path.clone());
                out.push(json!({
                    "path": path,
                    "file_ref": file_ref,
                    "compiler_flags": flags,
                    "attributes": attributes,
                }));
            }
        }
        for (path, file_ref) in self.synchronized_sources(target_id, platform) {
            if !seen.insert(path.clone()) {
                continue;
            }
            out.push(json!({
                "path": path,
                "file_ref": file_ref,
                "compiler_flags": "",
                "attributes": "",
            }));
        }
        out
    }

    /// Sources that reach a target through an Xcode 16 synchronized root
    /// group: every source file of a group the target lists, plus the files a
    /// membership exception set assigns to the target.
    fn synchronized_sources(&self, target_id: &str, platform: &str) -> Vec<(String, String)> {
        let Some(target) = self.obj(target_id) else {
            return Vec::new();
        };
        let want = filter_platform(platform);
        let mut out = Vec::new();
        let mut attached = BTreeSet::new();
        for group_id in array(target, "fileSystemSynchronizedGroups")
            .iter()
            .filter_map(id_of)
        {
            attached.insert(group_id.to_string());
        }
        for (gid, group) in &self.objects {
            if text(group, "isa") != Some("PBXFileSystemSynchronizedRootGroup") {
                continue;
            }
            let group_path = text(group, "path").unwrap_or("");
            let bases = {
                let mut v = Vec::new();
                for exc_id in array(group, "exceptions").iter().filter_map(id_of) {
                    let Some(exc) = self.obj(exc_id) else {
                        continue;
                    };
                    let isa = text(exc, "isa").unwrap_or("");
                    let mine = match isa {
                        "PBXFileSystemSynchronizedBuildFileExceptionSet" => {
                            field(exc, "target").and_then(id_of) == Some(target_id)
                        }
                        "PBXFileSystemSynchronizedGroupBuildPhaseMembershipExceptionSet" => {
                            match field(exc, "buildPhase").and_then(id_of) {
                                Some(phase) => {
                                    array(target, "buildPhases")
                                        .iter()
                                        .filter_map(id_of)
                                        .any(|p| p == phase)
                                        && self.obj(phase).and_then(|v| text(v, "isa"))
                                            == Some("PBXSourcesBuildPhase")
                                }
                                None => false,
                            }
                        }
                        _ => false,
                    };
                    if mine {
                        v.push(exc);
                    }
                }
                v
            };
            if attached.contains(gid) {
                let dir = self.root.join(group_path);
                for rel in walk_sources(&dir, Path::new("")) {
                    if !platform_allowed(&bases, &rel, want) {
                        continue;
                    }
                    out.push((
                        join_path(Path::new(group_path), &rel),
                        format!("synchronized:{gid}:{rel}"),
                    ));
                }
                continue;
            }
            for exc in &bases {
                for entry in array(exc, "membershipExceptions")
                    .iter()
                    .filter_map(Value::str)
                {
                    if !is_source(entry) {
                        continue;
                    }
                    if !platform_allowed(&bases, entry, want) {
                        continue;
                    }
                    out.push((
                        join_path(Path::new(group_path), entry),
                        format!("synchronized:{gid}:{entry}"),
                    ));
                }
            }
        }
        out.sort();
        out
    }

    fn shell_phases(&self, target_id: &str) -> Vec<Json> {
        let Some(target) = self.obj(target_id) else {
            return Vec::new();
        };
        let mut out = Vec::new();
        for phase_id in array(target, "buildPhases").iter().filter_map(id_of) {
            let Some(phase) = self.obj(phase_id) else {
                continue;
            };
            if text(phase, "isa") != Some("PBXShellScriptBuildPhase") {
                continue;
            }
            out.push(json!({
                "id": phase_id,
                "name": text(phase, "name").unwrap_or(""),
                "shell_path": text(phase, "shellPath").unwrap_or(""),
                "shell_script": text(phase, "shellScript").unwrap_or(""),
                "input_paths": array(phase, "inputPaths").iter().filter_map(Value::str).collect::<Vec<_>>(),
                "output_paths": array(phase, "outputPaths").iter().filter_map(Value::str).collect::<Vec<_>>(),
            }));
        }
        out
    }

    fn phases_summary(&self, target_id: &str) -> Vec<Json> {
        let Some(target) = self.obj(target_id) else {
            return Vec::new();
        };
        array(target, "buildPhases")
            .iter()
            .filter_map(id_of)
            .map(|id| {
                let isa = self.obj(id).and_then(|v| text(v, "isa")).unwrap_or("");
                let name = self.obj(id).and_then(|v| text(v, "name")).unwrap_or("");
                json!({"id": id, "isa": isa, "name": name})
            })
            .collect()
    }

    fn build_configs(&self, target_id: &str) -> Vec<Json> {
        let Some(list_id) = self
            .obj(target_id)
            .and_then(|v| field(v, "buildConfigurationList"))
            .and_then(id_of)
        else {
            return Vec::new();
        };
        let Some(list) = self.obj(list_id) else {
            return Vec::new();
        };
        let mut out = Vec::new();
        for config_id in array(list, "buildConfigurations").iter().filter_map(id_of) {
            let Some(config) = self.obj(config_id) else {
                continue;
            };
            let base = field(config, "baseConfigurationReference")
                .and_then(id_of)
                .map(|id| self.file_path(id));
            out.push(json!({
                "id": config_id,
                "name": text(config, "name").unwrap_or(""),
                "base_configuration": base,
                "build_settings": field(config, "buildSettings").cloned().map(|v| value_to_json(&v)).unwrap_or(Json::Null),
            }));
        }
        out
    }
}

fn is_source(path: &str) -> bool {
    let ext = Path::new(path)
        .extension()
        .and_then(|e| e.to_str())
        .unwrap_or("");
    matches!(
        ext,
        "c" | "cc" | "cpp" | "cxx" | "c++" | "m" | "mm" | "s" | "S"
    )
}

fn filter_platform(platform: &str) -> &str {
    match platform {
        "macosx" => "macos",
        "iphoneos" => "ios",
        "appletvos" => "tvos",
        "xros" => "xros",
        "watchos" => "watchos",
        "driverkit" => "driverkit",
        other => other,
    }
}

fn walk_sources(dir: &Path, rel: &Path) -> Vec<String> {
    let mut out = Vec::new();
    let Ok(entries) = std::fs::read_dir(dir) else {
        return out;
    };
    for entry in entries.flatten() {
        let name = entry.file_name();
        let name = name.to_string_lossy();
        if name.starts_with('.') {
            continue;
        }
        let here = rel.join(name.as_ref());
        let path = entry.path();
        if path.is_dir() {
            out.extend(walk_sources(&path, &here));
        } else if is_source(&here.to_string_lossy()) {
            out.push(here.to_string_lossy().replace('\\', "/"));
        }
    }
    out.sort();
    out
}

fn platform_allowed(exceptions: &[&Value], rel: &str, platform: &str) -> bool {
    for exc in exceptions {
        let Some(filters) = field(exc, "platformFiltersByRelativePath").and_then(Value::dict)
        else {
            continue;
        };
        if let Some(list) = filters.get(rel) {
            let allowed = list
                .array()
                .unwrap_or(&[])
                .iter()
                .filter_map(Value::str)
                .any(|f| f == platform);
            return allowed;
        }
    }
    true
}

fn join_path(base: &Path, path: &str) -> String {
    let joined = base.join(path);
    let mut clean = PathBuf::new();
    for c in joined.components() {
        clean.push(c.as_os_str());
    }
    clean.to_string_lossy().to_string()
}

fn value_to_json(v: &Value) -> Json {
    match v {
        Value::Str(s) => Json::String(s.clone()),
        Value::Array(a) => Json::Array(a.iter().map(value_to_json).collect()),
        Value::Dict(d) => {
            let mut map = Map::new();
            for (k, v) in d {
                map.insert(k.clone(), value_to_json(v));
            }
            Json::Object(map)
        }
        Value::Data(d) => Json::String(d.clone()),
    }
}

/// Parse an xcconfig, following relative `#include`s and keeping assignments
/// with their optional conditions.
#[derive(Clone, Debug, Default)]
struct Xcconfig {
    values: BTreeMap<String, Vec<(Option<String>, String)>>,
}

impl Xcconfig {
    fn load(path: &Path) -> Xcconfig {
        let mut config = Xcconfig::default();
        config.read(path, 0);
        config
    }

    fn read(&mut self, path: &Path, depth: usize) {
        if depth > 32 {
            return;
        }
        let Ok(text) = std::fs::read_to_string(path) else {
            return;
        };
        for line in text.lines() {
            let line = line.trim();
            if line.is_empty() || line.starts_with("//") || line.starts_with("#include") {
                if let Some(include) = line.strip_prefix("#include") {
                    let include = include.trim().trim_matches('"');
                    if !include.starts_with('<') && !include.contains("<DEVELOPER_DIR>") {
                        let included = path
                            .parent()
                            .unwrap_or_else(|| Path::new("."))
                            .join(include);
                        self.read(&included, depth + 1);
                    }
                }
                continue;
            }
            let line = line.trim_end_matches(';');
            let Some((lhs, rhs)) = split_assignment(line) else {
                continue;
            };
            let lhs = lhs.trim();
            let (key, condition) = match lhs.split_once('[') {
                Some((key, rest)) => (
                    key.trim().to_string(),
                    Some(rest.trim_end_matches(']').to_string()),
                ),
                None => (lhs.to_string(), None),
            };
            self.values
                .entry(key)
                .or_default()
                .push((condition, rhs.trim().to_string()));
        }
    }

    fn lookup(&self, key: &str, ctx: &Context) -> String {
        let builtin = match key {
            "CURRENT_ARCH" | "NATIVE_ARCH" | "NATIVE_ARCH_ACTUAL" => Some(ctx.arch.as_str()),
            "VARIANT_PLATFORM_NAME" | "PLATFORM_NAME" | "SDK_NAME" => Some(ctx.platform.as_str()),
            _ => None,
        };
        let Some(entries) = self.values.get(key) else {
            return builtin.unwrap_or("").to_string();
        };
        if entries.is_empty() {
            return builtin.unwrap_or("").to_string();
        }
        let mut chosen: Option<&str> = None;
        for (condition, value) in entries {
            if condition
                .as_deref()
                .is_none_or(|c| condition_matches(c, ctx))
            {
                chosen = Some(value);
            }
        }
        let value = chosen.unwrap_or_else(|| builtin.unwrap_or(""));
        self.expand(value, ctx, 0)
    }

    fn expand(&self, value: &str, ctx: &Context, depth: usize) -> String {
        if depth > 32 || !value.contains("$(") {
            return value.to_string();
        }
        let mut out = String::new();
        let chars: Vec<char> = value.chars().collect();
        let mut i = 0;
        while i < chars.len() {
            if chars[i] == '$' && i + 1 < chars.len() && chars[i + 1] == '(' {
                let mut j = i + 2;
                let mut level = 1;
                while j < chars.len() && level > 0 {
                    match chars[j] {
                        '(' => level += 1,
                        ')' => level -= 1,
                        _ => {}
                    }
                    j += 1;
                }
                let inner: String = chars[i + 2..j - 1].iter().collect();
                let expanded_inner = self.expand(&inner, ctx, depth + 1);
                let replacement = if expanded_inner == "inherited" {
                    String::new()
                } else if let Some((name, default)) = expanded_inner.split_once(":default=") {
                    let got = self.lookup(name, ctx);
                    if got.trim().is_empty() {
                        default.to_string()
                    } else {
                        got
                    }
                } else {
                    self.lookup(expanded_inner.trim(), ctx)
                };
                out.push_str(&replacement);
                i = j;
            } else {
                out.push(chars[i]);
                i += 1;
            }
        }
        out
    }

    fn words(&self, key: &str, ctx: &Context) -> Vec<String> {
        self.lookup(key, ctx)
            .split_whitespace()
            .map(str::to_string)
            .collect()
    }
}

#[derive(Clone, Debug, Default)]
struct Context {
    platform: String,
    arch: String,
}

fn split_assignment(line: &str) -> Option<(&str, &str)> {
    let mut depth = 0usize;
    for (i, c) in line.char_indices() {
        match c {
            '[' => depth += 1,
            ']' => depth = depth.saturating_sub(1),
            '=' if depth == 0 => return Some((&line[..i], &line[i + 1..])),
            _ => {}
        }
    }
    None
}

fn condition_matches(condition: &str, ctx: &Context) -> bool {
    for clause in condition.split(';') {
        let Some((key, pattern)) = clause.split_once('=') else {
            continue;
        };
        let value = match key.trim() {
            "arch" => ctx.arch.as_str(),
            "sdk" | "platform" | "variant_platform_name" => ctx.platform.as_str(),
            _ => continue,
        };
        if !glob_match(pattern.trim(), value) {
            return false;
        }
    }
    true
}

fn glob_match(pattern: &str, value: &str) -> bool {
    if pattern == "*" {
        return true;
    }
    if let Some(prefix) = pattern.strip_suffix('*') {
        return value.starts_with(prefix);
    }
    if let Some(suffix) = pattern.strip_prefix('*') {
        return value.ends_with(suffix);
    }
    pattern == value
}

fn survey(project: &Project, target: &str, ctx: &Context) -> Result<Json, String> {
    let target_id = project.find_target(target)?;
    let mut target_json = Map::new();
    target_json.insert("name".into(), Json::String(target.to_string()));
    target_json.insert(
        "build_phases".into(),
        Json::Array(project.phases_summary(&target_id)),
    );
    target_json.insert(
        "shell_phases".into(),
        Json::Array(project.shell_phases(&target_id)),
    );
    target_json.insert(
        "sources".into(),
        Json::Array(project.sources(&target_id, &ctx.platform)),
    );
    target_json.insert(
        "dependencies".into(),
        Json::Array(
            project
                .dependency_ids(&target_id)
                .into_iter()
                .map(|id| json!({"id": id, "name": project.target_name(&id)}))
                .collect(),
        ),
    );
    target_json.insert(
        "build_configurations".into(),
        Json::Array(project.build_configs(&target_id)),
    );

    let closure = project.closure_with_self(&target_id);
    let mut archive_targets = Vec::new();
    for id in &closure {
        archive_targets.push(json!({
            "name": project.target_name(id),
            "sources": project.sources(id, &ctx.platform),
            "shell_phases": project.shell_phases(id),
            "product_reference": project.obj(id)
                .and_then(|v| field(v, "productReference"))
                .and_then(id_of)
                .map(|r| project.file_path(r)),
            "build_configurations": project.build_configs(id),
        }));
    }

    let xc = Xcconfig::load(&project.root.join("xcodescripts/variants.xcconfig"));
    let variant_names = [
        "CANCELABLE",
        "DARWINEXTSN",
        "DARWINEXTSN_CANCELABLE",
        "PRE1050",
        "LEGACY",
        "INODE32",
        "DYLD",
    ];
    let mut variants = Map::new();
    for variant in variant_names {
        let files = xc.words(&format!("VARIANT_{variant}_INCLUDE"), ctx);
        let macros = xc.words(&format!("VARIANT_{variant}_MACROS"), ctx);
        variants.insert(
            variant.to_string(),
            json!({"include": files, "macros": macros}),
        );
    }
    let archives = xc.words("BUILD_ARCHIVES", ctx);
    let build_variants = xc.words("BUILD_VARIANTS", ctx);

    Ok(json!({
        "target": target_json,
        "dependency_targets": archive_targets,
        "xcconfig": {
            "build_archives": archives,
            "build_variants": build_variants,
            "variants": variants,
        },
    }))
}

pub fn run(args: &[String]) -> Result<(), String> {
    match args {
        [cmd, pbxproj, target, rest @ ..] if cmd == "survey" => {
            let mut ctx = Context {
                platform: "macosx".to_string(),
                arch: "x86_64".to_string(),
            };
            let mut i = 0;
            while i < rest.len() {
                match rest[i].as_str() {
                    "--platform" => {
                        i += 1;
                        ctx.platform = rest.get(i).ok_or_else(|| USAGE.to_string())?.clone();
                    }
                    "--arch" => {
                        i += 1;
                        ctx.arch = rest.get(i).ok_or_else(|| USAGE.to_string())?.clone();
                    }
                    _ => return Err(USAGE.to_string()),
                }
                i += 1;
            }
            let project = Project::load(Path::new(pbxproj))?;
            let mut result = survey(&project, target, &ctx)?;
            if let Some(obj) = result.as_object_mut() {
                if let Some(t) = obj.get_mut("target").and_then(Json::as_object_mut) {
                    t.insert("project".into(), Json::String(pbxproj.to_string()));
                    t.insert("platform".into(), Json::String(ctx.platform.clone()));
                    t.insert("arch".into(), Json::String(ctx.arch.clone()));
                }
            }
            println!(
                "{}",
                serde_json::to_string_pretty(&result).map_err(|e| e.to_string())?
            );
            Ok(())
        }
        _ => Err(USAGE.to_string()),
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn parses_pbxproj_comments_strings_arrays_and_dicts() {
        let text = r#"// !$*UTF8*$!
{
    objects = {
        A /* file */ = {isa = PBXFileReference; path = "a b.c"; };
        B = {isa = PBXBuildFile; fileRef = A; settings = {COMPILER_FLAGS = "-DX=1"; }; };
        C = (A, B,);
    };
    rootObject = X;
}"#;
        let root = parse_pbxproj(text).unwrap();
        let objs = objects(&root).unwrap();
        let a = objs["A"].dict().unwrap();
        assert_eq!(a["path"].str(), Some("a b.c"));
        let b = objs["B"].dict().unwrap();
        assert_eq!(
            field(&b["settings"], "COMPILER_FLAGS").and_then(Value::str),
            Some("-DX=1")
        );
        assert_eq!(objs["C"].array().unwrap().len(), 2);
    }

    #[test]
    fn expands_xcconfig_variants_for_arch() {
        let dir = std::env::temp_dir().join(format!("forge-xcode-{}", std::process::id()));
        std::fs::create_dir_all(&dir).unwrap();
        std::fs::write(
            dir.join("base.xcconfig"),
            "A = $(A_$(CURRENT_ARCH))\nA_x86_64 = one.c two.c\nA_arm64 = three.c\n",
        )
        .unwrap();
        std::fs::write(
            dir.join("top.xcconfig"),
            "#include \"base.xcconfig\"\nB = $(A)\n",
        )
        .unwrap();
        let xc = Xcconfig::load(&dir.join("top.xcconfig"));
        let ctx = Context {
            platform: "macosx".into(),
            arch: "arm64".into(),
        };
        assert_eq!(xc.words("B", &ctx), vec!["three.c"]);
        std::fs::remove_dir_all(&dir).ok();
    }

    #[test]
    fn conditioned_assignment_with_equals_in_brackets() {
        let dir = std::env::temp_dir().join(format!("forge-xcode-cond-{}", std::process::id()));
        std::fs::create_dir_all(&dir).unwrap();
        let path = dir.join("a.xcconfig");
        std::fs::write(&path, "A = one\nA[sdk=driverkit*] =\nA_other = two\n").unwrap();
        let xc = Xcconfig::load(&path);
        let mac = Context {
            platform: "macosx".into(),
            arch: "x86_64".into(),
        };
        let driver = Context {
            platform: "driverkit".into(),
            arch: "x86_64".into(),
        };
        assert_eq!(xc.words("A", &mac), vec!["one"]);
        assert!(xc.words("A", &driver).is_empty());
        assert_eq!(xc.words("A_other", &mac), vec!["two"]);
        std::fs::remove_dir_all(&dir).ok();
    }

    #[test]
    fn synchronized_groups_follow_platform_filters_and_exceptions() {
        let dir = std::env::temp_dir().join(format!("forge-xcode-sync-{}", std::process::id()));
        std::fs::create_dir_all(dir.join("src")).unwrap();
        std::fs::create_dir_all(dir.join("extra")).unwrap();
        for f in [
            "src/a.cpp",
            "src/skip.cpp",
            "src/x.cpp",
            "src/a.h",
            "extra/y.cpp",
            "extra/y.h",
        ] {
            std::fs::write(dir.join(f), "").unwrap();
        }
        let text = r#"{
    objects = {
        T = {isa = PBXNativeTarget; buildPhases = (S); fileSystemSynchronizedGroups = (G); };
        S = {isa = PBXSourcesBuildPhase; files = (); };
        G = {isa = PBXFileSystemSynchronizedRootGroup; path = src; exceptions = (E, X); };
        E = {isa = PBXFileSystemSynchronizedBuildFileExceptionSet; membershipExceptions = (x.cpp); platformFiltersByRelativePath = { skip.cpp = (ios); }; target = T; };
        X = {isa = PBXFileSystemSynchronizedBuildFileExceptionSet; membershipExceptions = (other.cpp); target = OTHER; };
        O = {isa = PBXFileSystemSynchronizedRootGroup; path = extra; exceptions = (Y); };
        Y = {isa = PBXFileSystemSynchronizedBuildFileExceptionSet; membershipExceptions = (y.cpp, y.h); target = T; };
    };
    rootObject = R;
}"#;
        let root = parse_pbxproj(text).unwrap();
        let objects = objects(&root).unwrap();
        let project = Project {
            root: dir.clone(),
            objects: objects.clone(),
            paths: BTreeMap::new(),
        };
        let srcs: Vec<String> = project
            .sources("T", "macosx")
            .iter()
            .map(|s| s["path"].as_str().unwrap().to_string())
            .collect();
        assert_eq!(srcs, vec!["extra/y.cpp", "src/a.cpp", "src/x.cpp"]);
        std::fs::remove_dir_all(&dir).ok();
    }

    #[test]
    fn conditions_match_sdk_and_arch() {
        let ctx = Context {
            platform: "macosx".into(),
            arch: "arm64".into(),
        };
        assert!(condition_matches("arch=arm64", &ctx));
        assert!(!condition_matches("arch=x86_64", &ctx));
        assert!(!condition_matches("sdk=driverkit*", &ctx));
    }
}
