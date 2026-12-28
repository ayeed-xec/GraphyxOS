// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

//! `forge icu-data`: the data file of libicucore, /usr/share/icu/icudt78l.dat.
//!
//! ICU's locales, time zones, collations, break rules and converters are text in
//! `icu4c/source/data`, compiled by the tools in `icu4c/source/tools` that link
//! ICU itself. Upstream drives them with a Python program (icutools.databuilder)
//! and the rules in `data/BUILDRULES.py`; those rules are stated here instead, as
//! one ninja file of the tools and of the data, so a change of one text compiles
//! what depends on it and nothing else.
//!
//! The rules with a choice are Apple's defaults: every locale and category, the
//! implicit Han order (`unihan`), and no `big5han` or `gb2312han` collation. The
//! trained break models, `brkitr/lstm` and `brkitr/adaboost`, are left out as
//! upstream leaves them out: the dictionaries serve the same languages.

use std::collections::BTreeSet;
use std::fmt::Write as _;
use std::path::{Path, PathBuf};
use std::process::Command;

/// The name of the package: ICU 78, little-endian.
const PACKAGE: &str = "icudt78l";

/// The tools the rules run, each a directory of `source/tools`.
const TOOLS: [&str; 8] = [
    "genbrk", "gencfu", "gencnval", "gendict", "genrb", "gensprep", "icupkg", "makeconv",
];

/// The files of a source directory that are no part of a tool: `derb` has its own
/// main, and the two shims are for the binaries of Mac OS X 10.5.
const NOT_BUILT: [&str; 3] = ["derb.cpp", "icuuc40shim.cpp", "icuin40shim.cpp"];

/// Trees of locales: the directory of the texts, the one of the results, and
/// whether its bundles share a pool of keys.
const TREES: [(&str, &str, bool); 9] = [
    ("locales", "", true),
    ("curr", "curr/", true),
    ("lang", "lang/", true),
    ("region", "region/", true),
    ("zone", "zone/", true),
    ("unit", "unit/", true),
    ("coll", "coll/", false),
    ("brkitr", "brkitr/", false),
    ("rbnf", "rbnf/", false),
];

/// Locales that a `res_index` does not name: the root, and the old variants that
/// are found only by who asks for them (ICU-20628).
const NOT_INDEXED: [&str; 7] = [
    "ja_JP_TRADITIONAL",
    "th_TH_TRADITIONAL",
    "de_",
    "de__PHONEBOOK",
    "es_",
    "es__TRADITIONAL",
    "root",
];

/// Collations no locale carries: they double the size of the Chinese data and
/// order by the numbers of two old character sets.
const COLLATION_FILTER: &str = "+/\n-/collations/big5han\n-/collations/gb2312han\n";

/// The compiled files that are only turned to the target's byte order.
const SWAPPED: [(&str, &str); 12] = [
    ("in/pnames.icu", "pnames.icu"),
    ("in/uprops.icu", "uprops.icu"),
    ("in/ucase.icu", "ucase.icu"),
    ("in/ubidi.icu", "ubidi.icu"),
    ("in/nfc.nrm", "nfc.nrm"),
    ("in/nfkc.nrm", "nfkc.nrm"),
    ("in/nfkc_cf.nrm", "nfkc_cf.nrm"),
    ("in/nfkc_scf.nrm", "nfkc_scf.nrm"),
    ("in/uts46.nrm", "uts46.nrm"),
    ("in/unames.icu", "unames.icu"),
    ("in/ulayout.icu", "ulayout.icu"),
    ("in/uemoji.icu", "uemoji.icu"),
];

/// How each dictionary of words is packed: the script's block becomes one byte.
const DICTIONARIES: [(&str, &str); 5] = [
    ("burmesedict", "--bytes --transform offset-0x1000"),
    ("cjdict", "--uchars"),
    ("khmerdict", "--bytes --transform offset-0x1780"),
    ("laodict", "--bytes --transform offset-0x0e80"),
    ("thaidict", "--bytes --transform offset-0x0e00"),
];

