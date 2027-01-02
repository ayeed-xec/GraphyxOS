#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Run on macOS as root, with no argument:
#
#   sudo Tests/probes/launchd-probe-root.sh | tee launchd-probe-root.txt
#
# It answers R105 and R106 of Tests/probes/REQUESTS.md, which need a daemon in the
# system domain: whose rights open the StandardOutPath and the WorkingDirectory of
# a daemon with UserName, and what ExitTimeOut 0 does to a job that ignores
# SIGTERM. All other launchd questions are in Tests/probes/launchd-probe.sh, which
# runs as a normal user. It takes about two minutes.
#
# It loads only the jobs of the table all_labels below, whose labels all start
# with org.graphyx.probe, into the system domain, from one directory that it makes
# with mktemp -d in /private/tmp (owner root, mode 700). Every file of a job is in
# that directory. It writes nothing under /Library, /System, /etc or /var/db, and
# it never calls launchctl enable or disable. When it ends, also by Ctrl-C,
# SIGTERM, SIGHUP or an error, it kills and boots out every label of the table,
# whether it was loaded or not, removes the directory, and says what it removed
# and whether launchd still knows a label. A run after one that was killed with
# SIGKILL removes what that one left. The jobs with UserName run as nobody. It
# does not shut the Mac down: the shutdown part of R106 is not probed.

set -u

PREFIX="org.graphyx.probe"
LC=/bin/launchctl
DOMAIN=system
RUN_AS=nobody
TMPDIR_PROBE=""
LOADED=""
REMOVED=""

say() {
	printf '%s\n' "$*"
}

redact() {
	_line=
	while IFS= read -r _line || [ -n "$_line" ]; do
		if [ -n "$TMPDIR_PROBE" ]; then
			_line=${_line//"$TMPDIR_PROBE"/<probe>}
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

# Every label this script may load. The table is fixed: cleanup goes through all
# of it and does not depend on what the run got to.
all_labels() {
	for _name in daemon.root daemon.user daemon.link daemon.fifo daemon.cwd \
		daemon.exit0 daemon.exit2; do
		printf '%s.%s\n' "$PREFIX" "$_name"
	done
}

loaded() {
	"$LC" print "$DOMAIN/$1" >/dev/null 2>&1 </dev/null
}

# The labels of the table that launchd knows now, on one line.
left_jobs() {
	for _label in $(all_labels); do
		if loaded "$_label"; then
			printf '%s ' "$_label"
		fi
	done
}

# end_process FILE: kills the process whose number a job of ours wrote to FILE,
# if its command line still names our directory.
end_process() {
	[ -n "$TMPDIR_PROBE" ] && [ -s "$1" ] || return 0
	_pid=$(head -n 1 "$1" | tr -dc '0-9')
	[ -n "$_pid" ] && [ "$_pid" -gt 1 ] || return 0
	case $(ps -p "$_pid" -o command= 2>/dev/null) in
	*"$TMPDIR_PROBE"*) kill -KILL "$_pid" >/dev/null 2>&1 || true ;;
	esac
}

# Kills and boots out every label of the table, loaded or not, and waits up to
# 30 seconds for them to go. It may run any number of times. bootout runs in
# the background, because it may wait for a job that does not end.
remove_jobs() {
	for _label in $(all_labels); do
		if loaded "$_label"; then
			case " $REMOVED " in
			*" $_label "*) ;;
			*) REMOVED="$REMOVED $_label" ;;
			esac
		fi
		"$LC" kill SIGKILL "$DOMAIN/$_label" >/dev/null 2>&1 </dev/null || true
		"$LC" bootout "$DOMAIN/$_label" >/dev/null 2>&1 </dev/null &
	done
	end_process "$TMPDIR_PROBE/exit0.pid"
	end_process "$TMPDIR_PROBE/exit2.pid"
	_since=$(now)
	while [ -n "$(left_jobs)" ]; do
		if [ $(($(now) - _since)) -gt 30 ]; then
			break
		fi
		sleep 0.2
	done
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
	remove_jobs
	# The FIFO of R105 stays open until its job is gone.
	exec 8>&-
	_left=$(left_jobs)
	_directory="no temporary directory"
	case $TMPDIR_PROBE in
	/private/tmp/graphyx-launchd-probe-root.??????)
		if [ -d "$TMPDIR_PROBE" ] && [ ! -L "$TMPDIR_PROBE" ]; then
			rm -rf -- "$TMPDIR_PROBE"
		fi
		if [ -e "$TMPDIR_PROBE" ]; then
			_directory="its temporary directory is STILL THERE ($TMPDIR_PROBE)"
		else
			_directory="its temporary directory $TMPDIR_PROBE"
		fi
		;;
	esac
	last ""
	last "launchd-probe-root: jobs this run loaded:${LOADED:- none}"
	last "launchd-probe-root: removed: jobs the cleanup still found:${REMOVED:- none}; $_directory"
	if [ -n "$_left" ]; then
		last "launchd-probe-root: STILL LOADED: $_left"
	else
		last "launchd-probe-root: nothing left loaded"
	fi
}

