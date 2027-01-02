#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Run on macOS as your normal user (never root, never sudo), with no argument:
#
#   Tests/probes/launchd-probe.sh | tee launchd-probe.txt
#
# It answers the open questions of Docs/spec/launchd.md, R17, R26, R95 to R104,
# R108 to R110 and R112 in Tests/probes/REQUESTS.md: launchctl exit statuses and text, event
# order, throttle and ExitTimeOut timing, the environment of a launchd job,
# bootstrap services, the XPC services of an application, what launchctl says and
# does with domains and disabled jobs, what times, paths and sockets start, and
# what launchd does with event streams. It takes up to twenty minutes. A few
# sockets are open meanwhile, only inside this Mac. R105 and R106 need root and
# are in Tests/probes/launchd-probe-root.sh. R111 needs a compiled helper that is
# not written yet.
#
# It is read-only for the system. It loads only the jobs of the table all_labels
# below, whose labels all start with org.graphyx.probe, into your own gui/<uid>
# and user/<uid> domains, and keeps their files and a small application, which it
# builds with the Mac's own clang, in one mktemp directory. When it ends, also by
# Ctrl-C, SIGTERM, SIGHUP or an error, it ends what it started, boots every label
# of the table out of both domains, whether it was loaded or not, and removes that
# directory. A run after one that was killed with SIGKILL removes what that one
# left. It prints no serial number, user name, host name or list of apps.
# It posts one notification, org.graphyx.probe.note, that no program listens to.
# One thing stays: R98 disables the label org.graphyx.probe.disabled and enables
# it again. macOS then keeps for ever the line that this label is enabled, which
# does nothing; only root could take it out. The last lines of the output say so.
# Its programs end by signals that make no crash report. Only if macOS ends
# xpc_main outside a service in a way no signal handler sees does it write one, as
# for every program; the line "killed by signal" of xpc-main says so.

set -u

PREFIX="org.graphyx.probe"
UID_NUM=$(id -u)
ARCH=$(uname -m)
OSVER=$(sw_vers -productVersion 2>/dev/null || echo unknown)
LC=/bin/launchctl
PIDS=""
TMPDIR_PROBE=""
DISABLED_LABEL="$PREFIX.disabled"
DISABLE_TRIED=""
VARIABLE=GRAPHYX_PROBE_VARIABLE
TYPE_KINDS="none Aqua aqua Background System NoSuchType empty number"
MODES="644 664 666"
KEEP_MAX=40

say() {
	printf '%s\n' "$*"
}