/// Everything the tools read (`-i`, a path with a slash: ICU takes a bare name for
/// one of a package) before they can compile a bundle or a set of rules.
const BASE: &str = "cnvalias.icu pnames.icu uprops.icu ucase.icu ubidi.icu nfc.nrm";

/// The ninja file under construction and the list of what goes in the package.
struct Graph {
    source: PathBuf,
    text: String,
    package: BTreeSet<String>,
}

impl Graph {
    /// The names in a directory of the source that end in `suffix`, sorted.
    fn names(&self, dir: &str, suffix: &str) -> Result<Vec<String>, String> {
        let path = self.source.join(dir);
        let mut names: Vec<String> = std::fs::read_dir(&path)
            .and_then(|entries| {
                entries
                    .map(|entry| entry.map(|e| e.file_name().to_string_lossy().into_owned()))
                    .collect()
            })
            .map_err(|e| format!("error: icu-data: read {}: {e}", path.display()))?;
        names.retain(|name| name.ends_with(suffix));
        names.sort();
        if names.is_empty() {
            return Err(format!(
                "error: icu-data: no *{suffix} in {}",
                path.display()
            ));
        }
        Ok(names)
    }

    /// The tools of the host, each with all of ICU in it, without its data.
    fn tools(&mut self) -> Result<(), String> {
        let source = self.source.display().to_string();
        let mut library = String::new();
        for (dir, part) in [
            ("common", "-DU_COMMON_IMPLEMENTATION"),
            ("i18n", "-DU_I18N_IMPLEMENTATION"),
            ("stubdata", ""),
            ("tools/toolutil", "-DU_TOOLUTIL_IMPLEMENTATION"),
        ] {
            library += &self.objects(&source, dir, part)?;
        }
        let _ = writeln!(self.text, "build libicu.a: archive{library}");
        for tool in TOOLS {
            let objects = self.objects(&source, &format!("tools/{tool}"), "")?;
            let _ = writeln!(self.text, "build bin/{tool}: link{objects} libicu.a");
        }
        Ok(())
    }

    /// `part` is the macro that says which library of ICU a file belongs to.
    fn objects(&mut self, source: &str, dir: &str, part: &str) -> Result<String, String> {
        // A tool is C++, C or both.
        let mut names = self.names(dir, ".c").unwrap_or_default();
        match self.names(dir, ".cpp") {
            Ok(more) => names.extend(more),
            Err(e) if names.is_empty() => return Err(e),
            Err(_) => {}
        }
        let mut objects = String::new();
        for name in names {
            if NOT_BUILT.contains(&name.as_str()) {
                continue;
            }
            let rule = if name.ends_with(".c") { "c" } else { "cxx" };
            let _ = writeln!(
                self.text,
                "build obj/{dir}/{name}.o: {rule} {source}/{dir}/{name}\n  part = {part}"
            );
            let _ = write!(objects, " obj/{dir}/{name}.o");
        }
        Ok(objects)
    }

    /// One run of a tool: the outputs are names in the package, the inputs are
    /// files of `source/data`, and `after` names results that it reads.
    fn run(&mut self, tool: &str, args: &str, inputs: &[String], after: &str, outputs: &[String]) {
        self.package.extend(outputs.iter().cloned());
        let after: String = after
            .split_whitespace()
            .map(|name| format!(" {PACKAGE}/{name}"))
            .collect();
        self.edge(tool, args, inputs, &after, outputs);
    }

    fn edge(&mut self, tool: &str, args: &str, inputs: &[String], after: &str, outputs: &[String]) {
        self.text += "build";
        for output in outputs {
            let _ = write!(self.text, " {PACKAGE}/{output}");
        }
        let _ = write!(self.text, ": run |");
        for input in inputs {
            let _ = write!(self.text, " $data/{input}");
        }
        let _ = writeln!(
            self.text,
            "{after} bin/{tool}\n  command_line = bin/{tool} {args}"
        );
    }

