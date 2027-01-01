// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

//! The flag table (S01): every compile and link command forge writes into a ninja
//! file comes from here, keyed by target and component kind. A component adds
//! flags only through its manifest's `[flags.<target>]`, which the ninja file
//! appends as `$cflags` and `$ldflags`.

/// The OS version Darwin-target components are built for (ADR-01): the
/// `macosx<v>` of the ADR-03 triple and the minos and SDK of
/// `LC_BUILD_VERSION`. `Tools/forge/deployment-version` is the one copy; shell
/// consumers read the same file.
pub const DEPLOYMENT: &str = include_str!("../deployment-version").trim_ascii_end();

/// The per-build sysroot, relative to `build/<target>/`, which is where ninja
/// runs (S01).
pub const SYSROOT: &str = "sysroot";

/// The archive rule for `ar`. `forge build` resolves the name first: a host that
/// ships `llvm-ar-21` and no unversioned `llvm-ar` would otherwise fail at the
/// first library, with `rule lib` naming a command that does not exist.
pub fn archive(ar: &str) -> String {
    format!("{ar} rcs $out $in")
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Format {
    MachO,
    Pe,
    Elf,
    Host,
}

#[derive(Clone, Copy)]
enum Triple {
    /// `<arch>-graphyx-macosx<DEPLOYMENT>` (ADR-03).
    Darwin,
    Fixed(&'static str),
    /// Clang's default, the build host's own triple.
    Host,
}

pub struct Target {
    pub name: &'static str,
    /// The architecture as ld64 and mig spell it; empty for `host`.
    pub arch: &'static str,
    pub format: Format,
    triple: Triple,
}

/// The S01 target table.
pub const TARGETS: &[Target] = &[
    Target {
        name: "x86_64-graphyx",
        arch: "x86_64",
        format: Format::MachO,
        triple: Triple::Darwin,
    },
    Target {
        name: "arm64-graphyx",
        arch: "arm64",
        format: Format::MachO,
        triple: Triple::Darwin,
    },
    Target {
        name: "riscv64-graphyx",
        arch: "riscv64",
        format: Format::MachO,
        triple: Triple::Darwin,
    },
    Target {
        name: "x86_64-uefi",
        arch: "x86_64",
        format: Format::Pe,
        triple: Triple::Fixed("x86_64-pc-windows-gnu"),
    },
    Target {
        name: "arm64-uefi",
        arch: "arm64",
        format: Format::Pe,
        triple: Triple::Fixed("aarch64-pc-windows-gnu"),
    },
    Target {
        name: "riscv64-uefi",
        arch: "riscv64",
        format: Format::Pe,
        triple: Triple::Fixed("riscv64-graphyx-elf"),
    },
    Target {
        name: "x86_64-testkernel",
        arch: "x86_64",
        format: Format::MachO,
        triple: Triple::Darwin,
    },
    Target {
        name: "arm64-testkernel",
        arch: "arm64",
        format: Format::MachO,
        triple: Triple::Darwin,
    },
    Target {
        name: "riscv64-testkernel",
        arch: "riscv64",
        format: Format::Elf,
        triple: Triple::Fixed("riscv64-graphyx-elf"),
    },
    Target {
        name: "host",
        arch: "",
        format: Format::Host,
        triple: Triple::Host,
    },
];

pub fn target(name: &str) -> Option<&'static Target> {
    TARGETS.iter().find(|t| t.name == name)
}

/// The levels a manifest's `optimize` may name and the flag of each, one line
/// a level (ADR-760). `Tools/forge/optimize-levels` is the one copy.
const OPTIMIZE_LEVELS: &str = include_str!("../optimize-levels");

/// The level of a component that names none: what Xcode's release
/// configuration has, and so what Apple ships (ADR-273).
pub const DEFAULT_OPTIMIZE: &str = "size";

/// (level, flag) for every line of the table.
pub fn optimize_levels() -> impl Iterator<Item = (&'static str, &'static str)> {
    OPTIMIZE_LEVELS
        .lines()
        .filter_map(|line| line.split_once(' '))
}

/// The flag of an `optimize` level; the empty name is the default level.
pub fn optimize_flag(level: &str) -> Option<&'static str> {
    let level = if level.is_empty() {
        DEFAULT_OPTIMIZE
    } else {
        level
    };
    optimize_levels()
        .find(|(name, _)| *name == level)
        .map(|(_, flag)| flag)
}