if [ "$(uname -s)" != "Darwin" ]; then
	say "launchd-probe-root: this script runs on macOS only"
	exit 2
fi
if [ "$(id -u)" -ne 0 ]; then
	say "launchd-probe-root: run it as root: sudo Tests/probes/launchd-probe-root.sh"
	exit 2
fi
if [ ! -x "$LC" ]; then
	say "launchd-probe-root: $LC not found"
	exit 2
fi
if ! id -u "$RUN_AS" >/dev/null 2>&1; then
	say "launchd-probe-root: there is no user $RUN_AS"
	exit 2
fi

# Nothing is loaded or written before these traps are set.
trap cleanup EXIT
trap 'exit 130' INT
trap 'exit 143' TERM
trap 'exit 129' HUP
trap 'exit 141' PIPE

# What an earlier run left, if it was killed in a way no trap sees.
_old=$(left_jobs)
if [ -n "$_old" ]; then
	say "launchd-probe-root: an earlier run left these jobs, which are booted out now: $_old"
	remove_jobs
	_old=$(left_jobs)
	if [ -n "$_old" ]; then
		say "launchd-probe-root: they do not go away: $_old"
		exit 2
	fi
fi

# A directory that an earlier run left, if it was killed: root's own, by name.
for _dir in /private/tmp/graphyx-launchd-probe-root.??????; do
	if [ -d "$_dir" ] && [ ! -L "$_dir" ] && [ "$(stat -f '%u' "$_dir" 2>/dev/null)" = 0 ]; then
		say "launchd-probe-root: an earlier run left the directory $_dir, which is removed now"
		rm -rf -- "$_dir"
	fi
done

# Files of root only, in a directory of root only. /private/tmp and not $TMPDIR:
# under sudo that may still name a directory of the user.
umask 077
TMPDIR_PROBE=$(mktemp -d /private/tmp/graphyx-launchd-probe-root.XXXXXX) || exit 2
if [ "$(stat -f '%u %Lp' "$TMPDIR_PROBE" 2>/dev/null)" != "0 700" ]; then
	say "launchd-probe-root: the temporary directory is not root's with mode 700"
	exit 2
fi

say "GRAPHYX launchd probe, the part for root"
say "os=$(sw_vers -productVersion 2>/dev/null || echo unknown) build=$(sw_vers -buildVersion 2>/dev/null) model=$(sysctl -n hw.model 2>/dev/null) arch=$(uname -m) domain=$DOMAIN"
say "the jobs with UserName run as $RUN_AS, uid $(id -u "$RUN_AS") gid $(id -g "$RUN_AS")"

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
	<key>RunAtLoad</key><true/>
	${4:-}
</dict>
</plist>
EOF
}

# provide NAME COMMAND XML: loads the job daemon.NAME; $label is its label.
provide() {
	label="$PREFIX.daemon.$1"
	case " $(all_labels | tr '\n' ' ')" in
	*" $label "*) ;;
	*)
		say "launchd-probe-root: $label is not in the table of labels"
		exit 2
		;;
	esac
	job_plist "$TMPDIR_PROBE/$1.plist" "$label" "$2" "$3"
	out=$("$LC" bootstrap "$DOMAIN" "$TMPDIR_PROBE/$1.plist" 2>&1)
	rc=$?
	if [ "$rc" -eq 0 ]; then
		LOADED="$LOADED $label"
	fi
	printf 'bootstrap %s -> exit %d' "$label" "$rc"
	if [ -n "$out" ]; then
		printf ' text=%s' "$(printf '%s' "$out" | redact | tr '\n' ' ')"
	fi
	printf '\n'
	return "$rc"
}