    fn data(&mut self) -> Result<(), String> {
        for (input, output) in SWAPPED {
            self.swap(input, output);
        }
        self.swap("in/coll/ucadata-unihan.icu", "coll/ucadata.icu");
        self.run(
            "gencnval",
            &format!("-s $data -d {PACKAGE} mappings/convrtrs.txt"),
            &["mappings/convrtrs.txt".into()],
            "",
            &["cnvalias.icu".into()],
        );
        self.run(
            "gencfu",
            &format!(
                "-d {PACKAGE} -i ./{PACKAGE} -c -r $data/unidata/confusables.txt \
                 -w $data/unidata/confusablesWholeScript.txt -o confusables.cfu"
            ),
            &[
                "unidata/confusables.txt".into(),
                "unidata/confusablesWholeScript.txt".into(),
            ],
            BASE,
            &["confusables.cfu".into()],
        );
        let maps = prefixed("mappings/", &self.names("data/mappings", ".ucm")?);
        self.run(
            "makeconv",
            &format!("-s $data -d {PACKAGE} -c {}", maps.join(" ")),
            &maps,
            "",
            &renamed("", &self.names("data/mappings", ".ucm")?, "cnv"),
        );
        for name in self.names("data/brkitr/rules", ".txt")? {
            let output = format!("brkitr/{}.brk", stem(&name));
            self.run(
                "genbrk",
                &format!("-d {PACKAGE} -i ./{PACKAGE} -c -r $data/brkitr/rules/{name} -o {output}"),
                &[format!("brkitr/rules/{name}")],
                &format!("{BASE} ulayout.icu uemoji.icu"),
                std::slice::from_ref(&output),
            );
        }
        for name in self.names("data/sprep", ".txt")? {
            let base = stem(&name);
            self.run(
                "gensprep",
                &format!(
                    "-s $data/sprep -d {PACKAGE} -i ./{PACKAGE} -b {base} -m $data/unidata \
                     -u 3.2.0 {name}"
                ),
                &[
                    format!("sprep/{name}"),
                    "unidata/NormalizationCorrections.txt".into(),
                ],
                BASE,
                &[format!("{base}.spp")],
            );
        }
        for (name, packing) in DICTIONARIES {
            let input = format!("brkitr/dictionaries/{name}.txt");
            let output = format!("brkitr/{name}.dict");
            self.run(
                "gendict",
                &format!("-i ./{PACKAGE} -c {packing} $data/{input} {PACKAGE}/{output}"),
                &[input],
                BASE,
                &[output],
            );
        }
        self.bundles()
    }

    fn swap(&mut self, input: &str, output: &str) {
        self.run(
            "icupkg",
            &format!("-tl $data/{input} {PACKAGE}/{output}"),
            &[input.into()],
            "",
            &[output.into()],
        );
    }

    fn bundles(&mut self) -> Result<(), String> {
        for name in self.names("data/misc", ".txt")? {
            self.bundle("misc", "", &name, " -q", BASE);
        }
        self.bundle("curr", "curr/", "supplementalData.txt", "", BASE);
        self.bundle("zone", "zone/", "tzdbNames.txt", "", BASE);
        let names = ["root", "en", "el"].map(|n| format!("{n}.txt"));
        // The rules of each transliteration are read from their own file.
        let inputs = prefixed("translit/", &self.names("data/translit", ".txt")?);
        self.run(
            "genrb",
            &format!(
                "-s $data/translit -d {PACKAGE}/translit -i ./{PACKAGE} -k {}",
                names.join(" ")
            ),
            &inputs,
            BASE,
            &renamed("translit/", &names, "res"),
        );
        for tree in TREES {
            self.tree(tree)?;
        }
        Ok(())
    }

    fn bundle(&mut self, dir: &str, to: &str, name: &str, quiet: &str, after: &str) {
        self.run(
            "genrb",
            &format!("-s $data/{dir} -d {PACKAGE}/{to} -i ./{PACKAGE} -k{quiet} {name}"),
            &[format!("{dir}/{name}")],
            after,
            &[format!("{to}{}.res", stem(name))],
        );
    }