redact() {
	_home=${HOME:-}
	_user=${USER:-${LOGNAME:-}}
	_tmp=${TMPDIR:-/tmp}
	_tmp=${_tmp%/}
	_line=
	while IFS= read -r _line || [ -n "$_line" ]; do
		if [ -n "$TMPDIR_PROBE" ]; then
			_line=${_line//"$TMPDIR_PROBE"/<probe>}
		fi
		_line=${_line//"$_tmp"/<tmp>}
		if [ -n "$_home" ]; then
			_line=${_line//"$_home"/<home>}
		fi
		if [ -n "$_user" ]; then
			_line=${_line//"$_user"/<user>}
		fi
		printf '%s\n' "$_line"
	done
}

indent() {
	_line=
	while IFS= read -r _line || [ -n "$_line" ]; do
		printf '  | %s\n' "$_line"
	done
}

now() {
	date +%s
}

# nap SECONDS: sleeps in steps of a second, so that a signal is seen soon.
nap() {
	_nap=$1
	while [ "$_nap" -gt 0 ]; do
		sleep 1
		_nap=$((_nap - 1))
	done
}

# Every label this script may load. The table is fixed: cleanup goes through all
# of it and does not depend on what the run got to.
all_labels() {
	for _name in env throttle exittimeout control bad legacy idle link disabled kick \
		calendar interval paths queue sockets hide reset keep child \
		stream note nostream; do
		printf '%s.%s\n' "$PREFIX" "$_name"
	done
	for _name in $TYPE_KINDS; do
		printf '%s.type.%s.gui\n%s.type.%s.user\n' "$PREFIX" "$_name" "$PREFIX" "$_name"
	done
	for _name in $MODES; do
		printf '%s.mode.%s\n' "$PREFIX" "$_name"
	done
	_count=1
	while [ "$_count" -le "$KEEP_MAX" ]; do
		printf '%s.keep%d\n' "$PREFIX" "$_count"
		_count=$((_count + 1))
	done
}

# The labels of the table that launchd knows now, as <domain>/<label> lines.
left_jobs() {
	for _label in $(all_labels); do
		for _domain in "gui/$UID_NUM" "user/$UID_NUM"; do
			if "$LC" print "$_domain/$_label" >/dev/null 2>&1 </dev/null; then
				printf '%s/%s\n' "${_domain%%/*}" "$_label"
			fi
		done
	done
}

# Boots every label of the table out of both domains, loaded or not, and waits
# up to 15 seconds for them to go. It may run any number of times.
remove_jobs() {
	for _label in $(all_labels); do
		for _domain in "gui/$UID_NUM" "user/$UID_NUM"; do
			"$LC" bootout "$_domain/$_label" >/dev/null 2>&1 </dev/null || true
		done
	done
	_since=$(now)
	while [ -n "$(left_jobs)" ]; do
		if [ $(($(now) - _since)) -gt 15 ]; then
			break
		fi
		sleep 0.2
	done
}

# 0 if DOMAIN keeps our label as disabled. The label itself holds that word, so
# only the text after the arrow counts.
override_disabled() {
	_text=$("$LC" print-disabled "$1" 2>/dev/null </dev/null)
	case $_text in
	*"\"$DISABLED_LABEL\" => disabled"* | *"\"$DISABLED_LABEL\" => true"*) return 0 ;;
	esac
	return 1
}

# Enables our label again where it is disabled, and in the domain of R98 when
# that check began. 0 if it had to do something.
restore_override() {
	_did=1
	for _domain in "gui/$UID_NUM" "user/$UID_NUM"; do
		if override_disabled "$_domain" ||
			{ [ -n "$DISABLE_TRIED" ] && [ "$_domain" = "$DOMAIN" ]; }; then
			"$LC" enable "$_domain/$DISABLED_LABEL" >/dev/null 2>&1 </dev/null || true
			_did=0
		fi
	done
	return "$_did"
}

# The last lines go to standard output, or to standard error when the reader of
# the pipe has gone.
last() {
	printf '%s\n' "$*" 2>/dev/null || printf '%s\n' "$*" >&2
}

cleanup() {
	trap - EXIT
	# A second signal must not end the cleanup half-way, and the reader of the
	# pipe may be gone already.
	trap '' INT TERM HUP PIPE
	exec 9>&-
	for pid in $PIDS; do
		kill "$pid" >/dev/null 2>&1 || true
	done
	remove_jobs
	_restored=no
	if restore_override; then
		_restored=yes
	fi
	"$LC" unsetenv "$VARIABLE" >/dev/null 2>&1 </dev/null || true
	case $TMPDIR_PROBE in
	*/graphyx-launchd-probe.??????)
		if [ -d "$TMPDIR_PROBE" ]; then
			rm -rf -- "$TMPDIR_PROBE"
		fi
		;;
	esac
	_left=$(left_jobs | tr '\n' ' ')
	last ""
	last "launchd-probe: booted every $PREFIX.* label of its table out of gui and user"
	if [ -n "$TMPDIR_PROBE" ] && [ ! -e "$TMPDIR_PROBE" ]; then
		last "launchd-probe: removed its temporary directory"
	elif [ -n "$TMPDIR_PROBE" ]; then
		last "launchd-probe: its temporary directory is STILL THERE: $TMPDIR_PROBE"
	fi
	if [ "$_restored" = yes ]; then
		if override_disabled "gui/$UID_NUM" || override_disabled "user/$UID_NUM"; then
			last "launchd-probe: $DISABLED_LABEL is STILL DISABLED; run: launchctl enable $DOMAIN/$DISABLED_LABEL"
		else
			last "launchd-probe: $DISABLED_LABEL is enabled again; macOS keeps that line, which does nothing"
		fi
	fi
	if [ -n "$_left" ]; then
		last "launchd-probe: STILL LOADED: $_left"
	else
		last "launchd-probe: nothing left loaded"
	fi
}

if [ "$(uname -s)" != "Darwin" ]; then
	say "launchd-probe: this script runs on macOS only"
	exit 2
fi
if [ "$UID_NUM" -eq 0 ]; then
	say "launchd-probe: run as your normal user, not root and not with sudo"
	exit 2
fi
if [ ! -x "$LC" ]; then
	say "launchd-probe: $LC not found"
	exit 2
fi

DOMAIN="gui/$UID_NUM"
if ! "$LC" print "$DOMAIN" >/dev/null 2>&1; then
	DOMAIN="user/$UID_NUM"
fi
if ! "$LC" print "$DOMAIN" >/dev/null 2>&1; then
	say "launchd-probe: neither gui/$UID_NUM nor user/$UID_NUM is reachable"
	exit 2
fi

# Nothing is loaded or written before these traps are set.
trap cleanup EXIT
trap 'exit 130' INT
trap 'exit 143' TERM
trap 'exit 129' HUP
trap 'exit 141' PIPE

# What an earlier run left, if it was killed in a way no trap sees.
_old=$(left_jobs | tr '\n' ' ')
if [ -n "$_old" ]; then
	say "launchd-probe: an earlier run left these jobs, which are booted out now: $_old"
	remove_jobs
	_old=$(left_jobs | tr '\n' ' ')
	if [ -n "$_old" ]; then
		say "launchd-probe: they do not go away: $_old"
		exit 2
	fi
fi
if restore_override; then
	say "launchd-probe: an earlier run left $DISABLED_LABEL disabled; it is enabled again"
fi

# A directory that an earlier run left, if it was killed: our own, by name.
for _dir in "${TMPDIR:-/tmp}"/graphyx-launchd-probe.??????; do
	if [ -d "$_dir" ] && [ ! -L "$_dir" ] && [ -O "$_dir" ]; then
		say "launchd-probe: an earlier run left a temporary directory, which is removed now"
		rm -rf -- "$_dir"
	fi
done

TMPDIR_PROBE=$(mktemp -d "${TMPDIR:-/tmp}/graphyx-launchd-probe.XXXXXX") || exit 2
cat >"$TMPDIR_PROBE/stamp.sh" <<'EOF'
#!/bin/sh
printf '%s %s\n' "$2" "$(date +%s)" >>"$1"
EOF
chmod 700 "$TMPDIR_PROBE/stamp.sh"

say "GRAPHYX launchd probe"
say "os=$OSVER build=$(sw_vers -buildVersion 2>/dev/null) model=$(sysctl -n hw.model 2>/dev/null) arch=$ARCH domain=${DOMAIN%%/*}"
say "R105 and R106 need root: they are in Tests/probes/launchd-probe-root.sh and are skipped here"

# Runs launchctl and prints its exit status and first lines of text, redacted.
probe_lc() {
	desc="$1"
	shift
	out=$("$LC" "$@" 2>&1)
	rc=$?
	printf 'launchctl %s -> exit %d\n' "$desc" "$rc"
	if [ -n "$out" ]; then
		printf '%s\n' "$out" | redact | head -n 12 | indent
	fi
}

# Waits for a file to appear, up to 20 seconds.  0 if it appeared.
wait_file() {
	start=$(now)
	while [ ! -s "$1" ]; do
		if [ $(($(now) - start)) -gt 20 ]; then
			return 1
		fi
		sleep 0.1
	done
	return 0
}

# Waits until launchctl no longer knows the label, up to 15 seconds.
wait_gone() {
	start=$(now)
	while "$LC" print "$DOMAIN/$1" >/dev/null 2>&1; do
		if [ $(($(now) - start)) -gt 15 ]; then
			return 1
		fi
		sleep 0.1
	done
	return 0
}

wait_path_gone() {
	start=$(now)
	while kill -0 "$1" 2>/dev/null; do
		if [ $(($(now) - start)) -gt 15 ]; then
			return 1
		fi
		sleep 0.05
	done
	return 0
}

provide_plist() {
	label="$1"
	plist="$2"
	out=$("$LC" bootstrap "$DOMAIN" "$plist" 2>&1)
	rc=$?
	printf 'bootstrap %s -> exit %d' "$label" "$rc"
	if [ -n "$out" ]; then
		printf ' text=%s' "$(printf '%s' "$out" | redact | tr '\n' ' ')"
	fi
	printf '\n'
	return "$rc"
}

say ""
say "== launchctl read-only commands =="
probe_lc "help" help
probe_lc "error 0" error 0
probe_lc "error 1" error 1
probe_lc "error 3" error 3
probe_lc "error 113" error 113
probe_lc "error 150" error 150
probe_lc "error 999 (unknown)" error 999
probe_lc "getenv PATH" getenv PATH
probe_lc "limit" limit
missing_count=$("$LC" list 2>/dev/null | wc -l | tr -d ' ')
probe_lc "list (lines=$missing_count)" list "$PREFIX.not-a-job"

say ""
say "== environment and defaults of a job =="
env_label="$PREFIX.env"
cat >"$TMPDIR_PROBE/env-job.sh" <<EOF
#!/bin/sh
{
	echo "umask=\$(umask)"
	echo "cwd=\$(/bin/pwd)"
	echo "uid=\$(/usr/bin/id -u)"
	echo "gid=\$(/usr/bin/id -g)"
	/usr/bin/env
} >"$TMPDIR_PROBE/env.out" 2>&1
EOF
chmod 700 "$TMPDIR_PROBE/env-job.sh"
cat >"$TMPDIR_PROBE/env.plist" <<EOF
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
	<key>Label</key><string>$env_label</string>
	<key>ProgramArguments</key>
	<array><string>/bin/sh</string><string>$TMPDIR_PROBE/env-job.sh</string></array>
	<key>RunAtLoad</key><true/>
	<key>WorkingDirectory</key><string>$TMPDIR_PROBE</string>
	<key>EnvironmentVariables</key>
	<dict>
		<key>GRAPHYS_PROBE_MARK</key><string>hello world</string>
		<key>GRAPHYS_PROBE_EMPTY</key><string></string>
	</dict>
</dict>
</plist>
EOF
provide_plist "$env_label" "$TMPDIR_PROBE/env.plist"
if wait_file "$TMPDIR_PROBE/env.out"; then
	say "job environment (selected names only, values redacted):"
	for name in PATH HOME SHELL TMPDIR USER LOGNAME XPC_SERVICE_NAME XPC_FLAGS \
		__CF_USER_TEXT_ENCODING GRAPHYS_PROBE_MARK GRAPHYS_PROBE_EMPTY; do
		line=$(grep -E "^${name}=" "$TMPDIR_PROBE/env.out" | head -n 1)
		if [ -n "$line" ]; then
			printf '  %s\n' "$(printf '%s' "$line" | redact)"
		else
			printf '  %s=<unset>\n' "$name"
		fi
	done
	for name in umask cwd uid gid; do
		line=$(grep -E "^${name}=" "$TMPDIR_PROBE/env.out" | head -n 1)
		printf '  %s\n' "${line:-$name=<missing>}"
	done
else
	say "job environment: no output within 20s"
fi
probe_lc "print $env_label after exit" print "$DOMAIN/$env_label"
probe_lc "bootout $env_label" bootout "$DOMAIN/$env_label"
wait_gone "$env_label" || say "bootout env job: still present after 15s"
if "$LC" print "$DOMAIN/$env_label" >/dev/null 2>&1; then
	say "bootout env job: FAILED to remove"
else
	say "bootout env job: removed"
fi

say ""
say "== throttle timing (KeepAlive true, ThrottleInterval 2) =="
thr_label="$PREFIX.throttle"
cat >"$TMPDIR_PROBE/thr-job.sh" <<EOF
#!/bin/sh
/bin/sh "$TMPDIR_PROBE/stamp.sh" "$TMPDIR_PROBE/throttle.log" start
exit 7
EOF
chmod 700 "$TMPDIR_PROBE/thr-job.sh"
cat >"$TMPDIR_PROBE/thr.plist" <<EOF
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
	<key>Label</key><string>$thr_label</string>
	<key>ProgramArguments</key>
	<array><string>/bin/sh</string><string>$TMPDIR_PROBE/thr-job.sh</string></array>
	<key>RunAtLoad</key><true/>
	<key>KeepAlive</key><true/>
	<key>ThrottleInterval</key><integer>2</integer>
</dict>
</plist>
EOF
provide_plist "$thr_label" "$TMPDIR_PROBE/thr.plist"
thr_start=$(now)
while [ $(($(now) - thr_start)) -le 8 ]; do
	sleep 0.1
done
probe_lc "print $thr_label" print "$DOMAIN/$thr_label"
probe_lc "bootout $thr_label" bootout "$DOMAIN/$thr_label"
wait_gone "$thr_label" || say "bootout throttle job: still present after 15s"
if [ -s "$TMPDIR_PROBE/throttle.log" ]; then
	n=0
	prev=
	while read -r tag t; do
		[ "$tag" = start ] || continue
		n=$((n + 1))
		if [ -n "$prev" ]; then
			printf 'start_interval_%d=%ds\n' "$((n - 1))" "$((t - prev))"
		fi
		prev=$t
	done <"$TMPDIR_PROBE/throttle.log"
	printf 'starts=%d\n' "$n"
else
	say "throttle log: no starts recorded"
fi

say ""
say "== ExitTimeOut timing (ignores SIGTERM, ExitTimeOut 2) =="
ext_label="$PREFIX.exittimeout"
cat >"$TMPDIR_PROBE/ext-job.sh" <<EOF
#!/bin/sh
echo \$\$ >"$TMPDIR_PROBE/ext.pid"
trap '/bin/sh "$TMPDIR_PROBE/stamp.sh" "$TMPDIR_PROBE/ext.log" term' TERM
while :; do
	sleep 0.1
done
EOF
chmod 700 "$TMPDIR_PROBE/ext-job.sh"
cat >"$TMPDIR_PROBE/ext.plist" <<EOF
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
	<key>Label</key><string>$ext_label</string>
	<key>ProgramArguments</key>
	<array><string>/bin/sh</string><string>$TMPDIR_PROBE/ext-job.sh</string></array>
	<key>RunAtLoad</key><true/>
	<key>ExitTimeOut</key><integer>2</integer>
</dict>
</plist>
EOF
provide_plist "$ext_label" "$TMPDIR_PROBE/ext.plist"
if wait_file "$TMPDIR_PROBE/ext.pid"; then
	ext_pid=$(head -n 1 "$TMPDIR_PROBE/ext.pid" | tr -dc '0-9')
	sleep 0.3
	term_at=$(now)
	probe_lc "kill SIGTERM $ext_label" kill SIGTERM "$DOMAIN/$ext_label"
	if wait_path_gone "$ext_pid"; then
		gone_at=$(now)
		delta=$((gone_at - term_at))
		say "term_to_gone=${delta}s"
	else
		say "job still present 15s after SIGTERM"
	fi
	if [ -s "$TMPDIR_PROBE/ext.log" ]; then
		cat "$TMPDIR_PROBE/ext.log"
	fi
else
	say "exit timeout job: pid file never appeared"
fi
probe_lc "bootout $ext_label" bootout "$DOMAIN/$ext_label"
wait_gone "$ext_label" || say "bootout exit timeout job: still present after 15s"

say ""
say "== launchctl control of a test job =="
ctl_label="$PREFIX.control"
cat >"$TMPDIR_PROBE/ctl-job.sh" <<EOF
#!/bin/sh
trap 'exit 0' TERM
while :; do
	sleep 0.2
done
EOF
chmod 700 "$TMPDIR_PROBE/ctl-job.sh"
cat >"$TMPDIR_PROBE/ctl.plist" <<EOF
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
	<key>Label</key><string>$ctl_label</string>
	<key>ProgramArguments</key>
	<array><string>/bin/sh</string><string>$TMPDIR_PROBE/ctl-job.sh</string></array>
	<key>RunAtLoad</key><true/>
</dict>
</plist>
EOF
provide_plist "$ctl_label" "$TMPDIR_PROBE/ctl.plist"
sleep 0.5
ctl_state=$("$LC" print "$DOMAIN/$ctl_label" 2>&1)
ct_rc=$?
say "print control job -> exit $ct_rc"
printf '%s\n' "$ctl_state" | grep -E '^[[:space:]]*(state|pid|runs|last exit code|active count|path) =' | head -n 12 | indent
probe_lc "list $ctl_label" list "$ctl_label"
probe_lc "blame $ctl_label" blame "$ctl_label"
probe_lc "kickstart -p $ctl_label" kickstart -p "$DOMAIN/$ctl_label"
probe_lc "stop $ctl_label" stop "$ctl_label"
sleep 0.3
probe_lc "start $ctl_label" start "$ctl_label"
probe_lc "bootout $ctl_label" bootout "$DOMAIN/$ctl_label"
wait_gone "$ctl_label" || say "bootout control job: still present after 15s"

say ""
say "== error cases on missing test labels =="
probe_lc "print missing" print "$DOMAIN/$PREFIX.missing"
probe_lc "bootout missing" bootout "$DOMAIN/$PREFIX.missing"
probe_lc "kickstart missing" kickstart "$DOMAIN/$PREFIX.missing"
probe_lc "kill missing" kill SIGTERM "$DOMAIN/$PREFIX.missing"
probe_lc "bootstrap missing file" bootstrap "$DOMAIN" "$TMPDIR_PROBE/does-not-exist.plist"
printf '<?xml version="1.0" encoding="UTF-8"?>\n<plist version="1.0"><dict><key>Label</key><string>%s</string></dict></plist>\n' \
	"$PREFIX.bad" >"$TMPDIR_PROBE/bad.plist"
probe_lc "bootstrap plist without Program" bootstrap "$DOMAIN" "$TMPDIR_PROBE/bad.plist"

say ""
say "== legacy load and unload =="
leg_label="$PREFIX.legacy"
cat >"$TMPDIR_PROBE/leg.plist" <<EOF
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
	<key>Label</key><string>$leg_label</string>
	<key>ProgramArguments</key>
	<array><string>/bin/sleep</string><string>30</string></array>
	<key>RunAtLoad</key><true/>
</dict>
</plist>
EOF
probe_lc "load legacy plist" load "$TMPDIR_PROBE/leg.plist"
sleep 0.4
probe_lc "unload legacy plist" unload "$TMPDIR_PROBE/leg.plist"
wait_gone "$leg_label" || say "unload legacy job: still present after 15s"

say ""
say "== domains and launchctl (R95 to R99) =="

# job_plist FILE LABEL COMMAND [XML]: a job that runs one shell command.
job_plist() {
	cat >"$1" <<EOF
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
	<key>Label</key><string>$2</string>
	<key>ProgramArguments</key>
	<array><string>/bin/sh</string><string>-c</string><string>$3</string></array>
	${4:-}
</dict>
</plist>
EOF
}

# The state words of a job, or that there is none.
job_state() {
	out=$("$LC" print "$DOMAIN/$1" 2>&1)
	rc=$?
	printf '  state of %s -> exit %d\n' "$1" "$rc"
	printf '%s\n' "$out" |
		grep -E '^[[:space:]]*(state|pid|runs|last exit code|last terminating signal|immediate reason|properties) =' |
		head -n 10 | indent
}

say "R95: the text of each error number"
i=0
while [ "$i" -le 200 ]; do
	out=$("$LC" error "$i" 2>&1)
	printf 'error %d -> exit %d %s\n' "$i" "$?" "$(printf '%s' "$out" | tr '\n' ' ')"
	i=$((i + 1))
done

say "R96: usage, texts and exit statuses"
for command in bootstrap bootout enable disable kickstart kill print print-disabled blame \
	setenv getenv load unload start stop remove submit error; do
	probe_lc "$command (no arguments)" "$command"
done
probe_lc "no-such-command" no-such-command
OTHER=$((UID_NUM + 100000))
for target in "" x system/ user gui "user/" "user/x" "user/-1" "user/$OTHER" "gui/$OTHER" \
	"pid/1" "pid/$$" "login/1" "$DOMAIN/$PREFIX.missing/x" "$DOMAIN/$PREFIX.missing"; do
	probe_lc "print '$target'" print "$target"
done
probe_lc "print system/$PREFIX.missing" print "system/$PREFIX.missing"
# The next four ask for what an ordinary user may not do, and launchctl refuses.
# The domain of $OTHER is not ours, ctl.plist holds a label of ours, and kickstart
# without -k leaves a job that runs, as logd always does, alone.
probe_lc "bootout user/$OTHER" bootout "user/$OTHER"
probe_lc "bootstrap system, not as root" bootstrap system "$TMPDIR_PROBE/ctl.plist"
probe_lc "kickstart of a system job, not as root" kickstart system/com.apple.logd
probe_lc "disable in system, not as root" disable "system/$PREFIX.missing"
probe_lc "stop missing" stop "$PREFIX.missing"
probe_lc "start missing" start "$PREFIX.missing"
probe_lc "remove missing" remove "$PREFIX.missing"
probe_lc "blame missing" blame "$DOMAIN/$PREFIX.missing"
probe_lc "getenv of a variable that is not set" getenv GRAPHYX_PROBE_NOT_SET
probe_lc "unsetenv of a variable that is not set" unsetenv GRAPHYX_PROBE_NOT_SET
# Cleanup unsets it again, whatever happens here.
probe_lc "setenv" setenv "$VARIABLE" "a b"
probe_lc "getenv" getenv "$VARIABLE"
probe_lc "unsetenv" unsetenv "$VARIABLE"
probe_lc "limit maxfiles" limit maxfiles
probe_lc "limit nosuch" limit nosuch
say "the frame of print <domain> (names only of the first level, no values):"
"$LC" print "$DOMAIN" 2>/dev/null | grep -E '^	[a-z][a-z ]* = ' | cut -d = -f 1 | sort -u | indent
say "the frame of print <service>:"
idle="$PREFIX.idle"
job_plist "$TMPDIR_PROBE/idle.plist" "$idle" "exec sleep 60"
provide_plist "$idle" "$TMPDIR_PROBE/idle.plist"
"$LC" print "$DOMAIN/$idle" 2>&1 | redact | head -n 80 | indent
say "the head of list and of print-disabled (labels left out):"
"$LC" list 2>/dev/null | head -n 1 | indent
"$LC" print-disabled "$DOMAIN" 2>/dev/null | grep -oE '^[^"]*"|"[^"]*$' |
	sort | uniq -c | indent

say "R97: session types"
for kind in $TYPE_KINDS; do
	case $kind in
	none) xml="" ;;
	empty) xml="<key>LimitLoadToSessionType</key><array/>" ;;
	number) xml="<key>LimitLoadToSessionType</key><integer>1</integer>" ;;
	*) xml="<key>LimitLoadToSessionType</key><string>$kind</string>" ;;
	esac
	for domain in "gui/$UID_NUM" "user/$UID_NUM"; do
		label="$PREFIX.type.$kind.${domain%%/*}"
		job_plist "$TMPDIR_PROBE/type.plist" "$label" "exit 0" "$xml"
		probe_lc "bootstrap ${domain%%/*}, LimitLoadToSessionType $kind" \
			bootstrap "$domain" "$TMPDIR_PROBE/type.plist"
		"$LC" bootout "$domain/$label" >/dev/null 2>&1 || true
	done