/// A word that sets clang's optimisation level: `-O`, `-O2`, `-Os`, `-Ofast`.
pub fn is_optimize_flag(word: &str) -> bool {
    word.starts_with("-O")
}

/// The code-generation words of a compile command (ADR-762): all of `words`
/// except those that say what the code is built for and against, which a
/// build of the same sources on another system cannot take over. Those are
/// the target, the sysroot, where headers are found, macros, the language
/// (`-std=`, `-x`, and `-fblocks`, which another compiler may not have) and
/// the warnings. A word this does not know stays, so a new flag shows up as a
/// difference and not as silence.
pub fn codegen<'a>(words: impl IntoIterator<Item = &'a str>) -> Vec<&'a str> {
    // Options whose value is the next word.
    const WITH_VALUE: &[&str] = &[
        "-target",
        "-isysroot",
        "-I",
        "-iquote",
        "-isystem",
        "-idirafter",
        "-iframework",
        "-F",
        "-include",
        "-imacros",
        "-D",
        "-U",
        "-x",
        "-MF",
        "-MT",
        "-MQ",
        "-o",
    ];
    const ALONE: &[&str] = &[
        "-nostdlibinc",
        "-nostdinc",
        "-nostdinc++",
        "-w",
        "-pedantic",
        "-fblocks",
        "-MD",
        "-MMD",
        "-c",
    ];
    const PREFIXES: &[&str] = &[
        "--target=",
        "--sysroot=",
        "-I",
        "-iquote",
        "-isystem",
        "-iframework",
        "-F",
        "-D",
        "-U",
        "-W",
        "-std=",
        "-pedantic-",
    ];
    let mut kept = Vec::new();
    let mut words = words.into_iter();
    while let Some(word) = words.next() {
        if WITH_VALUE.contains(&word) {
            words.next();
        } else if !ALONE.contains(&word) && !PREFIXES.iter().any(|p| word.starts_with(p)) {
            kept.push(word);
        }
    }
    kept
}

impl Target {
    /// The clang `--target`, or None for the host.
    pub fn triple(&self) -> Option<String> {
        match self.triple {
            Triple::Darwin => Some(format!("{}-graphyx-macosx{DEPLOYMENT}", self.arch)),
            Triple::Fixed(t) => Some(t.to_string()),
            Triple::Host => None,
        }
    }

    /// Whether compiles for this target take the component's `optimize`
    /// (ADR-760). The loader, the ELF test kernel and host tools get no level
    /// from forge.
    pub fn takes_optimize(&self) -> bool {
        self.format == Format::MachO
    }

    /// What every C-family and assembler compile for this target starts with.
    /// Only the host sees host headers; every other target sees its sysroot.
    pub fn compile_flags(&self, sysroot: &str) -> String {
        match self.triple() {
            // XNU compiles with `-nostdlibinc`: the C library's headers are
            // dropped, clang's own are not, because XNU reaches them through
            // EXTERNAL_HEADERS/stdarg.h and `#include_next`. `-nostdinc` would
            // drop those too.
            Some(triple) => {
                let stdinc = if self.format == Format::Elf {
                    "-nostdinc"
                } else {
                    "-nostdlibinc"
                };
                // Apple's clang enables blocks by default and XNU's headers
                // use block types unconditionally (`osfmk/kern/zalloc.h`,
                // `lock_group.h`); upstream clang needs `-fblocks` said out
                // loud. XNU's Makefiles never pass it, so the default is the
                // only place it can come from.
                let blocks = match self.format {
                    Format::MachO => " -fblocks",
                    _ => "",
                };
                // The optimisation level is not here: it is the component's
                // `optimize` (ADR-760), which each compile names once.
                format!(
                    "--target={triple} -ffreestanding -fno-builtin {stdinc} -isysroot {sysroot}{blocks}"
                )
            }
            None => String::new(),
        }
    }

    /// The link command for a component of `kind`, or None when no linker in
    /// the table produces that kind for this target (ADR-04 picks the linker).
    pub fn link(&self, kind: &str) -> Option<String> {
        self.link_with(kind, false)
    }