    fn tree(&mut self, (dir, to, pooled): (&str, &str, bool)) -> Result<(), String> {
        let mut names = self.names(&format!("data/{dir}"), ".txt")?;
        names.retain(|name| {
            !matches!(
                (dir, name.as_str()),
                ("curr", "supplementalData.txt") | ("zone", "tzdbNames.txt")
            )
        });
        let mut inputs = prefixed(&format!("{dir}/"), &names);
        let mut after = BASE.to_string();
        let common = format!("-s $data/{dir} -d {PACKAGE}/{to} -i ./{PACKAGE}");
        let list = names.join(" ");
        let mut option = String::new();
        if pooled {
            let pool = format!("{to}pool.res");
            self.run(
                "genrb",
                &format!("{common} --writePoolBundle -k {list}"),
                &inputs,
                &after,
                std::slice::from_ref(&pool),
            );
            option = format!("--usePoolBundle {PACKAGE}/{to} ");
            let _ = write!(after, " {pool}");
        }
        if dir == "coll" {
            option = "--filterDir filters ".into();
            inputs.push("unidata/UCARules.txt".into());
            after += " coll/ucadata.icu";
        }
        self.run(
            "genrb",
            &format!("{option}{common} -k {list}"),
            &inputs,
            &after,
            &renamed(to, &names, "res"),
        );
        self.package.insert(format!("{to}res_index.res"));
        self.edge(
            "genrb",
            &format!("-s index/{dir} -d {PACKAGE}/{to} -i ./{PACKAGE} -k res_index.txt"),
            &[],
            &format!(" index/{dir}/res_index.txt {PACKAGE}/cnvalias.icu"),
            &[format!("{to}res_index.res")],
        );
        Ok(())
    }

    /// The text of a tree's `res_index`: its locales, those that only name another
    /// one, and for `locales` the version of CLDR.
    fn index(&self, dir: &str) -> Result<String, String> {
        let path = self.source.join("data").join(dir).join("LOCALE_DEPS.json");
        let text = std::fs::read_to_string(&path)
            .map_err(|e| format!("error: icu-data: read {}: {e}", path.display()))?;
        // The file opens with comments, which are no part of JSON.
        let json: String = text
            .lines()
            .filter(|line| !line.starts_with("//"))
            .collect();
        let dependencies: serde_json::Value = serde_json::from_str(&json)
            .map_err(|e| format!("error: icu-data: {}: {e}", path.display()))?;
        let aliases = dependencies["aliases"].as_object();
        let mut names: Vec<String> = self.names(&format!("data/{dir}"), ".txt")?;
        names.retain(|name| {
            !matches!(
                (dir, name.as_str()),
                ("curr", "supplementalData.txt") | ("zone", "tzdbNames.txt")
            ) && !NOT_INDEXED.contains(&stem(name))
        });
        let (alias, installed): (Vec<&str>, Vec<&str>) = names
            .iter()
            .map(|name| stem(name))
            .partition(|name| aliases.is_some_and(|a| a.contains_key(*name)));
        let mut out = String::from("res_index:table(nofallback) {\n");
        if dir == "locales" {
            let version = dependencies["cldrVersion"]
                .as_str()
                .ok_or_else(|| format!("error: icu-data: {} has no cldrVersion", path.display()))?;
            let _ = writeln!(out, "    CLDRVersion {{ \"{version}\" }}");
        }
        for (table, names) in [("InstalledLocales", installed), ("AliasLocales", alias)] {
            let _ = writeln!(out, "    {table}:table {{");
            for name in names {
                let _ = writeln!(out, "        {name} {{\"\"}}");
            }
            out += "    }\n";
        }
        out += "}\n";
        Ok(out)
    }
}

fn stem(name: &str) -> &str {
    name.rsplit_once('.').map_or(name, |(stem, _)| stem)
}

fn prefixed(prefix: &str, names: &[String]) -> Vec<String> {
    names.iter().map(|name| format!("{prefix}{name}")).collect()
}

fn renamed(prefix: &str, names: &[String], suffix: &str) -> Vec<String> {
    names
        .iter()
        .map(|name| format!("{prefix}{}.{suffix}", stem(name)))
        .collect()
}