# The state words of a job, or that there is none.
job_state() {
	out=$("$LC" print "$DOMAIN/$1" 2>&1)
	rc=$?
	printf '  state of %s -> exit %d\n' "$1" "$rc"
	printf '%s\n' "$out" | redact |
		grep -E '^[[:space:]]*(state|pid|runs|username|last exit code|last terminating signal|immediate reason|stdout path|stderr path|working directory|exit timeout) =' |
		head -n 14 | indent
}

# Waits until launchctl no longer knows the label, up to 15 seconds.
wait_gone() {
	start=$(now)
	while loaded "$1"; do
		if [ $(($(now) - start)) -gt 15 ]; then
			return 1
		fi
		sleep 0.1
	done
	return 0
}

# Waits for a file to have content, up to SECONDS. 0 if it has.
wait_file() {
	start=$(now)
	while [ ! -s "$1" ]; do
		if [ $(($(now) - start)) -gt "$2" ]; then
			return 1
		fi
		sleep 0.1
	done
	return 0
}

# show FILE...: type, mode, owner and size of each, and the first lines of a file.
show() {
	for file in "$@"; do
		stat -f '%HT: %Sp %Su:%Sg %z %N' "$file" 2>&1 | redact | indent
		if [ -f "$file" ] && [ ! -L "$file" ] && [ -s "$file" ]; then
			head -n 4 "$file" | redact | indent
		fi
	done
}

end_job() {
	"$LC" bootout "$DOMAIN/$1" >/dev/null 2>&1 </dev/null || true
	wait_gone "$1" || say "  still present after 15s"
}

# The job's shell expands this, not this script.
# shellcheck disable=SC2016
WHO='echo uid=$(/usr/bin/id -u) gid=$(/usr/bin/id -g) umask=$(umask) cwd=$(/bin/pwd)'
AS_USER="<key>UserName</key><string>$RUN_AS</string>"

say ""
say "== the streams of a daemon with UserName (R105) =="
say "every path is in a directory that only root may enter: drwx------ root"
say "so a file that appears there was opened with root's rights"

say "R105: StandardOutPath without UserName, to compare"
provide root "$WHO" \
	"<key>StandardOutPath</key><string>$TMPDIR_PROBE/root.out</string><key>StandardErrorPath</key><string>$TMPDIR_PROBE/root.err</string>"
wait_file "$TMPDIR_PROBE/root.out" 5 || say "  no output within 5 s"
job_state "$label"
show "$TMPDIR_PROBE/root.out" "$TMPDIR_PROBE/root.err"
end_job "$label"

say "R105: StandardOutPath with UserName, the file is not there before"
provide user "$WHO" \
	"$AS_USER<key>StandardOutPath</key><string>$TMPDIR_PROBE/user.out</string><key>StandardErrorPath</key><string>$TMPDIR_PROBE/user.err</string>"
wait_file "$TMPDIR_PROBE/user.out" 5 || say "  no output within 5 s"
job_state "$label"
show "$TMPDIR_PROBE/user.out" "$TMPDIR_PROBE/user.err"
end_job "$label"

say "R105: a symbolic link at the path, to a file of root with mode 600"
echo "before" >"$TMPDIR_PROBE/link.target"
ln -s link.target "$TMPDIR_PROBE/link.out"
say "  before the load:"
show "$TMPDIR_PROBE/link.out" "$TMPDIR_PROBE/link.target"
provide link "$WHO" "$AS_USER<key>StandardOutPath</key><string>$TMPDIR_PROBE/link.out</string>"
sleep 3
job_state "$label"
say "  after the run:"
show "$TMPDIR_PROBE/link.out" "$TMPDIR_PROBE/link.target"
end_job "$label"