done
for domain in "gui/$UID_NUM" "user/$UID_NUM"; do
	say "type of ${domain%%/*}:"
	"$LC" print "$domain" 2>/dev/null | grep -E '^	(type|session|creator|state) = ' | redact | indent
done
for mode in $MODES; do
	label="$PREFIX.mode.$mode"
	job_plist "$TMPDIR_PROBE/mode.plist" "$label" "exit 0"
	chmod "$mode" "$TMPDIR_PROBE/mode.plist"
	probe_lc "bootstrap a property list of mode $mode" bootstrap "$DOMAIN" "$TMPDIR_PROBE/mode.plist"
done
label="$PREFIX.link"
job_plist "$TMPDIR_PROBE/link-target.plist" "$label" "exit 0"
ln -s link-target.plist "$TMPDIR_PROBE/link.plist"
probe_lc "bootstrap a link to a property list" bootstrap "$DOMAIN" "$TMPDIR_PROBE/link.plist"

say "R98: enabled and disabled"
# R98 changes the enabled state of our own label and of nothing else. Cleanup
# enables it again and says so.
job_plist "$TMPDIR_PROBE/disabled.plist" "$DISABLED_LABEL" "exec sleep 60" \
	"<key>RunAtLoad</key><true/>"
provide_plist "$DISABLED_LABEL" "$TMPDIR_PROBE/disabled.plist"
sleep 0.5
DISABLE_TRIED=yes
probe_lc "disable of a job that runs" disable "$DOMAIN/$DISABLED_LABEL"
job_state "$DISABLED_LABEL"
"$LC" print-disabled "$DOMAIN" 2>/dev/null | grep -F "$DISABLED_LABEL" | indent
probe_lc "kickstart of a disabled job that runs" kickstart "$DOMAIN/$DISABLED_LABEL"
probe_lc "bootout" bootout "$DOMAIN/$DISABLED_LABEL"
wait_gone "$DISABLED_LABEL" || say "still present after 15s"
probe_lc "bootstrap while it is disabled" bootstrap "$DOMAIN" "$TMPDIR_PROBE/disabled.plist"
probe_lc "load while it is disabled" load "$TMPDIR_PROBE/disabled.plist"
job_state "$DISABLED_LABEL"
probe_lc "load -F while it is disabled" load -F "$TMPDIR_PROBE/disabled.plist"
sleep 0.5
job_state "$DISABLED_LABEL"
"$LC" bootout "$DOMAIN/$DISABLED_LABEL" >/dev/null 2>&1 || true
wait_gone "$DISABLED_LABEL" || say "still present after 15s"
probe_lc "enable" enable "$DOMAIN/$DISABLED_LABEL"
"$LC" print-disabled "$DOMAIN" 2>/dev/null | grep -F "$DISABLED_LABEL" | indent
provide_plist "$DISABLED_LABEL" "$TMPDIR_PROBE/disabled.plist"
sleep 0.5
job_state "$DISABLED_LABEL"
"$LC" bootout "$DOMAIN/$DISABLED_LABEL" >/dev/null 2>&1 || true
say "the files that keep it (mode, owner, size):"
for file in /private/var/db/com.apple.xpc.launchd \
	/private/var/db/com.apple.xpc.launchd/disabled.plist \
	"/private/var/db/com.apple.xpc.launchd/disabled.$UID_NUM.plist"; do
	line=$(stat -f '%Sp %Su:%Sg %z %N' "$file" 2>&1)
	printf '%s\n' "${line//"$UID_NUM"/<uid>}" | redact | indent
done

say "R99: kickstart and bootout"
kick="$PREFIX.kick"
job_plist "$TMPDIR_PROBE/kick.plist" "$kick" \
	"trap 'echo term &gt;&gt;$TMPDIR_PROBE/kick.log; sleep 2; exit 0' TERM; while :; do sleep 0.1; done" \
	"<key>ThrottleInterval</key><integer>5</integer>"
