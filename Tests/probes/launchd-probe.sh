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
# org.graphyx.probe in your own gui/<uid> (or user/<uid>) domain, keeps their
# files in one mktemp directory, removes every job and that directory on exit,
# and prints no serial number, user name, host name or list of apps.

set -u

PREFIX="org.graphyx.probe"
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
	_home=${HOME:-}
	_user=${USER:-${LOGNAME:-}}
	_line=
	while IFS= read -r _line || [ -n "$_line" ]; do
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
cat >"$TMPDIR_PROBE/stamp.sh" <<'EOF'
#!/bin/sh
printf '%s %s\n' "$2" "$(date +%s)" >>"$1"
EOF
chmod 700 "$TMPDIR_PROBE/stamp.sh"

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
ext_label="$PREFIX.exittimeout.$$"
track "$ext_label"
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
printf '%s\n' "$ctl_state" | grep -E '^[[:space:]]*(state|pid|runs|last exit code|active count|path) =' | head -n 12 | indent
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
say "== bootstrap service checks (pending-probe for L2a) =="
BOOT_HELPER="$TMPDIR_PROBE/bootstrap_probe"
cat >"$TMPDIR_PROBE/bootstrap_probe.c" <<'EOF'
#include <servers/bootstrap.h>
#include <mach/mach.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#ifndef BOOTSTRAP_PER_PID_SERVICE
#define BOOTSTRAP_PER_PID_SERVICE 0x40000
#endif

static void show(const char *what, const char *name, kern_return_t kr)
{
	printf("bootstrap-probe: %s %s -> %d\n", what, name, (int)kr);
	fflush(stdout);
}

int main(int argc, char **argv)
{
	mach_port_t bp = bootstrap_port;
	mach_port_t port = MACH_PORT_NULL;
	kern_return_t kr;

	if (argc < 3) {
		return 2;
	}
	if (strcmp(argv[1], "lookup") == 0) {
		kr = bootstrap_look_up(bp, argv[2], &port);
		show("lookup", argv[2], kr);
		if (kr == KERN_SUCCESS) {
			sleep(1);
			mach_port_deallocate(mach_task_self(), port);
			printf("bootstrap-probe: lookup closed %s\n", argv[2]);
		}
		return 0;
	}
	if (strcmp(argv[1], "checkin-hold") == 0) {
		int delay = argc > 3 ? atoi(argv[3]) : 0;
		if (delay > 0) {
			sleep((unsigned)delay);
		}
		kr = bootstrap_check_in(bp, argv[2], &port);
		show("checkin-hold", argv[2], kr);
		if (kr == KERN_SUCCESS) {
			sleep(20);
		}
		return 0;
	}
	if (strcmp(argv[1], "checkin-once") == 0) {
		kr = bootstrap_check_in(bp, argv[2], &port);
		show("checkin-once", argv[2], kr);
		return 0;
	}
	if (strcmp(argv[1], "child") == 0) {
		kr = bootstrap_check_in(bp, argv[2], &port);
		show("child-checkin", argv[2], kr);
		return 0;
	}
	if (strcmp(argv[1], "register") == 0) {
		name_t field;
		memset(field, 0, sizeof(field));
		strncpy(field, argv[2], sizeof(field) - 1);
		kr = bootstrap_register(bp, field, MACH_PORT_NULL);
		show("register", argv[2], kr);
		return 0;
	}
	if (strcmp(argv[1], "parent") == 0) {
		mach_port_t parent = MACH_PORT_NULL;
		kr = bootstrap_parent(bp, &parent);
		show("parent", "(system bootstrap)", kr);
		if (kr == KERN_SUCCESS) {
			natural_t t1 = 0, t2 = 0;
			mach_vm_address_t a1 = 0, a2 = 0;
			kern_return_t k1 = mach_port_kobject(mach_task_self(), bp, &t1, &a1);
			kern_return_t k2 = mach_port_kobject(mach_task_self(), parent, &t2, &a2);
			int same = k1 == KERN_SUCCESS && k2 == KERN_SUCCESS &&
			    t1 == t2 && a1 == a2;
			printf("bootstrap-probe: parent same-object -> %d (k1=%d k2=%d)\n",
			    same, (int)k1, (int)k2);
			mach_port_deallocate(mach_task_self(), parent);
		}
		return 0;
	}
	if (strcmp(argv[1], "lookup-pid") == 0 && argc > 3) {
		pid_t target = (pid_t)atoi(argv[3]);
		kr = bootstrap_look_up2(bp, argv[2], &port, target, NULL,
		    BOOTSTRAP_PER_PID_SERVICE);
		show("lookup-pid", argv[2], kr);
		if (kr == KERN_SUCCESS) {
			mach_port_deallocate(mach_task_self(), port);
		}
		return 0;
	}
	return 2;
}
EOF
if xcrun clang -std=gnu11 -O1 -Wall -Wextra -Werror \
	-o "$BOOT_HELPER" "$TMPDIR_PROBE/bootstrap_probe.c" \
	>"$TMPDIR_PROBE/bootstrap_probe.build" 2>&1; then
	probe_boot() {
		desc="$1"
		shift
		out=$("$BOOT_HELPER" "$@" 2>&1)
		rc=$?
		printf 'bootstrap %s -> exit %d\n' "$desc" "$rc"
		if [ -n "$out" ]; then
			printf '%s\n' "$out" | redact | head -n 12 | indent
		fi
	}

	# 3 and 5 and 6: the system bootstrap from an ordinary process.
	probe_boot "parent of system bootstrap" parent
	probe_boot "lookup-pid system name at own pid" lookup-pid \
		com.apple.system.logger "$$"
	probe_boot "register name as user" register "$PREFIX.reg.$$"
	probe_boot "checkin system name as user" checkin-once \
		com.apple.system.logger
	probe_boot "lookup missing name" lookup "$PREFIX.missing.$$"

	# 1: HideUntilCheckIn before and after check-in, and after the job exits.
	hide_label="$PREFIX.hide.$$"
	hide_name="org.graphyx.probe.hide.$$"
	track "$hide_label"
	cat >"$TMPDIR_PROBE/hide.plist" <<EOF
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
	<key>Label</key><string>$hide_label</string>
	<key>ProgramArguments</key>
	<array>
		<string>$BOOT_HELPER</string>
		<string>checkin-hold</string>
		<string>$hide_name</string>
		<string>2</string>
	</array>
	<key>MachServices</key>
	<dict>
		<key>$hide_name</key>
		<dict>
			<key>HideUntilCheckIn</key><true/>
		</dict>
	</dict>
	<key>RunAtLoad</key><true/>
	<key>StandardOutPath</key><string>$TMPDIR_PROBE/hide.out</string>
	<key>StandardErrorPath</key><string>$TMPDIR_PROBE/hide.err</string>
