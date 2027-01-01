// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors
use serde::Deserialize;
use std::io::Read;
use std::path::{Path, PathBuf};
use std::process::{Command, Stdio};
use std::sync::mpsc::{Receiver, RecvTimeoutError};
use std::time::{Duration, Instant};

/// One `test.toml` (S01, S09). A file without `kind` is a schema fixture rather
/// than a test, so discovery keeps it but `forge test` does not run it.
#[derive(Debug, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct Spec {
    pub name: String,
    #[serde(default)]
    kind: String,
    #[serde(default)]
    run: String,
    #[serde(default)]
    arches: Vec<String>,
    /// Seconds; 0 is no limit.
    #[serde(default)]
    timeout: u64,
    #[serde(default)]
    expect: String,
}

/// The exit status a test uses to say its check cannot run on this host.
const SKIP_STATUS: i32 = 77;

/// How a test that did not fail ended.
#[derive(Debug, PartialEq)]
enum Outcome {
    Pass,
    /// The check could not run here; the text is the reason.
    Skip(String),
}

struct Found {
    dir: PathBuf,
    spec: Spec,
}

/// Builds a component for target `host` and returns its program: what a
/// `host` test runs.
pub type BuildHost<'a> = &'a dyn Fn(&str) -> Result<PathBuf, String>;

/// Builds a component for a Darwin target, with the S02 Mach-O assertion
/// after every link: what a `build` test runs.
pub type BuildTarget<'a> = &'a dyn Fn(&str, &str) -> Result<(), String>;

/// Runs the selected tests. The kinds (S01):
///
/// - `script`: `run` is a shell command, run in the test's directory, with
///   `FORGE` set to this forge so the script can drive it;
/// - `host`: `run` names a component that forge builds for target `host`; its
///   program runs in the test's directory;
/// - `build`: `run` names a component that forge builds, with the Mach-O
///   assertion, for `<arch>-graphyx` for each entry of `arches`;
/// - `qemu`: `run` boots QEMU, once per entry of `arches` with `TEST_ARCH` set,
///   after forge has found `qemu-system-<arch>`. Until S09 builds images it is a
///   boot script, not an image name.
///
/// Each must exit 0 within `timeout` and, when `expect` is set, print it as
/// a whole line. A `script`, `host` or `qemu` test that exits 77 (the automake
/// convention) could not run its check on this host: it counts as skipped,
/// never as passed, and its last output line is shown as the reason.
pub fn run(
    tree: &Path,
    names: &[String],
    build_host: BuildHost,
    build_target: BuildTarget,
) -> Result<(), String> {
    let found = discover(&tree.join("Tests"))?;
    if found.is_empty() {
        return Err(String::from("error: E-NO-TEST: no test.toml under Tests/"));
    }
    let selected: Vec<&Found> = if names.is_empty() {
        found.iter().collect()
    } else {
        let mut picked = Vec::new();
        for name in names {
            let hit = found.iter().find(|f| f.spec.name == *name);
            match hit {
                Some(f) => picked.push(f),
                None => return Err(format!("error: E-NO-TEST: no test named '{name}'")),
            }
        }
        picked
    };
    let mut passed = 0;
    let mut failed = 0;
    let mut skipped = 0;
    for f in selected {
        let result = match f.spec.kind.as_str() {
            "" => {
                skipped += 1;
                continue;
            }
            "script" => shell(&f.dir, &f.spec, None),
            "host" => build_host(&f.spec.run).and_then(|program| {
                let mut command = Command::new(program);
                command.current_dir(&f.dir);
                execute(command, &f.spec)
            }),
            "build" => build(&f.spec, build_target).map(|()| Outcome::Pass),
            "qemu" => qemu(
                &f.dir,
                &f.spec,
                &std::env::var_os("PATH").unwrap_or_default(),
            ),
            other => {
                return Err(format!(
                    "error: E-TEST-KIND: {}: unknown kind '{other}'",
                    f.spec.name
                ))
            }
        };
        match result {
            Ok(Outcome::Pass) => {
                passed += 1;
                println!("ok   {}", f.spec.name);
            }
            Ok(Outcome::Skip(reason)) => {
                skipped += 1;
                println!("SKIP {}: {reason}", f.spec.name);
            }
            Err(message) => {
                failed += 1;
                println!("FAIL {}: {message}", f.spec.name);
            }
        }
    }
    println!("test: {passed} passed, {failed} failed, {skipped} skipped");
    if failed > 0 {
        return Err(format!("error: E-TEST-FAIL: {failed} test(s) failed"));
    }
    Ok(())
}