provide_plist "$kick" "$TMPDIR_PROBE/kick.plist"
probe_lc "kickstart of an idle job" kickstart "$DOMAIN/$kick"
probe_lc "kickstart -p of a job that runs" kickstart -p "$DOMAIN/$kick"
begin=$(now)
probe_lc "kickstart -kp of a job that ends 2 s after SIGTERM" kickstart -kp "$DOMAIN/$kick"
say "  it took $(($(now) - begin)) s; SIGTERM was seen $(grep -c term "$TMPDIR_PROBE/kick.log" 2>/dev/null) times"
probe_lc "blame" blame "$DOMAIN/$kick"
probe_lc "kill SIGKILL" kill SIGKILL "$DOMAIN/$kick"
begin=$(now)
probe_lc "kickstart -p right after it was killed" kickstart -p "$DOMAIN/$kick"
say "  it took $(($(now) - begin)) s"
job_state "$kick"
sleep 1
begin=$(now)
probe_lc "bootout of a job that ends 2 s after SIGTERM" bootout "$DOMAIN/$kick"
say "  it took $(($(now) - begin)) s"
job_state "$kick"
wait_gone "$kick" || say "still present after 15s"

# build OUTPUT SOURCE [FLAG]...: the Mac's own compiler, its messages on failure.
build() {
	_out=$1
	_src=$2
	shift 2
	# Without the developer tools xcrun would open a window that offers to
	# install them. xcode-select only looks.
	if ! /usr/bin/xcode-select -p >/dev/null 2>&1; then
		say "build-skipped: ${_out##*/}: xcode-select -p finds no developer tools"
		return 1
	fi
	if xcrun clang -std=gnu11 -fblocks -O1 -Wno-deprecated-declarations "$@" \
		-o "$_out" "$_src" >"$TMPDIR_PROBE/build.log" 2>&1; then
		return 0
	fi
	say "build-failed: ${_out##*/}"
	redact <"$TMPDIR_PROBE/build.log" | head -n 12 | indent
	return 1
}

say ""
say "== starting on demand (R100 to R104) =="

# counted FILE: how often a job wrote a line.
counted() {
	if [ -f "$1" ]; then
		grep -c . "$1"
	else
		echo 0
	fi
}

# demand_job NAME COMMAND XML: loads a job; $demand is its label and $log what it writes.
demand_job() {
	demand="$PREFIX.$1"
	log="$TMPDIR_PROBE/$1.log"
	job_plist "$TMPDIR_PROBE/$1.plist" "$demand" "$2" "$3"
	provide_plist "$demand" "$TMPDIR_PROBE/$1.plist"
}

STAMP='date +%s'
SHORT='<key>ThrottleInterval</key><integer>1</integer>'

say "R100: a time that comes while the job runs (these two are read at the end)"
demand_job calendar "$STAMP &gt;&gt;$TMPDIR_PROBE/calendar.log; sleep 70; $STAMP &gt;&gt;$TMPDIR_PROBE/calendar.end" \
	"$SHORT<key>RunAtLoad</key><true/><key>StartCalendarInterval</key><dict/>"
calendar=$demand
demand_job interval "$STAMP &gt;&gt;$TMPDIR_PROBE/interval.log; sleep 28; $STAMP &gt;&gt;$TMPDIR_PROBE/interval.end" \
	"$SHORT<key>RunAtLoad</key><true/><key>StartInterval</key><integer>20</integer>"
interval=$demand
demand_begin=$(now)

say "R103: conditions of KeepAlive; runs in the first 5 s, and in 5 s after a kickstart"
i=0
for conditions in \
	"<key>SuccessfulExit</key><true/>" \
	"<key>SuccessfulExit</key><false/>" \
	"<key>Crashed</key><true/>" \
	"<key>Crashed</key><false/>" \
	"<key>AfterInitialDemand</key><true/><key>SuccessfulExit</key><true/>" \
	"<key>PathState</key><dict><key>/bin</key><true/></dict>" \
	"<key>AfterInitialDemand</key><true/><key>PathState</key><dict><key>/bin</key><true/></dict>" \
	"<key>OtherJobEnabled</key><dict><key>$calendar</key><true/></dict>" \
	"<key>OtherJobEnabled</key><dict><key>$PREFIX.missing</key><false/></dict>"; do
	for load in "" "<key>RunAtLoad</key><true/>"; do
		# No signal here makes a crash report, so those of a crash are not tried.
		for end in "exit 0" "exit 3" "kill -TERM \$\$" "kill -KILL \$\$"; do
			case "$conditions$end" in
			*Crashed*) ;;
			*SuccessfulExit*exit*) ;;
			*Path*"exit 0" | *Other*"exit 0") ;;
			*) continue ;;
			esac
			if [ "$i" -ge "$KEEP_MAX" ]; then
				say "  more than $KEEP_MAX cases; the table of labels ends there, so this one is not loaded"
				continue
			fi
			i=$((i + 1))
			demand_job "keep$i" "echo run &gt;&gt;$TMPDIR_PROBE/keep$i.log; $end" \
				"$SHORT$load<key>KeepAlive</key><dict>$conditions</dict>"
			printf '%s|%s|%s|%s\n' "keep$i" "$conditions" "${load:+RunAtLoad}" "$end" \
				>>"$TMPDIR_PROBE/keep.list"
		done
	done
done
sleep 5
while IFS='|' read -r name conditions load end; do
	counted "$TMPDIR_PROBE/$name.log" >"$TMPDIR_PROBE/$name.first"
	"$LC" kickstart "$DOMAIN/$PREFIX.$name" >/dev/null 2>&1 </dev/null || true
done <"$TMPDIR_PROBE/keep.list"
sleep 5
while IFS='|' read -r name conditions load end; do
	first=$(cat "$TMPDIR_PROBE/$name.first")
	say "  $conditions ${load:-no RunAtLoad}, $end -> $first, then $(($(counted "$TMPDIR_PROBE/$name.log") - first))" |
		redact
	"$LC" bootout "$DOMAIN/$PREFIX.$name" >/dev/null 2>&1 </dev/null || true
done <"$TMPDIR_PROBE/keep.list"

say "R104: paths; the number of runs after each step (3 s each)"
watched="$TMPDIR_PROBE/watched"
demand_job paths "echo run &gt;&gt;$TMPDIR_PROBE/paths.log" \
	"$SHORT<key>WatchPaths</key><array><string>$watched</string></array>"
path_step() {
	sleep 3
	say "  $1 -> $(counted "$TMPDIR_PROBE/paths.log")"
}
path_step "a path that does not exist"
echo 1 >"$watched"
path_step "it is made"
echo 2 >>"$watched"
path_step "it is written"
chmod 600 "$watched"
path_step "its mode changes"
touch "$watched"
path_step "it is touched"
cat "$watched" >/dev/null
path_step "it is read"
echo 3 >"$watched.new"
path_step "another file is made next to it"
mv "$watched.new" "$watched"
path_step "that is renamed over it"
echo 4 >>"$watched"
path_step "the new one is written"
mv "$watched" "$watched.gone"
path_step "it is renamed away"
echo 5 >>"$watched.gone"
path_step "the one renamed away is written"
mkdir "$watched"
path_step "a directory is made at the path"
echo 1 >"$watched/file"
path_step "a file is made in it"
echo 2 >>"$watched/file"
path_step "that file is written"
mv "$watched" "$watched.dir"
ln -s watched.dir "$watched"
path_step "the directory is replaced by a link to it"
echo 1 >"$watched.dir/other"
path_step "a file is made in the directory behind the link"
"$LC" bootout "$DOMAIN/$demand" >/dev/null 2>&1 || true

mkdir "$TMPDIR_PROBE/queue"
demand_job queue "echo run &gt;&gt;$TMPDIR_PROBE/queue.log" \
	"$SHORT<key>QueueDirectories</key><array><string>$TMPDIR_PROBE/queue</string></array>"
sleep 3
say "  an empty queue -> $(counted "$log")"
mkdir "$TMPDIR_PROBE/queue/directory"
sleep 5
say "  it holds a directory for 5 s -> $(counted "$log")"
rmdir "$TMPDIR_PROBE/queue/directory"
sleep 2
before=$(counted "$log")
echo 1 >"$TMPDIR_PROBE/queue/.hidden"
sleep 5
say "  it holds a hidden file for 5 s -> $(($(counted "$log") - before)) more"
"$LC" bootout "$DOMAIN/$demand" >/dev/null 2>&1 || true

say "R101 and R102: sockets"
SOCKET_HELPER="$TMPDIR_PROBE/socket_probe"
cat >"$TMPDIR_PROBE/socket_probe.c" <<'EOF'
#include <launch.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

static void activate(const char *name)
{
	int *fds = NULL;
	size_t count = 0;
	int error = launch_activate_socket(name, &fds, &count);

	printf("activate %s -> %d, %zu\n", name, error, error == 0 ? count : 0);
	for (size_t i = 0; error == 0 && i < count; i++) {
		struct sockaddr_storage address;
		socklen_t length = sizeof(address), bytes = sizeof(int);
		int type = -1, listens = -1, only = -1;

		memset(&address, 0, sizeof(address));
		getsockname(fds[i], (struct sockaddr *)&address, &length);
		getsockopt(fds[i], SOL_SOCKET, SO_TYPE, &type, &bytes);
		bytes = sizeof(int);
		getsockopt(fds[i], SOL_SOCKET, SO_ACCEPTCONN, &listens, &bytes);
		bytes = sizeof(int);
		if (address.ss_family == AF_INET6) {
			getsockopt(fds[i], IPPROTO_IPV6, IPV6_V6ONLY, &only, &bytes);
		}
		printf("  family %d type %d listens %d v6only %d\n", address.ss_family, type,
		    listens != 0, only);
	}
	free(fds);
}

int main(int argc, char **argv)
{
	if (argc > 2 && strcmp(argv[1], "connect") == 0) {
		struct sockaddr_un address = {.sun_family = AF_UNIX};
		int fd = socket(AF_UNIX, SOCK_STREAM, 0);

		snprintf(address.sun_path, sizeof(address.sun_path), "%s", argv[2]);
		printf("connect -> %d\n",
		    connect(fd, (struct sockaddr *)&address, sizeof(address)));
		return 0;
	}
	for (int i = 1; i < argc; i++) {
		activate(argv[i]);
	}
	return 0;
}
EOF
if build "$SOCKET_HELPER" "$TMPDIR_PROBE/socket_probe.c"; then
	sock="$TMPDIR_PROBE/s"
	echo "not a socket" >"$sock.file"
	"$SOCKET_HELPER" Any 2>&1 | indent
	demand_job sockets \
		"$SOCKET_HELPER Path Path Mode File Lost Names Missing &gt;&gt;$TMPDIR_PROBE/sockets.log" \
		"$SHORT<key>Sockets</key><dict>