/// Writes a file only when its bytes change, so ninja sees no change either.
fn write(path: &Path, text: &str) -> Result<(), String> {
    if std::fs::read(path).is_ok_and(|old| old == text.as_bytes()) {
        return Ok(());
    }
    path.parent()
        .map_or(Ok(()), std::fs::create_dir_all)
        .and_then(|()| std::fs::write(path, text))
        .map_err(|e| format!("error: icu-data: write {}: {e}", path.display()))
}

fn rules(source: &Path) -> String {
    let source = source.display();
    let includes: String = ["common", "i18n", "tools/toolutil"]
        .iter()
        .map(|dir| format!(" -I{source}/{dir}"))
        .collect();
    let elf = u8::from(cfg!(target_os = "linux"));
    // ICU's own configuration: a static build with everything in one library, the
    // options of the library itself (Manifests/ICU/manifest.toml), and no warnings,
    // because the library's own build reports them.
    format!(
        "ninja_required_version = 1.10\n\
         data = {source}/data\n\
         flags = -O1 -w -DU_SHOW_CPLUSPLUS_API=1 -DU_SHOW_INTERNAL_API=1 -DUCONFIG_NO_MF2=1 \
         -DU_DISABLE_RENAMING=1 -DU_STATIC_IMPLEMENTATION -DU_ALL_IMPLEMENTATION \
         -DU_HAVE_STRTOD_L=1 -DU_HAVE_XLOCALE_H={xlocale} -DU_HAVE_ELF_H={elf}{includes}\n\
         rule c\n  command = clang $flags $part -MD -MF $out.d -c $in -o $out\n  depfile = $out.d\n  deps = gcc\n\
         rule cxx\n  command = clang++ -std=c++17 -fno-exceptions $flags $part -MD -MF $out.d -c $in -o $out\n  \
         depfile = $out.d\n  deps = gcc\n\
         rule archive\n  command = llvm-ar rcs $out $in\n\
         rule link\n  command = clang++{linker} -o $out $in -lpthread -lm{dl}\n\
         rule run\n  command = $command_line\n  description = $command_line\n",
        xlocale = 1 - elf,
        linker = if elf == 1 { " -fuse-ld=lld" } else { "" },
        dl = if elf == 1 { " -ldl" } else { "" },
    )
}

/// Writes the data package `out` from `source`, the directory `icu4c/source`.
pub fn run(out: &str, source: &str) -> Result<(), String> {
    let out = std::path::absolute(out).map_err(|e| format!("error: icu-data: {out}: {e}"))?;
    let source = std::fs::canonicalize(source)
        .map_err(|e| format!("error: icu-data: read {source}: {e}"))?;
    let work = out.with_extension("work");
    let mut graph = Graph {
        text: rules(&source),
        source,
        package: BTreeSet::new(),
    };
    graph.tools()?;
    graph.data()?;
    for (dir, to, _) in TREES {
        write(
            &work.join("index").join(dir).join("res_index.txt"),
            &graph.index(dir)?,
        )?;
        make_dir(&work.join(PACKAGE).join(to))?;
    }
    make_dir(&work.join(PACKAGE).join("translit"))?;
    for name in graph.names("data/coll", ".txt")? {
        write(&work.join("filters").join(name), COLLATION_FILTER)?;
    }
    let mut list = String::new();
    for name in &graph.package {
        let _ = writeln!(list, "{name}");
    }
    write(&work.join("package.lst"), &list)?;
    let mut text = std::mem::take(&mut graph.text);
    let _ = write!(text, "build {PACKAGE}.dat: run package.lst |");
    for name in &graph.package {
        let _ = write!(text, " {PACKAGE}/{name}");
    }
    let _ = writeln!(
        text,
        " bin/icupkg\n  command_line = bin/icupkg -tl -s {PACKAGE} -a package.lst new {PACKAGE}.dat"
    );
    let _ = writeln!(text, "default {PACKAGE}.dat");
    write(&work.join("build.ninja"), &text)?;
    let status = Command::new("ninja")
        .arg("-C")
        .arg(&work)
        .arg("--quiet")
        .status()
        .map_err(|e| format!("error: icu-data: run ninja: {e}"))?;
    if !status.success() {
        return Err(format!("error: icu-data: ninja ended with {status}"));
    }
    std::fs::copy(work.join(format!("{PACKAGE}.dat")), &out)
        .map(|_| ())
        .map_err(|e| format!("error: icu-data: write {}: {e}", out.display()))
}