fn shell(dir: &Path, spec: &Spec, arch: Option<&str>) -> Result<Outcome, String> {
    if spec.run.is_empty() {
        return Err(String::from("error: E-SCHEMA: missing `run`"));
    }
    let forge = std::env::current_exe().map_err(|e| format!("error: locate forge: {e}"))?;
    let mut command = Command::new("sh");
    command
        .arg("-c")
        .arg(&spec.run)
        .current_dir(dir)
        .env("FORGE", forge);
    if let Some(arch) = arch {
        command.env("TEST_ARCH", arch);
    }
    execute(command, spec)
}

fn build(spec: &Spec, build_target: BuildTarget) -> Result<(), String> {
    if spec.run.is_empty() || spec.arches.is_empty() {
        return Err(String::from(
            "error: E-SCHEMA: a build test names its component in `run` and its `arches`",
        ));
    }
    for arch in &spec.arches {
        build_target(&spec.run, &format!("{arch}-graphyx"))?;
    }
    Ok(())
}

fn qemu(dir: &Path, spec: &Spec, path: &std::ffi::OsStr) -> Result<Outcome, String> {
    if spec.arches.is_empty() {
        return Err(String::from(
            "error: E-SCHEMA: a qemu test names its `arches`",
        ));
    }
    for arch in &spec.arches {
        let system = match arch.as_str() {
            "arm64" => "qemu-system-aarch64",
            "x86_64" => "qemu-system-x86_64",
            "riscv64" => "qemu-system-riscv64",
            other => return Err(format!("error: E-SCHEMA: unknown arch '{other}'")),
        };
        if !std::env::split_paths(path).any(|d| d.join(system).is_file()) {
            return Err(format!("error: E-TEST-RUN: {system} is not on PATH"));
        }
        if let Outcome::Skip(reason) = shell(dir, spec, Some(arch))? {
            return Ok(Outcome::Skip(format!("{arch}: {reason}")));
        }
    }
    Ok(Outcome::Pass)
}

/// Runs the test program in its own process group, so a timeout stops QEMU
/// and anything else it started, not only the shell. The deadline covers the
/// output as well: a process that left the group can hold the pipes open
/// after the program exits, and forge does not wait for it. forge cannot kill such
/// a process (setsid), so it outlives the timeout. A test without `timeout`
/// has no limit, as S01 sets no default: forge waits for its output to close.
fn execute(mut command: Command, spec: &Spec) -> Result<Outcome, String> {
    use std::os::unix::process::CommandExt;
    let mut child = command
        .stdout(Stdio::piped())
        .stderr(Stdio::piped())
        .process_group(0)
        .spawn()
        .map_err(|e| format!("error: E-TEST-RUN: {e}"))?;
    let (send, output) = std::sync::mpsc::channel();
    let pipes: [Option<Box<dyn Read + Send>>; 2] = [
        child.stdout.take().map(|p| Box::new(p) as _),
        child.stderr.take().map(|p| Box::new(p) as _),
    ];
    for pipe in pipes.into_iter().flatten() {
        drain(pipe, send.clone());
    }
    drop(send);
    let limit = (spec.timeout > 0).then(|| Instant::now() + Duration::from_secs(spec.timeout));
    let timed_out = |what: &str| format!("error: E-TEST-TIMEOUT: {what} after {}s", spec.timeout);
    let status = loop {
        if let Some(status) = child
            .try_wait()
            .map_err(|e| format!("error: E-TEST-RUN: {e}"))?
        {
            break status;
        }
        if limit.is_some_and(|l| Instant::now() >= l) {
            kill_group(child.id());
            let _ = child.wait();
            // A pipe that a process outside the group holds stays open, so
            // what the test printed is read for a moment only.
            let (text, _) = collect(&output, Some(Instant::now() + Duration::from_secs(1)));
            return Err(with_tail(timed_out("still running"), &text));
        }
        std::thread::sleep(Duration::from_millis(50));
    };
    let (text, complete) = collect(&output, limit);
    if !complete {
        kill_group(child.id());
        return Err(with_tail(
            timed_out("output still held open by a process the test started"),
            &text,
        ));
    }
    if status.code() == Some(SKIP_STATUS) {
        let reason = text
            .lines()
            .rev()
            .find(|l| !l.trim().is_empty())
            .unwrap_or("no reason given");
        return Ok(Outcome::Skip(reason.trim().to_string()));
    }
    if !status.success() {
        return Err(with_tail(
            format!("error: E-TEST-STATUS: exited {status}"),
            &text,
        ));
    }
    if !spec.expect.is_empty() && !text.lines().any(|line| line == spec.expect) {
        return Err(with_tail(
            format!("error: E-TEST-EXPECT: no output line is {:?}", spec.expect),
            &text,
        ));
    }
    Ok(Outcome::Pass)
}