<key>Path</key><dict><key>SockPathName</key><string>$sock.path</string></dict>
<key>Mode</key><dict><key>SockPathName</key><string>$sock.mode</string><key>SockPathMode</key><integer>384</integer></dict>
<key>File</key><dict><key>SockPathName</key><string>$sock.file</string></dict>
<key>Lost</key><dict><key>SockPathName</key><string>$TMPDIR_PROBE/none/s</string></dict>
<key>Names</key><dict><key>SockNodeName</key><string>localhost</string><key>SockServiceName</key><string>0</string></dict>
</dict>"
	sleep 1
	for file in path mode file; do
		stat -f "%Sp %N" "$sock.$file" 2>&1 | redact | indent
	done
	say "  runs before a connection -> $(counted "$log")"
	"$SOCKET_HELPER" connect "$sock.path" 2>&1 | indent
	sleep 5
	say "  what the job got; nobody accepts the connection, so more than one run shows a repeat"
	[ ! -f "$log" ] || redact <"$log" | head -n 40 | indent
	say "  lines after 5 s -> $(counted "$log")"
	"$LC" bootout "$DOMAIN/$demand" >/dev/null 2>&1 || true
	wait_gone "$demand" || say "still present after 15s"
	for file in path mode file; do
		stat -f "after unload: %Sp %N" "$sock.$file" 2>&1 | redact | indent
	done
fi

left=$((165 - ($(now) - demand_begin)))
[ "$left" -le 0 ] || nap "$left"
for name in calendar interval; do
	say "R100: $name, seconds after the load: starts, then ends"
	for file in log end; do
		[ -f "$TMPDIR_PROBE/$name.$file" ] || continue
		while read -r stamp; do
			printf ' %d' $((stamp - demand_begin))
		done <"$TMPDIR_PROBE/$name.$file"
		echo
	done
done
"$LC" bootout "$DOMAIN/$calendar" >/dev/null 2>&1 || true
"$LC" bootout "$DOMAIN/$interval" >/dev/null 2>&1 || true

say ""
say "== event streams (R108 to R111) =="

# event_lines: the lines of launchctl print that name events, and the whole of a
# section whose first line names them.
event_lines() {
	_depth=0
	_line=
	while IFS= read -r _line || [ -n "$_line" ]; do
		_bare=${_line%"${_line##*[![:space:]]}"}
		if [ "$_depth" -gt 0 ]; then
			printf '%s\n' "$_line"
			case $_bare in
			*"{") _depth=$((_depth + 1)) ;;
			*"}") _depth=$((_depth - 1)) ;;
			esac
			continue
		fi
		case $_bare in
		*[Ee][Vv][Ee][Nn][Tt]*"{")
			_depth=1
			printf '%s\n' "$_line"
			;;
		*[Ee][Vv][Ee][Nn][Tt]*) printf '%s\n' "$_line" ;;
		esac
	done
}

# job_events LABEL: what print says of the events of a job.
job_events() {
	out=$("$LC" print "$DOMAIN/$1" 2>&1 | redact | event_lines | head -n 60)
	if [ -n "$out" ]; then
		say "  lines of print that name events:"
		printf '%s\n' "$out" | indent
	else
		say "  print of $1 has no line that names an event"
	fi
}

# event_job_end LABEL
event_job_end() {
	"$LC" bootout "$DOMAIN/$1" >/dev/null 2>&1 || true
	wait_gone "$1" || say "  still present after 15s"
}

say "R108: an agent with PublishesEvents"
demand_job stream "exit 0" "<key>PublishesEvents</key><string>$PREFIX.stream</string>"
job_state "$demand"
job_events "$demand"
event_job_end "$demand"

say "R109: an event of notifyd that the job does not consume"
NOTE="$PREFIX.note"
if [ -x /usr/bin/notifyutil ]; then
	demand_job note "$STAMP &gt;&gt;$TMPDIR_PROBE/note.log" \
		"<key>LaunchEvents</key><dict><key>com.apple.notifyd.matching</key><dict><key>probe</key><dict><key>Notification</key><string>$NOTE</string></dict></dict></dict>"
	sleep 2
	say "  before the post: starts=$(counted "$log")"
	job_state "$demand"
	job_events "$demand"
	posted=$(now)
	out=$(/usr/bin/notifyutil -p "$NOTE" 2>&1)
	rc=$?
	say "  notifyutil -p $NOTE -> exit $rc $out"
	nap 30
	waited=$(($(now) - posted))
	n=0
	prev=$posted
	gaps=""
	if [ -f "$log" ]; then
		while read -r stamp; do
			case $stamp in
			'' | *[!0-9]*) continue ;;
			esac
			n=$((n + 1))
			gaps="$gaps $((stamp - prev))"
			prev=$stamp
		done <"$log"
	fi
	say "  starts=$n in the $waited s after the post (with those before it, if any)"
	say "  seconds from the post to the first start, then from each start to the next:${gaps:- none}"
	say "  after these $waited s:"
	job_state "$demand"
	job_events "$demand"
	event_job_end "$demand"
else
	say "  not probed: /usr/bin/notifyutil is not there"
fi

say "R110: LaunchEvents for a stream that nobody publishes"
demand_job nostream "$STAMP &gt;&gt;$TMPDIR_PROBE/nostream.log" \
	"<key>LaunchEvents</key><dict><key>$PREFIX.nostream</key><dict><key>probe</key><dict><key>Key</key><string>value</string></dict></dict></dict>"
sleep 2
say "  starts=$(counted "$log")"
job_state "$demand"
job_events "$demand"
event_job_end "$demand"

say "R111: not probed by this script: it needs a compiled helper, see Tests/probes/REQUESTS.md"

say ""
say "== waitid and a stopped child (R112) =="
# No job and no launchctl here: a program of this directory and two children of its own.
WAIT_HELPER="$TMPDIR_PROBE/wait_probe"
cat >"$TMPDIR_PROBE/wait_probe.c" <<'EOF'
#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/sysctl.h>
#include <sys/wait.h>
#include <unistd.h>

/* The state of a process as ps shows it: 4 is stopped, 5 has ended and is not reaped. */
static int state_of(pid_t pid)
{
    int mib[4] = {CTL_KERN, KERN_PROC, KERN_PROC_PID, (int)pid};
    struct kinfo_proc info;
    size_t length = sizeof(info);

    if (sysctl(mib, 4, &info, &length, NULL, 0) != 0 || length < sizeof(info)) {
        return -1;
    }
    return info.kp_proc.p_stat;
}

static int wait_state(pid_t pid, int want)
{
    for (int i = 0; i < 500; i++) {
        if (state_of(pid) == want) {
            return 1;
        }
        usleep(10000);
    }
    return 0;
}

static pid_t child(int stops)
{
    pid_t pid = fork();

    if (pid == 0) {
        if (stops) {
            raise(SIGSTOP);
        }
        _exit(7);
    }
    return pid;
}

static void ask(const char *what, idtype_t type, pid_t id, pid_t stopped, pid_t ended)
{
    siginfo_t info;
    int result;

    memset(&info, 0, sizeof(info));
    errno = 0;
    result = waitid(type, (id_t)id, &info, WEXITED | WNOHANG | WNOWAIT);
    printf("  %s -> %d errno=%d child=%s si_code=%d si_status=%d\n", what, result,
           result == 0 ? 0 : errno,
           info.si_pid == 0 ? "none" : info.si_pid == stopped ? "stopped"
                                   : info.si_pid == ended     ? "ended"
                                                              : "other",
           info.si_code, info.si_status);
}

static void round_of(int stopped_first)
{
    pid_t stopped;
    pid_t ended;
    int status;

    if (stopped_first) {
        stopped = child(1);
        ended = child(0);
    }
    else {
        ended = child(0);
        stopped = child(1);
    }
    if (stopped <= 0 || ended <= 0 || !wait_state(stopped, 4) || !wait_state(ended, 5)) {
        printf("  the children did not get there\n");
    }
    else {
        printf(" the stopped child was made %s the ended one\n", stopped_first ? "before" : "after");
        ask("waitid(P_ALL) 1", P_ALL, 0, stopped, ended);
        ask("waitid(P_ALL) 2", P_ALL, 0, stopped, ended);
        ask("waitid(P_PID, stopped)", P_PID, stopped, stopped, ended);
        ask("waitid(P_PID, ended)", P_PID, ended, stopped, ended);
        printf("  waitpid(ended, WNOHANG) -> %s\n",
               waitpid(ended, &status, WNOHANG) == ended ? "reaped" : "not reaped");
        ended = 0;
        ask("waitid(P_ALL) with only the stopped one", P_ALL, 0, stopped, ended);
    }
    if (stopped > 0) {
        kill(stopped, SIGKILL);
        waitpid(stopped, &status, 0);
    }
    if (ended > 0) {
        waitpid(ended, &status, 0);
    }
}

int main(void)
{
    printf(" codes: CLD_EXITED=%d CLD_KILLED=%d CLD_DUMPED=%d CLD_STOPPED=%d CLD_CONTINUED=%d\n",
           CLD_EXITED, CLD_KILLED, CLD_DUMPED, CLD_STOPPED, CLD_CONTINUED);
    round_of(1);
    round_of(0);
    return 0;
}
EOF
if build "$WAIT_HELPER" "$TMPDIR_PROBE/wait_probe.c"; then
	say "R112: waitid(WEXITED | WNOHANG | WNOWAIT) of a process with a stopped and an ended child"
	"$WAIT_HELPER" 2>&1 </dev/null | redact | head -n 40
fi

say ""
say "== bootstrap services (R17) =="
say "codes: 0 success, 1100 not privileged, 1101 unknown, 1102 active, 1103 bad count"
BOOT_HELPER="$TMPDIR_PROBE/bootstrap_probe"
cat >"$TMPDIR_PROBE/bootstrap_probe.c" <<'EOF'
#include <dlfcn.h>
#include <mach/mach.h>
#include <mach/notify.h>
#include <servers/bootstrap.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* From Apple's published bootstrap_priv.h, which the SDK does not have. */
#define PER_PID_SERVICE (1 << 0)
typedef kern_return_t look_up2_t(mach_port_t, const char *, mach_port_t *, pid_t, uint64_t);

static void show(const char *what, kern_return_t kr)
{
	printf("%s -> %d\n", what, (int)kr);
	fflush(stdout);
}