say "R105: a FIFO at the path; this script holds it open, so that no open waits"
say "  not probed: a FIFO that nobody reads, because an open of it could wait for ever"
if mkfifo "$TMPDIR_PROBE/fifo.out" && exec 8<>"$TMPDIR_PROBE/fifo.out"; then
	provide fifo "$WHO" "$AS_USER<key>StandardOutPath</key><string>$TMPDIR_PROBE/fifo.out</string>"
	line=""
	if IFS= read -r -t 5 line <&8; then
		say "  the FIFO gave: $line"
	else
		say "  the FIFO gave nothing within 5 s"
	fi
	job_state "$label"
	show "$TMPDIR_PROBE/fifo.out"
	end_job "$label"
	exec 8>&-
else
	say "  cannot create or open the FIFO"
fi

say "R105: WorkingDirectory in the closed directory, with UserName"
provide cwd "$WHO" \
	"$AS_USER<key>WorkingDirectory</key><string>$TMPDIR_PROBE</string><key>StandardOutPath</key><string>$TMPDIR_PROBE/cwd.out</string>"
sleep 3
job_state "$label"
show "$TMPDIR_PROBE/cwd.out"
end_job "$label"

say ""
say "== ExitTimeOut 0 on a job that ignores SIGTERM (R106) =="
say "not probed: whether a shutdown waits for it; this script does not shut the Mac down"

# exit_time NAME SECONDS LIMIT: how long a job that ignores SIGTERM lives after
# bootout, for ExitTimeOut SECONDS, watched for LIMIT seconds.
exit_time() {
	pid_file="$TMPDIR_PROBE/$1.pid"
	provide "$1" "trap '' TERM; echo \$\$ &gt;$pid_file; while :; do /bin/sleep 1; done" \
		"<key>ExitTimeOut</key><integer>$2</integer>"
	if ! wait_file "$pid_file" 10; then
		say "  the job did not start within 10 s"
		job_state "$label"
		end_job "$label"
		return
	fi
	pid=$(head -n 1 "$pid_file" | tr -dc '0-9')
	job_state "$label"
	begin=$(now)
	# In the background: bootout may wait as long as the job lives.
	"$LC" bootout "$DOMAIN/$label" >"$TMPDIR_PROBE/$1.bootout" 2>&1 </dev/null &
	bootout_pid=$!
	gone=""
	returned=""
	while [ $(($(now) - begin)) -le "$3" ]; do
		if [ -z "$returned" ] && ! kill -0 "$bootout_pid" 2>/dev/null; then
			returned=$(($(now) - begin))
		fi
		if ! kill -0 "$pid" 2>/dev/null; then
			gone=$(($(now) - begin))
			break
		fi
		sleep 0.2
	done
	say "  bootout returned after: ${returned:-not within $3} s"
	if [ -n "$gone" ]; then
		say "  the process was gone $gone s after bootout"
	else
		say "  the process still runs $3 s after bootout"
		job_state "$label"
		probe_kill=$("$LC" kill SIGKILL "$DOMAIN/$label" 2>&1)
		say "  launchctl kill SIGKILL -> exit $? $(printf '%s' "$probe_kill" | redact | tr '\n' ' ')"
		sleep 1
		if kill -0 "$pid" 2>/dev/null; then
			end_process "$pid_file"
			sleep 1
			if kill -0 "$pid" 2>/dev/null; then
				say "  the process is still there after kill -KILL by this script"
			else
				say "  the process ended only after kill -KILL by this script"
			fi
		else
			say "  the process ended after launchctl kill SIGKILL"
		fi
	fi
	wait_gone "$label" || say "  still present after 15s"
	if kill -0 "$bootout_pid" 2>/dev/null; then
		say "  bootout has still not returned"
	else
		wait "$bootout_pid"
		say "  bootout -> exit $? $(redact <"$TMPDIR_PROBE/$1.bootout" | tr '\n' ' ')"
	fi
}

say "R106: ExitTimeOut 2, to compare"
exit_time exit2 2 15
say "R106: ExitTimeOut 0"
exit_time exit0 0 40

say ""
say "probe finished; the lines below say what the cleanup did"