/// Lines of a failed test's output that forge shows with the failure.
const TAIL_LINES: usize = 40;

/// Reads both pipes' text until they close or `until` passes; false when the
/// deadline came first.
fn collect(output: &Receiver<String>, until: Option<Instant>) -> (String, bool) {
    let mut text = String::new();
    for _ in 0..2 {
        let part = match until {
            Some(t) => output.recv_timeout(t.saturating_duration_since(Instant::now())),
            None => output.recv().map_err(|_| RecvTimeoutError::Disconnected),
        };
        match part {
            Ok(part) => text.push_str(&part),
            Err(RecvTimeoutError::Disconnected) => break,
            Err(RecvTimeoutError::Timeout) => return (text, false),
        }
    }
    (text, true)
}

fn with_tail(message: String, text: &str) -> String {
    let lines: Vec<&str> = text.lines().collect();
    if lines.is_empty() {
        return message;
    }
    let tail = &lines[lines.len().saturating_sub(TAIL_LINES)..];
    format!(
        "{message}\n---- last {} lines of output ----\n{}",
        tail.len(),
        tail.join("\n")
    )
}

fn kill_group(leader: u32) {
    let _ = Command::new("sh")
        .arg("-c")
        .arg(format!("kill -KILL -{leader} 2>/dev/null"))
        .status();
}

/// Reads a pipe to its end on a thread of its own and sends what it read.
fn drain(mut pipe: Box<dyn Read + Send>, send: std::sync::mpsc::Sender<String>) {
    std::thread::spawn(move || {
        let mut bytes = Vec::new();
        let _ = pipe.read_to_end(&mut bytes);
        let _ = send.send(String::from_utf8_lossy(&bytes).into_owned());
    });
}

/// Every test under `dir`, by name. `forge test <name>` must pick one test, so
/// a name may be used once.
fn discover(dir: &Path) -> Result<Vec<Found>, String> {
    let mut found = Vec::new();
    walk(dir, &mut found)?;
    found.sort_by(|a, b| {
        a.spec
            .name
            .cmp(&b.spec.name)
            .then_with(|| a.dir.cmp(&b.dir))
    });
    if let Some(pair) = found.windows(2).find(|p| p[0].spec.name == p[1].spec.name) {
        return Err(format!(
            "error: E-DUP-NAME: test '{}' is named in {} and {}",
            pair[0].spec.name,
            pair[0].dir.join("test.toml").display(),
            pair[1].dir.join("test.toml").display()
        ));
    }
    Ok(found)
}