/* Waits until the service's receive right is gone, for ten seconds. */
static void watch_port(mach_port_t port)
{
	struct {
		mach_dead_name_notification_t note;
		mach_msg_max_trailer_t trailer;
	} message;
	mach_port_t notify = MACH_PORT_NULL, previous = MACH_PORT_NULL;
	kern_return_t kr;

	mach_port_allocate(mach_task_self(), MACH_PORT_RIGHT_RECEIVE, &notify);
	kr = mach_port_request_notification(mach_task_self(), port, MACH_NOTIFY_DEAD_NAME, 1,
	    notify, MACH_MSG_TYPE_MAKE_SEND_ONCE, &previous);
	show("watching", kr);
	kr = mach_msg(&message.note.not_header, MACH_RCV_MSG | MACH_RCV_TIMEOUT, 0,
	    sizeof(message), notify, 10000, MACH_PORT_NULL);
	printf("old send right -> %s\n", kr == KERN_SUCCESS ? "dead" : "alive after 10 s");
}

int main(int argc, char **argv)
{
	const char *mode = argc > 1 ? argv[1] : "";
	const char *name = argc > 2 ? argv[2] : "";
	int number = argc > 3 ? atoi(argv[3]) : 0;
	mach_port_t port = MACH_PORT_NULL;
	kern_return_t kr;

	if (strcmp(mode, "lookup") == 0 || strcmp(mode, "watch") == 0) {
		kr = bootstrap_look_up(bootstrap_port, name, &port);
		show(mode, kr);
		if (kr == KERN_SUCCESS && strcmp(mode, "watch") == 0) {
			watch_port(port);
		}
	} else if (strcmp(mode, "checkin") == 0) {
		/* The number: seconds to wait before; then it keeps the port. */
		sleep((unsigned)number);
		kr = bootstrap_check_in(bootstrap_port, name, &port);
		show(mode, kr);
		if (kr == KERN_SUCCESS) {
			sleep(60);
		}
	} else if (strcmp(mode, "register") == 0) {
		name_t field;

		snprintf(field, sizeof(field), "%s", name);
		mach_port_allocate(mach_task_self(), MACH_PORT_RIGHT_RECEIVE, &port);
		mach_port_insert_right(mach_task_self(), port, port, MACH_MSG_TYPE_MAKE_SEND);
		show(mode, bootstrap_register(bootstrap_port, field, port));
	} else if (strcmp(mode, "parent") == 0) {
		kr = bootstrap_parent(bootstrap_port, &port);
		show(mode, kr);
		/* A task has one name for all its send rights to one port. */
		printf("parent is the bootstrap port itself -> %s\n",
		    port == bootstrap_port ? "yes" : "no");
	} else if (strcmp(mode, "lookup-pid") == 0) {
		look_up2_t *look_up2 = (look_up2_t *)dlsym(RTLD_DEFAULT, "bootstrap_look_up2");

		if (look_up2 == NULL) {
			printf("no bootstrap_look_up2\n");
			return 1;
		}
		show("lookup-pid with the flag",
		    look_up2(bootstrap_port, name, &port, number != 0 ? number : getpid(),
		    PER_PID_SERVICE));
		show("lookup-pid without the flag",
		    look_up2(bootstrap_port, name, &port, number != 0 ? number : getpid(), 0));
	} else {
		return 2;
	}
	return 0;
}
EOF

# run_tool DESCRIPTION PROGRAM ARGUMENT...
run_tool() {
	desc="$1"
	shift
	out=$("$@" 2>&1)
	rc=$?
	printf '%s -> exit %d\n' "$desc" "$rc"
	if [ -n "$out" ]; then
		printf '%s\n' "$out" | redact | head -n 40 | indent
	fi
}

job_pid() {
	"$LC" print "$DOMAIN/$1" 2>/dev/null |
		grep -m 1 -E '^[[:space:]]*pid = [0-9]+$' | grep -oE '[0-9]+'
}

# service_job LABEL KEY COMMAND...: a job that owns the Mach service LABEL with one key.
service_job() {
	_label=$1
	_key=$2
	shift 2
	{
		cat <<EOF
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
	<key>Label</key><string>$_label</string>
	<key>MachServices</key>
	<dict>
		<key>$_label</key><dict>$_key</dict>
	</dict>
	<key>RunAtLoad</key><true/>
	<key>StandardOutPath</key><string>$TMPDIR_PROBE/$_label.out</string>
	<key>StandardErrorPath</key><string>$TMPDIR_PROBE/$_label.out</string>
	<key>ProgramArguments</key>
	<array>
EOF
		for _word in "$@"; do
			printf '\t\t<string>%s</string>\n' "$_word"
		done
		printf '\t</array>\n</dict>\n</plist>\n'
	} >"$TMPDIR_PROBE/$_label.plist"
	provide_plist "$_label" "$TMPDIR_PROBE/$_label.plist"
}

end_job() {
	probe_lc "bootout $1" bootout "$DOMAIN/$1"
	wait_gone "$1" || say "bootout $1: still present after 15s"
}

if build "$BOOT_HELPER" "$TMPDIR_PROBE/bootstrap_probe.c"; then
	run_tool "parent" "$BOOT_HELPER" parent
	run_tool "lookup-pid of a system name, own pid" "$BOOT_HELPER" lookup-pid com.apple.system.logger
	run_tool "lookup-pid of a system name, pid of the shell" "$BOOT_HELPER" lookup-pid \
		com.apple.system.logger "$$"
	run_tool "register as an ordinary user" "$BOOT_HELPER" register "$PREFIX.reg.$$"
	run_tool "check-in of a system name" "$BOOT_HELPER" checkin com.apple.system.logger
	run_tool "lookup of a missing name" "$BOOT_HELPER" lookup "$PREFIX.missing.$$"

	# Whether a name with HideUntilCheckIn hides again when its job has ended.
	hide="$PREFIX.hide"
	if service_job "$hide" "<key>HideUntilCheckIn</key><true/>" "$BOOT_HELPER" checkin "$hide" 3; then
		run_tool "HideUntilCheckIn: lookup before the check-in" "$BOOT_HELPER" lookup "$hide"
		wait_file "$TMPDIR_PROBE/$hide.out" || say "HideUntilCheckIn: no check-in within 20s"
		run_tool "HideUntilCheckIn: lookup after the check-in" "$BOOT_HELPER" lookup "$hide"
		pid=$(job_pid "$hide")
		probe_lc "kill SIGKILL $hide" kill SIGKILL "$DOMAIN/$hide"
		if [ -n "$pid" ] && wait_path_gone "$pid"; then
			sleep 0.5
			run_tool "HideUntilCheckIn: lookup after the job ended" "$BOOT_HELPER" lookup "$hide"
		else
			say "HideUntilCheckIn: the job did not end"
		fi
		end_job "$hide"
	fi

	# What a client's old send right becomes when the job ends, with and without
	# ResetAtClose.
	for key in "<key>ResetAtClose</key><true/>" "<key>ResetAtClose</key><false/>"; do
		case $key in
		*true*) reset="$PREFIX.reset" ;;
		*) reset="$PREFIX.keep" ;;
		esac
		if service_job "$reset" "$key" "$BOOT_HELPER" checkin "$reset" 0; then
			wait_file "$TMPDIR_PROBE/$reset.out" || say "ResetAtClose: no check-in within 20s"
			"$BOOT_HELPER" watch "$reset" >"$TMPDIR_PROBE/$reset.watch" 2>&1 &
			watcher=$!
			PIDS="$PIDS $watcher"
			wait_file "$TMPDIR_PROBE/$reset.watch" || say "ResetAtClose: the client says nothing"
			sleep 0.5
			probe_lc "kill SIGKILL $reset" kill SIGKILL "$DOMAIN/$reset"
			wait "$watcher"
			PIDS=""
			printf 'ResetAtClose %s: client\n' "${reset#"$PREFIX".}"
			redact <"$TMPDIR_PROBE/$reset.watch" | indent
			run_tool "ResetAtClose ${reset#"$PREFIX".}: lookup after the job ended" \
				"$BOOT_HELPER" lookup "$reset"
			end_job "$reset"
		fi
	done

	# A child of the job, not the job itself, checks the job's name in. The command
	# after it keeps the shell from replacing itself with the helper.
	child="$PREFIX.child"
	if service_job "$child" "" /bin/sh -c "'$BOOT_HELPER' lookup '$child'; '$BOOT_HELPER' checkin '$child' 0; echo ended"; then
		if wait_file "$TMPDIR_PROBE/$child.out"; then
			sleep 1
			say "check-in by a child of the job:"
			redact <"$TMPDIR_PROBE/$child.out" | head -n 12 | indent
		else
			say "check-in by a child of the job: no output within 20s"
		fi
		end_job "$child"
	fi
fi

say ""
say "== XPC services of an application (R26) =="
XPC_APP="$TMPDIR_PROBE/Probe.app"
XPC_CLIENT="$XPC_APP/Contents/MacOS/client"
XPC_TOOL="$TMPDIR_PROBE/xpc_tool"
XPC_GOOD="$PREFIX.svc"
XPC_JOIN="$PREFIX.join"
XPC_ODD="$PREFIX.oddkey"
XPC_DIRECTORY="$PREFIX.wrongdir"
XPC_IDENTIFIER="$PREFIX.wrongid"
cat >"$TMPDIR_PROBE/xpc_probe.c" <<'EOF'
/* The services, with -DSERVICE, and else their clients and the tools beside them. */
#include <dlfcn.h>
#include <errno.h>
#include <mach/mach.h>
#include <servers/bootstrap.h>
#include <signal.h>
#include <spawn.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/event.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include <xpc/xpc.h>

#define PER_PID_SERVICE (1 << 0)
#define TOKEN_ASID 6
#define GOT_SIGTERM 77
#define SECOND ((int64_t)NSEC_PER_SEC)

extern char **environ;
typedef kern_return_t look_up2_t(mach_port_t, const char *, mach_port_t *, pid_t, uint64_t);

static int64_t audit_session(void)
{
	audit_token_t token;
	mach_msg_type_number_t count = TASK_AUDIT_TOKEN_COUNT;

	if (task_info(mach_task_self(), TASK_AUDIT_TOKEN, (task_info_t)&token, &count) != 0) {
		return -1;
	}
	return token.val[TOKEN_ASID];
}

static const char *error_name(xpc_object_t object)
{
	if (object == NULL) {
		return "nothing in time";
	}
	if (object == XPC_ERROR_CONNECTION_INTERRUPTED) {
		return "XPC_ERROR_CONNECTION_INTERRUPTED";
	}
	if (object == XPC_ERROR_CONNECTION_INVALID) {
		return "XPC_ERROR_CONNECTION_INVALID";
	}
	return xpc_get_type(object) == XPC_TYPE_DICTIONARY ? "a reply" : "another object";
}