</dict>
</plist>
EOF
if provide_plist "$hide_label" "$TMPDIR_PROBE/hide.plist"; then
	probe_boot "lookup HideUntilCheckIn before check-in" lookup "$hide_name"
	sleep 3
	probe_boot "lookup HideUntilCheckIn after check-in" lookup "$hide_name"
	probe_lc "bootout $hide_label" bootout "$DOMAIN/$hide_label"
	wait_gone "$hide_label" || say "bootout HideUntilCheckIn job: still present after 15s"
	probe_boot "lookup HideUntilCheckIn after exit" lookup "$hide_name"
fi

	# 2: ResetAtClose when the last look-up send right is closed.
	reset_label="$PREFIX.reset.$$"
	reset_name="org.graphyx.probe.reset.$$"
	track "$reset_label"
	cat >"$TMPDIR_PROBE/reset.plist" <<EOF
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
	<key>Label</key><string>$reset_label</string>
	<key>ProgramArguments</key>
	<array>
		<string>$BOOT_HELPER</string>
		<string>checkin-hold</string>
		<string>$reset_name</string>
		<string>0</string>
	</array>
	<key>MachServices</key>
	<dict>
		<key>$reset_name</key>
		<dict>
			<key>ResetAtClose</key><true/>
		</dict>
	</dict>
	<key>RunAtLoad</key><true/>
	<key>StandardOutPath</key><string>$TMPDIR_PROBE/reset.out</string>
	<key>StandardErrorPath</key><string>$TMPDIR_PROBE/reset.err</string>
</dict>
</plist>
EOF
if provide_plist "$reset_label" "$TMPDIR_PROBE/reset.plist"; then
	wait_file "$TMPDIR_PROBE/reset.out" || say "reset job: check-in line never appeared"
	probe_lc "print $reset_label before lookup" print "$DOMAIN/$reset_label"
	probe_boot "lookup ResetAtClose service" lookup "$reset_name"
	sleep 1
	probe_lc "print $reset_label after send right closed" print "$DOMAIN/$reset_label"
	sleep 1
	probe_lc "print $reset_label after one more second" print "$DOMAIN/$reset_label"
	probe_lc "bootout $reset_label" bootout "$DOMAIN/$reset_label"
	wait_gone "$reset_label" || say "bootout ResetAtClose job: still present after 15s"
fi

	# 4: a child of the job, not the job itself, tries to check in its name.
	child_label="$PREFIX.child.$$"
	child_name="org.graphyx.probe.child.$$"
	track "$child_label"
	cat >"$TMPDIR_PROBE/child.plist" <<EOF
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
	<key>Label</key><string>$child_label</string>
	<key>ProgramArguments</key>
	<array>
		<string>/bin/sh</string>
		<string>-c</string>
		<string>exec "$BOOT_HELPER" child "$child_name"</string>
	</array>
	<key>MachServices</key>
	<dict>
		<key>$child_name</key>
		<dict/>
	</dict>
	<key>RunAtLoad</key><true/>
	<key>StandardOutPath</key><string>$TMPDIR_PROBE/child.out</string>
	<key>StandardErrorPath</key><string>$TMPDIR_PROBE/child.err</string>
</dict>
</plist>
EOF
if provide_plist "$child_label" "$TMPDIR_PROBE/child.plist"; then
	if wait_file "$TMPDIR_PROBE/child.out"; then
		printf 'bootstrap child of job checking in:\n'
		redact <"$TMPDIR_PROBE/child.out" | head -n 12 | indent
	else
		say "child of job: helper printed nothing"
	fi
	probe_lc "bootout $child_label" bootout "$DOMAIN/$child_label"
	wait_gone "$child_label" || say "bootout child job: still present after 15s"
fi
else
	printf 'bootstrap helper build-failed:\n'
	redact <"$TMPDIR_PROBE/bootstrap_probe.build" | head -n 12 | indent
fi

say ""
say "probe finished; cleanup removes all $PREFIX.* jobs and the temporary directory"