fn walk(dir: &Path, found: &mut Vec<Found>) -> Result<(), String> {
    let Ok(entries) = std::fs::read_dir(dir) else {
        return Ok(());
    };
    for entry in entries.flatten() {
        let path = entry.path();
        if path.is_dir() {
            // Not through a link, which may lead back up and never end, and not
            // into `.scratch`, where the runs of tests leave copies of tests.
            let link = std::fs::symlink_metadata(&path).is_ok_and(|m| m.file_type().is_symlink());
            if link || path.file_name().is_some_and(|name| name == ".scratch") {
                continue;
            }
            walk(&path, found)?;
        } else if path.file_name().map(|n| n == "test.toml").unwrap_or(false) {
            let text = std::fs::read_to_string(&path)
                .map_err(|e| format!("error: read {}: {e}", path.display()))?;
            let spec: Spec = toml::from_str(&text)
                .map_err(|e| format!("error: E-SCHEMA: {}: {e}", path.display()))?;
            found.push(Found {
                dir: path.parent().unwrap_or(dir).to_path_buf(),
                spec,
            });
        }
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;

    fn no_host(name: &str) -> Result<PathBuf, String> {
        Err(format!("no host build of {name} in this test"))
    }

    fn no_target(name: &str, target: &str) -> Result<(), String> {
        Err(format!("no build of {name} for {target} in this test"))
    }

    fn tree(label: &str, body: &str) -> PathBuf {
        let dir = std::env::temp_dir().join(format!("forge-test-{}-{label}", std::process::id()));
        std::fs::create_dir_all(dir.join("Tests/demo")).unwrap();
        std::fs::write(dir.join("Tests/demo/test.toml"), body).unwrap();
        dir
    }

    #[test]
    fn discovery_enters_no_link_and_no_scratch() {
        let dir = tree("walk", "name = \"t\"\nkind = \"script\"\nrun = \"true\"\n");
        let tests = dir.join("Tests");
        std::fs::create_dir_all(tests.join(".scratch/run")).unwrap();
        std::fs::copy(
            tests.join("demo/test.toml"),
            tests.join(".scratch/run/test.toml"),
        )
        .unwrap();
        std::os::unix::fs::symlink(&tests, tests.join("demo/up")).unwrap();
        let found = discover(&tests).unwrap();
        assert_eq!(found.len(), 1, "a test was found twice, or in .scratch");
    }

    #[test]
    fn a_passing_script_test_reports_ok() {
        let dir = tree(
            "pass",
            "name = \"demo\"\nkind = \"script\"\nrun = \"echo hello\"\nexpect = \"hello\"\n",
        );
        assert!(run(&dir, &[], &no_host, &no_target).is_ok());
        std::fs::remove_dir_all(&dir).ok();
    }

    /// Exit 77 is a skip, with the last output line as the reason, even when
    /// the expected line was printed.
    #[test]
    fn exit_77_skips_the_test() {
        let spec: Spec = toml::from_str(
            "name = \"demo\"\nkind = \"script\"\nrun = \"echo ok; echo no image here; exit 77\"\nexpect = \"ok\"\n",
        )
        .unwrap();
        let outcome = shell(&std::env::temp_dir(), &spec, None).unwrap();
        assert_eq!(outcome, Outcome::Skip(String::from("no image here")));
    }

    /// A script test drives the forge that runs it, not whichever forge is on PATH.
    #[test]
    fn a_script_test_gets_this_rv() {
        let exe = std::env::current_exe().unwrap();
        let dir = tree(
            "forge-env",
            &format!(
                "name = \"demo\"\nkind = \"script\"\nrun = \"test \\\"$FORGE\\\" = '{}'\"\n",
                exe.display()
            ),
        );
        assert!(run(&dir, &[], &no_host, &no_target).is_ok());
        std::fs::remove_dir_all(&dir).ok();
    }

    #[test]
    fn missing_expected_output_fails_the_test() {
        let dir = tree(
            "expect",
            "name = \"demo\"\nkind = \"script\"\nrun = \"echo hello\"\nexpect = \"goodbye\"\n",
        );
        let err = run(&dir, &[], &no_host, &no_target).unwrap_err();
        assert!(err.contains("E-TEST-FAIL"), "{err}");
        std::fs::remove_dir_all(&dir).ok();
    }

    /// `expect` is a line of the output, not a piece of one (S01).
    #[test]
    fn expect_matches_a_whole_line() {
        let spec = |expect: &str| -> Spec {
            toml::from_str(&format!(
                "name = \"demo\"\nkind = \"script\"\nrun = \"echo 'forge: 14 passed'\"\nexpect = \"{expect}\"\n"
            ))
            .unwrap()
        };
        let dir = std::env::temp_dir();
        assert!(shell(&dir, &spec("forge: 14 passed"), None).is_ok());
        let err = shell(&dir, &spec("4 passed"), None).unwrap_err();
        assert!(err.contains("E-TEST-EXPECT"), "{err}");
    }

    /// A failing test shows the end of what it printed, whatever failed.
    #[test]
    fn a_nonzero_exit_fails_the_test_and_shows_its_output() {
        let spec: Spec = toml::from_str(
            "name = \"demo\"\nkind = \"script\"\nrun = \"seq 1 50; exit 4\"\nexpect = \"51\"\n",
        )
        .unwrap();
        let err = shell(&std::env::temp_dir(), &spec, None).unwrap_err();
        assert!(err.starts_with("error: E-TEST-STATUS"), "{err}");
        assert!(err.contains("\n11\n12\n") && err.ends_with("\n50"), "{err}");
        assert!(!err.contains("\n10\n"), "{err}");
    }

    #[test]
    fn a_test_file_takes_only_schema_keys() {
        let dir = tree(
            "unknown-key",
            "name = \"demo\"\nkind = \"script\"\nrun = \"true\"\nexpected = \"ok\"\n",
        );
        let err = run(&dir, &[], &no_host, &no_target).unwrap_err();
        assert!(
            err.contains("E-SCHEMA") && err.contains("expected"),
            "{err}"
        );
        std::fs::remove_dir_all(&dir).ok();
    }

    #[test]
    fn a_test_name_is_used_once() {
        let dir = tree(
            "dup-name",
            "name = \"demo\"\nkind = \"script\"\nrun = \"true\"\n",
        );
        std::fs::create_dir_all(dir.join("Tests/again")).unwrap();
        std::fs::write(
            dir.join("Tests/again/test.toml"),
            "name = \"demo\"\nkind = \"script\"\nrun = \"false\"\n",
        )
        .unwrap();
        let err = run(&dir, &[String::from("demo")], &no_host, &no_target).unwrap_err();
        assert!(err.contains("E-DUP-NAME: test 'demo'"), "{err}");
        std::fs::remove_dir_all(&dir).ok();
    }

    #[test]
    fn an_unknown_name_is_an_error() {
        let dir = tree(
            "name",
            "name = \"demo\"\nkind = \"script\"\nrun = \"true\"\n",
        );
        let err = run(&dir, &[String::from("other")], &no_host, &no_target).unwrap_err();
        assert!(err.contains("E-NO-TEST"), "{err}");
        assert!(run(&dir, &[String::from("demo")], &no_host, &no_target).is_ok());
        std::fs::remove_dir_all(&dir).ok();
    }

    #[test]
    fn a_schema_fixture_without_kind_is_skipped() {
        let dir = tree("fixture", "name = \"demo\"\n");
        assert!(run(&dir, &[], &no_host, &no_target).is_ok());
        std::fs::remove_dir_all(&dir).ok();
    }

    /// The gate image has util-linux's `setsid`; macOS does not, so the two
    /// cases that build a process outside the test's group cannot run there.
    fn host_has(tool: &str) -> bool {
        std::process::Command::new(tool)
            .arg("--version")
            .output()
            .map(|out| out.status.success())
            .unwrap_or(false)
    }

    /// The timeout holds even when a process that left the test's process
    /// group keeps its output open: forge stops waiting for that output too.
    #[test]
    fn a_test_that_outlives_its_timeout_fails() {
        for (label, command) in [
            ("timeout", "sleep 20 & sleep 20"),
            ("timeout-setsid", "setsid sleep 20 & sleep 20"),
            ("timeout-held", "setsid sleep 20 & exit 0"),
        ] {
            if command.contains("setsid") && !host_has("setsid") {
                eprintln!("skipped {label}: setsid is not on this host");
                continue;
            }
            let dir = tree(
                label,
                &format!("name = \"demo\"\nkind = \"script\"\nrun = \"{command}\"\ntimeout = 1\n"),
            );
            let started = Instant::now();
            let err = run(&dir, &[], &no_host, &no_target).unwrap_err();
            assert!(err.contains("E-TEST-FAIL"), "{command}: {err}");
            assert!(
                started.elapsed() < Duration::from_secs(10),
                "{command}: took {:?}",
                started.elapsed()
            );
            std::fs::remove_dir_all(&dir).ok();
        }
    }

    #[test]
    fn a_host_test_runs_the_program_built() {
        let dir = tree(
            "host",
            "name = \"demo\"\nkind = \"host\"\nrun = \"tool\"\nexpect = \"tool ran\"\n",
        );
        let program = dir.join("tool.sh");
        // Written by a child that has exited before forge runs it: a write fd
        // held here could be inherited by another test's fork and make the
        // exec fail with ETXTBSY.
        let wrote = Command::new("sh")
            .arg("-c")
            .arg("printf '#!/bin/sh\\necho tool ran\\n' >\"$1\" && chmod 755 \"$1\"")
            .arg("sh")
            .arg(&program)
            .status()
            .unwrap();
        assert!(wrote.success());
        let built = |name: &str| {
            assert_eq!(name, "tool");
            Ok(program.clone())
        };
        assert!(run(&dir, &[], &built, &no_target).is_ok());
        std::fs::remove_dir_all(&dir).ok();
    }

    /// S02 `forge test toolchain`: the fixture is built for each named Darwin
    /// target, and a failed build or Mach-O assertion fails the test.
    #[test]
    fn a_build_test_builds_its_component_for_each_arch() {
        let dir = tree(
            "build",
            "name = \"demo\"\nkind = \"build\"\nrun = \"fixture\"\narches = [\"x86_64\", \"arm64\"]\n",
        );
        let built = std::cell::RefCell::new(Vec::new());
        let record = |name: &str, target: &str| {
            built.borrow_mut().push(format!("{name} {target}"));
            Ok(())
        };
        run(&dir, &[], &no_host, &record).expect("both builds pass");
        assert_eq!(
            *built.borrow(),
            ["fixture x86_64-graphyx", "fixture arm64-graphyx"]
        );
        let err = run(&dir, &[], &no_host, &no_target).unwrap_err();
        assert!(err.contains("E-TEST-FAIL"), "{err}");
        std::fs::remove_dir_all(&dir).ok();

        let spec: Spec =
            toml::from_str("name = \"demo\"\nkind = \"build\"\nrun = \"fixture\"\n").unwrap();
        let err = build(&spec, &record).unwrap_err();
        assert!(err.contains("arches"), "{err}");
    }

    #[test]
    fn a_qemu_test_runs_once_per_arch_with_its_qemu() {
        let dir = std::env::temp_dir().join(format!("forge-test-{}-qemu", std::process::id()));
        let bin = dir.join("bin");
        std::fs::create_dir_all(&bin).unwrap();
        let spec: Spec = toml::from_str(
            "name = \"demo\"\nkind = \"qemu\"\nrun = \"echo $TEST_ARCH >> log\"\narches = [\"x86_64\", \"arm64\"]\n",
        )
        .unwrap();
        let err = qemu(&dir, &spec, bin.as_os_str()).unwrap_err();
        assert!(err.contains("qemu-system-x86_64 is not on PATH"), "{err}");
        for q in ["qemu-system-x86_64", "qemu-system-aarch64"] {
            std::fs::write(bin.join(q), "").unwrap();
        }
        qemu(&dir, &spec, bin.as_os_str()).expect("both arches run");
        assert_eq!(
            std::fs::read_to_string(dir.join("log")).unwrap(),
            "x86_64\narm64\n"
        );
        std::fs::remove_dir_all(&dir).ok();
    }
}