static xpc_connection_t open_connection(xpc_connection_t connection, const char *what)
{
	xpc_connection_set_event_handler(connection, ^(xpc_object_t event) {
	  if (what != NULL) {
		  printf("event on %s: %s\n", what, error_name(event));
		  fflush(stdout);
	  }
	});
	xpc_connection_resume(connection);
	return connection;
}

/* The answer to `op`, an error, or NULL when there is none in `seconds`. */
static xpc_object_t ask(xpc_connection_t connection, const char *op, const char *name, int seconds)
{
	dispatch_semaphore_t done = dispatch_semaphore_create(0);
	xpc_object_t request = xpc_dictionary_create(NULL, NULL, 0);
	xpc_object_t *answer = calloc(1, sizeof(*answer));

	xpc_dictionary_set_string(request, "op", op);
	if (name != NULL) {
		xpc_dictionary_set_string(request, "name", name);
	}
	xpc_connection_send_message_with_reply(connection, request,
	    dispatch_get_global_queue(QOS_CLASS_DEFAULT, 0), ^(xpc_object_t reply) {
	      *answer = xpc_retain(reply);
	      dispatch_semaphore_signal(done);
	    });
	if (dispatch_semaphore_wait(done, dispatch_time(DISPATCH_TIME_NOW, seconds * SECOND)) != 0) {
		return NULL;
	}
	return *answer;
}

#ifdef SERVICE

static int64_t started;

static void on_sigterm(int number)
{
	(void)number;
	_exit(GOT_SIGTERM);
}

/* A way to see the end of xpc_main outside a service without a crash report. */
static void on_fatal(int number)
{
	char text[] = "xpc_main ended the program with signal 00\n";

	text[sizeof(text) - 4] = (char)('0' + number / 10);
	text[sizeof(text) - 3] = (char)('0' + number % 10);
	(void)!write(STDOUT_FILENO, text, sizeof(text) - 1);
	_exit(0);
}

static void answer(xpc_connection_t peer, xpc_object_t request)
{
	const char *op = xpc_dictionary_get_string(request, "op");
	const char *name = xpc_dictionary_get_string(request, "name");
	xpc_object_t reply = xpc_dictionary_create_reply(request);

	if (op == NULL || reply == NULL) {
		return;
	}
	if (strcmp(op, "exit") == 0) {
		_exit(1);
	}
	if (strcmp(op, "tell-sigterm") == 0) {
		signal(SIGTERM, on_sigterm);
	}
	if (strcmp(op, "ignore-sigterm") == 0) {
		signal(SIGTERM, SIG_IGN);
	}
	if (strcmp(op, "sibling") == 0) {
		mach_port_t port = MACH_PORT_NULL;
		xpc_connection_t sibling = open_connection(xpc_connection_create(name,
		    dispatch_get_global_queue(QOS_CLASS_DEFAULT, 0)), NULL);
		xpc_object_t got = ask(sibling, "info", NULL, 20);

		xpc_dictionary_set_string(reply, "result", error_name(got));
		xpc_dictionary_set_int64(reply, "look-up", bootstrap_look_up(bootstrap_port, name, &port));
	}
	if (strcmp(op, "info") == 0) {
		xpc_object_t list = xpc_array_create(NULL, 0);
		char cwd[1024];
		int i;

		for (i = 0; environ[i] != NULL; i++) {
			xpc_array_set_string(list, XPC_ARRAY_APPEND, environ[i]);
		}
		xpc_dictionary_set_value(reply, "environment", list);
		xpc_dictionary_set_string(reply, "cwd", getcwd(cwd, sizeof(cwd)) != NULL ? cwd : "(none)");
		xpc_dictionary_set_int64(reply, "umask", umask(022));
		xpc_dictionary_set_bool(reply, "session-leader", getsid(0) == getpid());
		xpc_dictionary_set_bool(reply, "group-leader", getpgrp() == getpid());
	}
	xpc_dictionary_set_int64(reply, "pid", getpid());
	xpc_dictionary_set_int64(reply, "asid", audit_session());
	xpc_dictionary_set_int64(reply, "started", started);
	xpc_connection_send_message(peer, reply);
}

static void accept_peer(xpc_connection_t peer)
{
	xpc_connection_set_event_handler(peer, ^(xpc_object_t event) {
	  if (xpc_get_type(event) == XPC_TYPE_DICTIONARY) {
		  answer(peer, event);
	  }
	});
	xpc_connection_resume(peer);
}

int main(int argc, char **argv)
{
	(void)argv;
	started = (int64_t)clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
	if (argc > 1) {
		static const int fatal[] = {SIGILL, SIGTRAP, SIGABRT, SIGBUS, SIGSEGV, SIGSYS};
		size_t i;

		for (i = 0; i < sizeof(fatal) / sizeof(fatal[0]); i++) {
			signal(fatal[i], on_fatal);
		}
		alarm(10);
	}
	xpc_main(accept_peer);
}

#else

static int64_t now(void)
{
	return (int64_t)clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
}

static double ms(int64_t ns)
{
	return (double)ns / 1e6;
}

static bool is_reply(xpc_object_t object)
{
	return object != NULL && xpc_get_type(object) == XPC_TYPE_DICTIONARY;
}

static void look_up(const char *who, const char *name, pid_t target)
{
	look_up2_t *look_up2 = (look_up2_t *)dlsym(RTLD_DEFAULT, "bootstrap_look_up2");
	mach_port_t port = MACH_PORT_NULL;
	kern_return_t kr = bootstrap_look_up(bootstrap_port, name, &port);

	printf("%s: bootstrap_look_up -> %d\n", who, kr);
	if (look_up2 != NULL) {
		kr = look_up2(bootstrap_port, name, &port, target, PER_PID_SERVICE);
		printf("%s: look-up with the client's pid -> %d\n", who, kr);
		kr = look_up2(bootstrap_port, name, &port, 0, PER_PID_SERVICE);
		printf("%s: per-pid look-up without a pid -> %d\n", who, kr);
	}
	fflush(stdout);
}

static void show_info(const char *name)
{
	/* Values that say nothing about the user; the script hides paths of theirs. */
	static const char *const shown[] = {"PATH=", "HOME=", "TMPDIR=", "SHELL=", "USER=", "LOGNAME=",
	    "XPC_SERVICE_NAME=", "XPC_FLAGS=", "PROBE_SERVICE=", "PROBE_CLIENT="};
	xpc_connection_t connection = open_connection(xpc_connection_create(name, NULL), name);
	int64_t begin = now();
	xpc_object_t info = ask(connection, "info", NULL, 30);
	xpc_object_t list;
	size_t i, k;

	if (!is_reply(info)) {
		printf("%s: first message -> %s\n", name, error_name(info));
		return;
	}
	printf("%s: first message -> a reply after %.1f ms, the service began after %.1f ms\n", name,
	    ms(now() - begin), ms(xpc_dictionary_get_int64(info, "started") - begin));
	printf("%s: cwd=%s umask=%03llo session-leader=%d group-leader=%d\n", name,
	    xpc_dictionary_get_string(info, "cwd"),
	    (unsigned long long)xpc_dictionary_get_int64(info, "umask"),
	    xpc_dictionary_get_bool(info, "session-leader"),
	    xpc_dictionary_get_bool(info, "group-leader"));
	printf("%s: audit session %s the client's\n", name,
	    xpc_dictionary_get_int64(info, "asid") == audit_session() ? "is" : "is not");
	list = xpc_dictionary_get_value(info, "environment");
	for (i = 0; i < xpc_array_get_count(list); i++) {
		const char *entry = xpc_array_get_string(list, i);
		bool known = false;

		for (k = 0; k < sizeof(shown) / sizeof(shown[0]); k++) {
			known = known || strncmp(entry, shown[k], strlen(shown[k])) == 0;
		}
		if (known) {
			printf("%s: environment %s\n", name, entry);
		} else {
			printf("%s: environment %.*s=<not shown>\n", name, (int)strcspn(entry, "="), entry);
		}
	}
}

/* Ends the service again and again and asks for it at once each time. */
static void restarts(const char *name, const char *how)
{
	xpc_connection_t connection = open_connection(xpc_connection_create(name, NULL), NULL);
	xpc_object_t info = ask(connection, "pid", NULL, 30);
	int64_t begin = now();
	int i;

	for (i = 1; i <= 12 && is_reply(info); i++) {
		pid_t old = (pid_t)xpc_dictionary_get_int64(info, "pid");
		int64_t ended;
		int errors = 0;
		int tries = 0;

		if (strcmp(how, "kill") == 0) {
			kill(old, SIGKILL);
			while (kill(old, 0) == 0 && tries++ < 50000) {
				usleep(200);
			}
		} else {
			(void)ask(connection, "exit", NULL, 30);
		}
		ended = now();
		do {
			info = ask(connection, "pid", NULL, 30);
		} while (info != NULL && !is_reply(info) && errors++ < 5);
		if (!is_reply(info)) {
			printf("%s %d: %s, %d errors before\n", how, i, error_name(info), errors);
			return;
		}
		printf("%s %d at %.0f ms: a new instance answers after %.1f ms, it began after %.1f ms, "
		    "%d requests failed\n", how, i, ms(ended - begin), ms(now() - ended),
		    ms(xpc_dictionary_get_int64(info, "started") - ended), errors);
		fflush(stdout);
	}
}

/* Keeps a service until the end of standard input, and then exits. */
static void hold(const char *name, const char *op)
{
	xpc_connection_t connection = open_connection(xpc_connection_create(name, NULL), "hold");
	xpc_object_t info = ask(connection, op, NULL, 30);
	xpc_connection_t plain;
	xpc_object_t got;
	char byte;

	if (!is_reply(info)) {
		printf("hold: %s\n", error_name(info));
		return;
	}
	if (strcmp(op, "info") == 0) {
		look_up("client", name, getpid());
		plain = open_connection(xpc_connection_create_mach_service(name, NULL, 0), "mach-service");
		got = ask(plain, "pid", NULL, 10);
		printf("client: xpc_connection_create_mach_service -> %s%s\n", error_name(got),
		    is_reply(got) && xpc_dictionary_get_int64(got, "pid") ==
		    xpc_dictionary_get_int64(info, "pid") ? " of the same instance" : "");
	}
	printf("holding %d %lld\n", getpid(), xpc_dictionary_get_int64(info, "pid"));
	fflush(stdout);
	while (read(STDIN_FILENO, &byte, 1) > 0) {
	}
	_exit(0);
}