    /// As `link`, but `apple` selects Apple's ld64 where ld64.lld lacks an
    /// option the link needs (`-upward_library`, GAP-66 / ADR-133).
    pub fn link_with(&self, kind: &str, apple: bool) -> Option<String> {
        // The per-dep `-L` of S01 is in `$link_flags`.
        let tail = "$link_flags $ldflags $in -o $out";
        match self.format {
            Format::MachO => {
                // Chained fixups are what Apple's linker emits for this
                // deployment target, and binding through them needs no
                // dyld_stub_binder from a libSystem that does not exist yet.
                // Everything is signed when an image is put together, so
                // ld64 must not sign what it links for arm64 itself.
                let tool = if apple {
                    "ld64 -no_adhoc_codesign"
                } else {
                    "ld64.lld -no_adhoc_codesign"
                };
                let ld = format!(
                    "{tool} -arch {} -platform_version macos {DEPLOYMENT} {DEPLOYMENT} -fixup_chains",
                    self.arch
                );
                let testkernel = self.name.ends_with("-testkernel");
                match kind {
                    "executable" | "app" if !testkernel => Some(format!("{ld} {tail}")),
                    "dylib" | "framework" if !testkernel => {
                        Some(format!("{ld} -dylib -install_name $install_name {tail}"))
                    }
                    // ld64.lld 21.1.6 prints "not yet implemented" for
                    // -dylinker and writes MH_EXECUTE (GAP-66), so the
                    // dynamic linker uses Apple's ld64 (ADR-133).
                    "dynamic-linker" if !testkernel => Some(format!(
                        "ld64 -no_adhoc_codesign -arch {} -platform_version macos {DEPLOYMENT} {DEPLOYMENT} -fixup_chains \
                         -dylinker -dylinker_install_name $install_name -e __dyld_start {tail}",
                        self.arch
                    )),
                    "bundle" | "plugin" | "xpc-service" | "dext" if !testkernel => {
                        Some(format!("{ld} -bundle {tail}"))
                    }
                    // ld64.lld has no -kext; Apple ld64 arrives in stage 1 (W1).
                    "kext" if !testkernel => Some(format!(
                        "ld64 -arch {} -kext $link_flags $ldflags $in -o $out",
                        self.arch
                    )),
                    // S02: the loader enters at __TEXT.vmaddr + entryoff.
                    "test-kernel" if testkernel => {
                        let base = if self.arch == "arm64" {
                            "0xfffffe0007004000"
                        } else {
                            "0xffffff8000200000"
                        };
                        Some(format!(
                            "{ld} -e __start -pagezero_size 0 -image_base {base} {tail}"
                        ))
                    }
                    _ => None,
                }
            }
            // riscv64-uefi links with ld.lld and converts with elf2pe; that
            // pair is Boot/build.sh's until forge builds the loader.
            Format::Pe if kind == "uefi-app" && self.arch != "riscv64" => Some(String::from(
                "lld-link -subsystem:efi_application -entry:efi_main -nodefaultlib \
                 -align:4096 -filealign:4096 $ldflags -out:$out $in",
            )),
            Format::Elf if kind == "test-kernel" => Some(String::from(
                "ld.lld -m elf64lriscv -nostdlib -static $ldflags $in -o $out",
            )),
            Format::Host if matches!(kind, "executable" | "host-tool") => {
                Some(String::from("clang -fuse-ld=lld $ldflags $in -o $out"))
            }
            _ => None,
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn the_deployment_version_is_the_file_without_its_newline() {
        assert_eq!(DEPLOYMENT, "26.5");
    }

    #[test]
    fn darwin_keeps_clangs_headers_and_elf_drops_them() {
        for name in ["x86_64-graphyx", "arm64-graphyx"] {
            let flags = target(name).unwrap().compile_flags(SYSROOT);
            assert!(flags.contains(" -nostdlibinc "), "{name}: {flags}");
            assert!(!flags.contains("-nostdinc"), "{name}: {flags}");
            assert!(flags.contains(" -fblocks"), "{name}: {flags}");
        }
        // An ELF target keeps the strict form: no headers but its own sysroot's.
        let elf = target("riscv64-testkernel").unwrap().compile_flags(SYSROOT);
        assert!(elf.contains(" -nostdinc "), "{elf}");
        assert!(!elf.contains("-nostdlibinc"), "{elf}");
        assert!(!elf.contains("-fblocks"), "{elf}");
    }

    /// The level is the component's (ADR-760): what a compile starts with
    /// names none, so that no command line has two.
    #[test]
    fn the_target_flags_name_no_optimisation_level() {
        for t in TARGETS {
            let flags = t.compile_flags(SYSROOT);
            assert!(
                !flags.split(' ').any(is_optimize_flag),
                "{}: {flags}",
                t.name
            );
        }
        assert_eq!(target("host").unwrap().compile_flags(SYSROOT), "");
    }

    #[test]
    fn the_level_table_has_the_three_levels_and_size_is_the_default() {
        let levels: Vec<_> = optimize_levels().collect();
        assert_eq!(
            levels,
            [("size", "-Os"), ("speed", "-O2"), ("fastest", "-O3")]
        );
        assert_eq!(optimize_flag(""), Some("-Os"));
        assert_eq!(optimize_flag("speed"), Some("-O2"));
        assert_eq!(optimize_flag("-O2"), None);
        assert_eq!(optimize_flag("Speed"), None);
        for (_, flag) in levels {
            assert!(is_optimize_flag(flag), "{flag}");
        }
    }

    #[test]
    fn only_darwin_targets_take_the_level() {
        for (name, takes) in [
            ("x86_64-graphyx", true),
            ("arm64-graphyx", true),
            ("x86_64-testkernel", true),
            ("x86_64-uefi", false),
            ("riscv64-testkernel", false),
            ("host", false),
        ] {
            assert_eq!(target(name).unwrap().takes_optimize(), takes, "{name}");
        }
    }

    /// What is left is how the code is compiled; what goes says for what.
    #[test]
    fn codegen_drops_the_target_the_sysroot_headers_and_macros() {
        let base = target("x86_64-graphyx").unwrap().compile_flags(SYSROOT);
        let words = base.split(' ').chain([
            "-O2",
            "-Iinclude",
            "-I",
            "dir",
            "-DKERNEL",
            "-D",
            "X=1",
            "-Wall",
            "-std=gnu11",
            "-mno-red-zone",
            "-include",
            "prefix.h",
            "-falign-functions=64",
            "-x",
            "c++",
            "-MD",
            "-MF",
            "a.d",
            "-c",
            "-o",
            "a.o",
        ]);
        assert_eq!(
            codegen(words),
            [
                "-ffreestanding",
                "-fno-builtin",
                "-O2",
                "-mno-red-zone",
                "-falign-functions=64"
            ]
        );
    }

    #[test]
    fn codegen_keeps_a_word_it_does_not_know() {
        assert_eq!(
            codegen(["-fnew-thing", "-mcpu=x"]),
            ["-fnew-thing", "-mcpu=x"]
        );
    }

    #[test]
    fn darwin_targets_use_the_adr03_triple_and_os_version() {
        for (name, arch) in [("x86_64-graphyx", "x86_64"), ("arm64-graphyx", "arm64")] {
            let t = target(name).unwrap();
            assert!(
                t.compile_flags(SYSROOT)
                    .starts_with(&format!("--target={arch}-graphyx-macosx26.5 ")),
                "{name}"
            );
            let link = t.link("dylib").unwrap();
            assert!(
                link.contains("-platform_version macos 26.5 26.5 -fixup_chains"),
                "{link}"
            );
        }
    }

    /// The uefi targets share an arch prefix with the Darwin ones; the table,
    /// not the name, says they link PE with lld-link.
    #[test]
    fn uefi_targets_are_pe_not_macho() {
        let t = target("x86_64-uefi").unwrap();
        assert_eq!(t.format, Format::Pe);
        assert!(t.compile_flags(SYSROOT).contains("x86_64-pc-windows-gnu"));
        assert!(t.link("uefi-app").unwrap().starts_with("lld-link"));
        assert!(t.link("dylib").is_none());
    }

    #[test]
    fn test_kernels_link_at_the_s02_image_base() {
        let x86 = target("x86_64-testkernel")
            .unwrap()
            .link("test-kernel")
            .unwrap();
        assert!(
            x86.contains("-pagezero_size 0 -image_base 0xffffff8000200000"),
            "{x86}"
        );
        let arm = target("arm64-testkernel")
            .unwrap()
            .link("test-kernel")
            .unwrap();
        assert!(arm.contains("-image_base 0xfffffe0007004000"), "{arm}");
        assert!(target("x86_64-graphyx")
            .unwrap()
            .link("test-kernel")
            .is_none());
    }

    #[test]
    fn host_builds_see_host_headers_and_no_darwin_flags() {
        let host = target("host").unwrap();
        assert_eq!(host.compile_flags(SYSROOT), "");
        let link = host.link("host-tool").unwrap();
        assert!(!link.contains("platform_version"), "{link}");
    }

    #[test]
    fn a_kext_needs_apple_ld64() {
        let link = target("x86_64-graphyx").unwrap().link("kext").unwrap();
        assert!(link.starts_with("ld64 -arch x86_64 -kext"), "{link}");
    }
}
