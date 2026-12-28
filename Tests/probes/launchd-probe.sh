#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Run on macOS as your normal user (never root, never sudo). It answers the
# open questions of Docs/spec/launchd.md (R10 in Tests/probes/REQUESTS.md):
# launchctl exit statuses and text, event order, throttle and ExitTimeOut
# timing, and the environment a launchd job is given.
#
# It is read-only for the system. It creates only jobs whose label starts with
# com.graphyx.probe in your own gui/<uid> (or user/<uid>) domain, keeps their
# files in one mktemp directory, removes every job and that directory on exit,
# and prints no serial number, user name, host name or list of apps.

set -u

PREFIX="com.graphyx.probe"
UID_NUM=$(id -u)
ARCH=$(uname -m)
OSVER=$(sw_vers -productVersion 2>/dev/null || echo unknown)
LC=/bin/launchctl
LABELS=""
TMPDIR_PROBE=""

say() {
	printf '%s\n' "$*"
}

redact() {
	/usr/bin/perl -pe '
		BEGIN {
			$h = $ENV{HOME} // "";
			$u = $ENV{USER} // $ENV{LOGNAME} // "";
		}
		s/\Q$h\E/<home>/g if length $h;
		s/\Q$u\E/<user>/g if length $u;
	'
}

now() {
	/usr/bin/perl -MTime::HiRes=time -e 'printf "%.3f\n", time'
}

track() {
	LABELS="$LABELS $1"
}

cleanup() {
	for label in $LABELS; do
		"$LC" bootout "$DOMAIN/$label" >/dev/null 2>&1 || true
		"$LC" enable "$DOMAIN/$label" >/dev/null 2>&1 || true
	done
	for label in $LABELS; do
		i=0
		while "$LC" print "$DOMAIN/$label" >/dev/null 2>&1; do
			i=$((i + 1))
			if [ "$i" -gt 50 ]; then
				break
			fi
			sleep 0.1
		done
	done
	if [ -n "$TMPDIR_PROBE" ] && [ -d "$TMPDIR_PROBE" ]; then
		rm -rf -- "$TMPDIR_PROBE"
	fi
}
trap cleanup EXIT INT TERM HUP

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

TMPDIR_PROBE=$(mktemp -d "${TMPDIR:-/tmp}/graphyx-launchd-probe.XXXXXX") || exit 2
cat >"$TMPDIR_PROBE/stamp.pl" <<'EOF'
#!/usr/bin/perl
use Time::HiRes qw(time);
open(my $fh, '>>', $ARGV[0]) or die "open $ARGV[0]: $!";
printf $fh "%s %.3f\n", $ARGV[1], time;
close($fh);
EOF
chmod 700 "$TMPDIR_PROBE/stamp.pl"

say "GRAPHYX launchd probe"
say "os=$(printf '%s' "$OSVER" | redact) arch=$ARCH domain=$DOMAIN"

# Runs launchctl and prints its exit status and first lines of text, redacted.
probe_lc() {
	desc="$1"
	shift
	out=$("$LC" "$@" 2>&1)
	rc=$?
	printf 'launchctl %s -> exit %d\n' "$desc" "$rc"
	if [ -n "$out" ]; then
		printf '%s\n' "$out" | redact | head -n 12 | sed 's/^/  | /'
	fi
}

# Waits for a file to appear, up to 20 seconds.  0 if it appeared.
wait_file() {
	start=$(now)
	while [ ! -s "$1" ]; do
		elapsed=$(/usr/bin/perl -e "printf '%.3f\n', $(now) - $start")
		if /usr/bin/perl -e "exit !($elapsed > 20)"; then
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
		elapsed=$(/usr/bin/perl -e "printf '%.3f\n', $(now) - $start")
		if /usr/bin/perl -e "exit !($elapsed > 15)"; then
			return 1
		fi
		sleep 0.1
	done
	return 0
}

wait_path_gone() {
	start=$(now)
	while kill -0 "$1" 2>/dev/null; do
		elapsed=$(/usr/bin/perl -e "printf '%.3f\n', $(now) - $start")
		if /usr/bin/perl -e "exit !($elapsed > 15)"; then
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
	if [ "$rc" -eq 0 ]; then
		track "$label"
	fi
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
env_label="$PREFIX.env.$$"
track "$env_label"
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
thr_label="$PREFIX.throttle.$$"
track "$thr_label"
cat >"$TMPDIR_PROBE/thr-job.sh" <<EOF
#!/bin/sh
/usr/bin/perl "$TMPDIR_PROBE/stamp.pl" "$TMPDIR_PROBE/throttle.log" start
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
while :; do
	elapsed=$(/usr/bin/perl -e "printf '%.3f\n', $(now) - $thr_start")
	if /usr/bin/perl -e "exit !($elapsed > 7.5)"; then
		break
	fi
	sleep 0.1
done
probe_lc "print $thr_label" print "$DOMAIN/$thr_label"
probe_lc "bootout $thr_label" bootout "$DOMAIN/$thr_label"
wait_gone "$thr_label" || say "bootout throttle job: still present after 15s"
if [ -s "$TMPDIR_PROBE/throttle.log" ]; then
	awk '/^start / { t[++n] = $2 } END {
		printf "starts=%d\n", n
		for (i = 2; i <= n; i++) printf "start_interval_%d=%.3f\n", i - 1, t[i] - t[i - 1]
	}' "$TMPDIR_PROBE/throttle.log"
else
	say "throttle log: no starts recorded"
fi

say ""
say "== ExitTimeOut timing (ignores SIGTERM, ExitTimeOut 2) =="
ext_label="$PREFIX.exittimeout.$$"
track "$ext_label"
cat >"$TMPDIR_PROBE/ext-job.sh" <<EOF
#!/bin/sh
echo \$\$ >"$TMPDIR_PROBE/ext.pid"
trap '/usr/bin/perl "$TMPDIR_PROBE/stamp.pl" "$TMPDIR_PROBE/ext.log" term' TERM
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
		delta=$(/usr/bin/perl -e "printf '%.3f\n', $gone_at - $term_at")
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
ctl_label="$PREFIX.control.$$"
track "$ctl_label"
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
printf '%s\n' "$ctl_state" | grep -E '^[[:space:]]*(state|pid|runs|last exit code|active count|path) =' | head -n 12 | sed 's/^/  | /'
probe_lc "list $ctl_label" list "$ctl_label"
probe_lc "blame $ctl_label" blame "$ctl_label"
probe_lc "kickstart -p $ctl_label" kickstart -p "$DOMAIN/$ctl_label"
probe_lc "stop $ctl_label" stop "$ctl_label"
sleep 0.3
probe_lc "start $ctl_label" start "$ctl_label"
probe_lc "disable $ctl_label" disable "$DOMAIN/$ctl_label"
disabled=$("$LC" print-disabled "$DOMAIN" 2>&1 | grep -F "$ctl_label" | head -n 1)
rc=$?
printf 'print-disabled contains test label -> exit %d text=%s\n' "$rc" "$(printf '%s' "$disabled" | redact)"
probe_lc "enable $ctl_label" enable "$DOMAIN/$ctl_label"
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
	"$PREFIX.bad.$$" >"$TMPDIR_PROBE/bad.plist"
probe_lc "bootstrap plist without Program" bootstrap "$DOMAIN" "$TMPDIR_PROBE/bad.plist"
track "$PREFIX.bad.$$"

say ""
say "== legacy load and unload =="
leg_label="$PREFIX.legacy.$$"
track "$leg_label"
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
say "probe finished; cleanup removes all $PREFIX.* jobs and the temporary directory"