fn make_dir(path: &Path) -> Result<(), String> {
    std::fs::create_dir_all(path)
        .map_err(|e| format!("error: icu-data: create {}: {e}", path.display()))
}

#[cfg(test)]
mod tests {
    use super::*;

    /// A source tree with one directory of locales, removed with the value.
    struct Tree(PathBuf);

    impl Tree {
        fn new(test: &str, files: &[(&str, &str)]) -> Tree {
            let root =
                std::env::temp_dir().join(format!("forge-icu-{test}-{}", std::process::id()));
            for (name, text) in files {
                write(&root.join("data").join(name), text).unwrap();
            }
            Tree(root)
        }

        fn graph(&self) -> Graph {
            Graph {
                source: self.0.clone(),
                text: String::new(),
                package: BTreeSet::new(),
            }
        }
    }

    impl Drop for Tree {
        fn drop(&mut self) {
            let _ = std::fs::remove_dir_all(&self.0);
        }
    }

    const DEPENDENCIES: &str =
        "// comment\n{\"cldrVersion\": \"48\", \"aliases\": {\"iw\": \"he\"}}\n";

    #[test]
    fn an_index_names_the_locales_the_aliases_and_the_version() {
        let tree = Tree::new(
            "index",
            &[
                ("locales/LOCALE_DEPS.json", DEPENDENCIES),
                ("locales/root.txt", ""),
                ("locales/iw.txt", ""),
                ("locales/he.txt", ""),
                ("locales/de.txt", ""),
            ],
        );
        assert_eq!(
            tree.graph().index("locales").unwrap(),
            "res_index:table(nofallback) {\n    CLDRVersion { \"48\" }\n    \
             InstalledLocales:table {\n        de {\"\"}\n        he {\"\"}\n    }\n    \
             AliasLocales:table {\n        iw {\"\"}\n    }\n}\n"
        );
    }

    /// Upstream writes the table of aliases also where a tree has none, and only
    /// `locales` has the version.
    #[test]
    fn an_index_without_aliases_has_an_empty_table() {
        let tree = Tree::new(
            "empty",
            &[
                ("brkitr/LOCALE_DEPS.json", "{\"cldrVersion\": \"48\"}"),
                ("brkitr/root.txt", ""),
                ("brkitr/ja.txt", ""),
            ],
        );
        assert_eq!(
            tree.graph().index("brkitr").unwrap(),
            "res_index:table(nofallback) {\n    InstalledLocales:table {\n        \
             ja {\"\"}\n    }\n    AliasLocales:table {\n    }\n}\n"
        );
    }

    /// The bundles of a pooled tree wait for the pool, and every result of the tree
    /// is in the package.
    #[test]
    fn a_pooled_tree_compiles_after_its_pool() {
        let tree = Tree::new(
            "pool",
            &[
                ("curr/supplementalData.txt", ""),
                ("curr/root.txt", ""),
                ("curr/de.txt", ""),
            ],
        );
        let mut graph = tree.graph();
        graph.tree(("curr", "curr/", true)).unwrap();
        let bundles = graph
            .text
            .lines()
            .find(|line| line.starts_with("build icudt78l/curr/de.res"))
            .expect("the edge of the bundles");
        assert!(bundles.contains(" icudt78l/curr/pool.res "), "{bundles}");
        assert!(!bundles.contains("supplementalData"), "{bundles}");
        assert_eq!(
            graph.package.iter().map(String::as_str).collect::<Vec<_>>(),
            [
                "curr/de.res",
                "curr/pool.res",
                "curr/res_index.res",
                "curr/root.res"
            ]
        );
    }

    #[test]
    fn a_directory_without_texts_is_an_error() {
        let tree = Tree::new("none", &[("lang/README", "")]);
        let error = tree.graph().names("data/lang", ".txt").unwrap_err();
        assert!(error.contains("no *.txt in"), "{error}");
    }
}