/* Says when a client and its service end, and how. */
static void watch(pid_t client, pid_t service)
{
	struct timespec limit = {.tv_sec = 60};
	pid_t pids[] = {client, service};
	int64_t client_end = 0;
	int queue = kqueue();
	int i;

	for (i = 0; i < 2; i++) {
		struct kevent change;

		EV_SET(&change, (uintptr_t)pids[i], EVFILT_PROC, EV_ADD, NOTE_EXIT | NOTE_EXITSTATUS, 0, NULL);
		if (kevent(queue, &change, 1, NULL, 0, NULL) != 0) {
			change.fflags = NOTE_EXIT;
			if (kevent(queue, &change, 1, NULL, 0, NULL) != 0) {
				printf("cannot watch the %s: %d\n", i == 0 ? "client" : "service", errno);
				return;
			}
		}
	}
	printf("watching\n");
	fflush(stdout);
	for (i = 0; i < 2; i++) {
		struct kevent event;
		int64_t at;
		int status;

		if (kevent(queue, NULL, 0, &event, 1, &limit) != 1) {
			printf("the service lives 60 s after its client\n");
			return;
		}
		at = now();
		if ((pid_t)event.ident == client) {
			client_end = at;
			printf("the client ended\n");
			continue;
		}
		status = (int)(event.data & 0xffff);
		if ((event.fflags & NOTE_EXITSTATUS) == 0) {
			printf("the service ended, how is not known");
		} else if (WIFEXITED(status) && WEXITSTATUS(status) == GOT_SIGTERM) {
			printf("the service got SIGTERM");
		} else if (WIFSIGNALED(status)) {
			printf("the service was killed by signal %d", WTERMSIG(status));
		} else {
			printf("the service exited with status %d", WEXITSTATUS(status));
		}
		if (client_end != 0) {
			printf(" %.1f ms after its client\n", ms(at - client_end));
		} else {
			printf(" before its client\n");
		}
	}
}

static void sibling(const char *name, const char *other)
{
	xpc_connection_t connection = open_connection(xpc_connection_create(name, NULL), "service");
	xpc_object_t got = ask(connection, "sibling", other, 40);

	if (is_reply(got)) {
		printf("from inside a service: xpc_connection_create of a sibling -> %s, "
		    "bootstrap_look_up -> %lld\n", xpc_dictionary_get_string(got, "result"),
		    xpc_dictionary_get_int64(got, "look-up"));
	} else {
		printf("from inside a service: no answer: %s\n", error_name(got));
	}
}

/* xpc_main in a program that launchd did not start. */
static void by_hand(char *program)
{
	char *arguments[] = {program, "by-hand", NULL};
	char *environment[] = {"PATH=/usr/bin:/bin", NULL};
	int status = 0;
	pid_t pid = 0;
	int error = posix_spawn(&pid, program, NULL, NULL, arguments, environment);

	if (error != 0 || waitpid(pid, &status, 0) != pid) {
		printf("cannot run it: %d\n", error);
	} else if (WIFSIGNALED(status) && WTERMSIG(status) == SIGALRM) {
		printf("xpc_main still runs after 10 s\n");
	} else if (WIFSIGNALED(status)) {
		printf("killed by signal %d, which a handler does not see\n", WTERMSIG(status));
	} else {
		printf("exit status %d\n", WEXITSTATUS(status));
	}
}

int main(int argc, char **argv)
{
	const char *mode = argc > 2 ? argv[1] : "";

	if (strcmp(mode, "info") == 0) {
		show_info(argv[2]);
	} else if (strcmp(mode, "restarts") == 0 && argc > 3) {
		restarts(argv[2], argv[3]);
	} else if (strcmp(mode, "hold") == 0 && argc > 3) {
		hold(argv[2], argv[3]);
	} else if (strcmp(mode, "watch") == 0 && argc > 3) {
		watch((pid_t)atoi(argv[2]), (pid_t)atoi(argv[3]));
	} else if (strcmp(mode, "sibling") == 0 && argc > 3) {
		sibling(argv[2], argv[3]);
	} else if (strcmp(mode, "look-up") == 0 && argc > 3) {
		look_up("another process", argv[2], (pid_t)atoi(argv[3]));
	} else if (strcmp(mode, "by-hand") == 0) {
		by_hand(argv[2]);
	} else {
		return 2;
	}
	return 0;
}

#endif
EOF

# info_plist FILE IDENTIFIER TYPE PROGRAM [XML of the XPCService dictionary]
info_plist() {
	cat >"$1" <<EOF
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
	<key>CFBundleIdentifier</key><string>$2</string>
	<key>CFBundleName</key><string>$4</string>
	<key>CFBundlePackageType</key><string>$3</string>
	<key>CFBundleExecutable</key><string>$4</string>
	<key>CFBundleInfoDictionaryVersion</key><string>6.0</string>
	<key>CFBundleVersion</key><string>1</string>
	${5:-}
</dict>
</plist>
EOF
}

# xpc_bundle DIRECTORY IDENTIFIER [XML]: a service in the application.
xpc_bundle() {
	_dir="$XPC_APP/Contents/XPCServices/$1.xpc"
	mkdir -p "$_dir/Contents/MacOS" &&
		cp "$TMPDIR_PROBE/xpc_service" "$_dir/Contents/MacOS/service" &&
		info_plist "$_dir/Contents/Info.plist" "$2" 'XPC!' service \
			"<key>XPCService</key><dict><key>ServiceType</key><string>Application</string>${3:-}</dict>" &&
		codesign --force --sign - "$_dir" >>"$TMPDIR_PROBE/sign.log" 2>&1
}

xpc_build() {
	mkdir -p "$XPC_APP/Contents/MacOS" "$XPC_APP/Contents/XPCServices" &&
		build "$TMPDIR_PROBE/xpc_service" "$TMPDIR_PROBE/xpc_probe.c" -DSERVICE &&
		build "$XPC_CLIENT" "$TMPDIR_PROBE/xpc_probe.c" &&
		cp "$XPC_CLIENT" "$XPC_TOOL" || return 1
	info_plist "$XPC_APP/Contents/Info.plist" "$PREFIX.app" APPL client
	xpc_bundle "$XPC_GOOD" "$XPC_GOOD" \
		"<key>EnvironmentVariables</key><dict><key>PROBE_SERVICE</key><string>yes</string></dict>" &&
		xpc_bundle "$XPC_JOIN" "$XPC_JOIN" "<key>JoinExistingSession</key><true/>" &&
		xpc_bundle "$XPC_ODD" "$XPC_ODD" "<key>GraphyxUnknownKey</key><true/>" &&
		xpc_bundle "$XPC_DIRECTORY" "$XPC_IDENTIFIER" &&
		codesign --force --sign - "$XPC_APP" >>"$TMPDIR_PROBE/sign.log" 2>&1 && return 0
	say "sign-failed:"
	redact <"$TMPDIR_PROBE/sign.log" | head -n 12 | indent
	return 1
}

# xpc_client_exit WHAT OP: a client with a service that got OP ends.
xpc_client_exit() {
	_go="$TMPDIR_PROBE/go.$1"
	_held="$TMPDIR_PROBE/hold.$1"
	_seen="$TMPDIR_PROBE/watch.$1"
	mkfifo "$_go" || return
	"$XPC_CLIENT" hold "$XPC_GOOD" "$2" <"$_go" >"$_held" 2>&1 &
	holder=$!
	PIDS="$PIDS $holder"
	exec 9>"$_go"
	i=0
	while ! grep -q '^hold' "$_held" 2>/dev/null && [ "$i" -lt 400 ]; do
		i=$((i + 1))
		sleep 0.1
	done
	line=$(grep '^holding ' "$_held" | head -n 1)
	client_pid=$(printf '%s' "$line" | cut -d ' ' -f 2)
	service_pid=$(printf '%s' "$line" | cut -d ' ' -f 3)
	say "client exit, $1:"
	grep -v '^holding ' "$_held" | redact | indent
	if [ -z "$service_pid" ]; then
		say "  | the client did not get its service"
		exec 9>&-
		wait "$holder"
		PIDS=""
		return
	fi
	if [ "$2" = info ]; then
		run_tool "the same name from another process" "$XPC_TOOL" look-up "$XPC_GOOD" "$client_pid"
		run_tool "xpc_connection_create from another process" "$XPC_TOOL" info "$XPC_GOOD"
		out=$("$LC" print "pid/$client_pid" 2>&1)
		say "launchctl print pid/<client> -> exit $?, lines with our names:"
		printf '%s\n' "$out" | grep -F "$PREFIX" | redact | head -n 20 | indent
	fi
	# Without 9>&- the watcher would hold the pipe open and the client would not end.
	"$XPC_TOOL" watch "$client_pid" "$service_pid" >"$_seen" 2>&1 9>&- &
	watcher=$!
	PIDS="$PIDS $watcher"
	wait_file "$_seen" || say "the watcher says nothing"
	exec 9>&-
	wait "$holder"
	wait "$watcher"
	PIDS=""
	redact <"$_seen" | indent
}

if xpc_build; then
	export PROBE_CLIENT=yes
	run_tool "xpc-info: a service without JoinExistingSession" "$XPC_CLIENT" info "$XPC_GOOD"
	run_tool "xpc-session: with JoinExistingSession" "$XPC_CLIENT" info "$XPC_JOIN"
	run_tool "xpc-key: with an unknown key" "$XPC_CLIENT" info "$XPC_ODD"
	run_tool "xpc-identifier: by the name of the directory" "$XPC_CLIENT" info "$XPC_DIRECTORY"
	run_tool "xpc-identifier: by CFBundleIdentifier" "$XPC_CLIENT" info "$XPC_IDENTIFIER"
	unset PROBE_CLIENT
	run_tool "xpc-sibling" "$XPC_CLIENT" sibling "$XPC_GOOD" "$XPC_JOIN"
	run_tool "xpc-restart: killed" "$XPC_CLIENT" restarts "$XPC_GOOD" kill
	run_tool "xpc-restart: exits by itself" "$XPC_CLIENT" restarts "$XPC_GOOD" exit
	say "xpc-lookup and xpc-exit:"
	xpc_client_exit "an ordinary service" info
	xpc_client_exit "a service that tells of SIGTERM" tell-sigterm
	xpc_client_exit "a service that ignores SIGTERM" ignore-sigterm
	run_tool "xpc-main: outside a service" "$XPC_TOOL" by-hand "$TMPDIR_PROBE/xpc_service"
fi

say ""
say "probe finished; the lines below say what the cleanup did"
