#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Boot xnu with /sbin/launchd as process 1: the root is the image that
# `forge image launchd` builds (Tests/images/launchd). The launch daemons in
# /System/Library/LaunchDaemons are started at boot:
#
#   org.graphyx.init         the old test init runs as an ordinary job
#   org.graphyx.job          ProgramArguments, EnvironmentVariables, umask
#   org.graphyx.keys         every L1 key read from inside a job
#   org.graphyx.reader       copies keys.out and keys.err to the console
#   org.graphyx.disabled     Disabled: never started
#   org.graphyx.throttle     exits 3 and is restarted under ThrottleInterval
#   org.graphyx.crash        crashes in a loop under KeepAlive and ThrottleInterval
#   org.graphyx.once         LaunchOnlyOnce with KeepAlive runs exactly once
#   org.graphyx.orphan       AbandonProcessGroup false: its child is killed
#   org.graphyx.orphan-abandon  AbandonProcessGroup true: its child survives
#   org.graphyx.stopped      stops itself: it has not ended, and goes on when continued
#   org.graphyx.stopped-peer  an orphan and a job that end meanwhile are reaped
#   org.graphyx.session     each job is a session and process group leader
#   org.graphyx.stdio       default stdout/stderr are /dev/null
#   org.graphyx.rootmissing  RootDirectory missing: setup failed at root
#   org.graphyx.rootexec     RootDirectory without the program: setup failed at exec
#   org.graphyx.workmissing  WorkingDirectory missing: setup failed at working
#   org.graphyx.loglink      output behind a link into a directory of root: failed at stdout
#   org.graphyx.stubborn     ignores SIGTERM; ExitTimeOut ends in SIGKILL
#   org.graphyx.stopper      checks kill(1, SIGTERM) is EPERM, then runs shutdown -h now
#   org.graphyx.xpc-*        clients of the XPC services in BundleClient.app
#                            (Tests/images/launchd/client/client.c); they start
#                            once mach-bad has measured launchd
#   org.graphyx.bundle.twin  xpc_main in an ordinary job, started by a message
#   org.graphyx.control      launchctl(1) as root and as an ordinary user, the agents
#                            of a user's domain, and hostile control clients
#                            (Tests/images/launchd/control/control.c); xpc-many
#                            starts it with launchctl kickstart
#   org.graphyx.demand       makes jobs and what starts them: sockets, paths, queues, times,
#                            mounts, other jobs, and a thousand at once
#                            (Tests/images/launchd/demand/demand.c)
#   org.graphyx.kernelmanagerd  tells the kernel that all drivers are there, and ends
#   org.graphyx.leave        jobs that are idle, clean and busy when they are ended
#                            (Tests/images/launchd/leave/leave.c)
#   org.graphyx.events-publisher   owns an event stream and fires at every subscription
#   org.graphyx.events-subscriber  started by an event; ends on it once and gets it again
#   org.graphyx.events-outsider    asks for a stream that is not its own
#   org.graphyx.events-dynamic     subscribes while it runs, with xpc_set_event
#                            (Tests/images/launchd/events/events.c)
#
# Then the same image starts again and restarts itself LAUNCHD_RESTARTS times, each time after
# up to four seconds, while its jobs run.
#
#   smoke-launchd.sh [x86_64|arm64]...      (both without an argument)
#
# BOOT_CPUS (1 without it) is the number of processors, LAUNCHD_RESTARTS (3 without it) how often
# the machine restarts; 0 leaves that part out.
set -euo pipefail

ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)
if [[ -n "${BOOT_BUILD_DIR:-}" ]]; then
	BUILD=$BOOT_BUILD_DIR
	mkdir -p "$BUILD"
else
	mkdir -p "$ROOT/build"
	BUILD=$(mktemp -d "$ROOT/build/boot-smoke-launchd.XXXXXX")
fi
export BOOT_BUILD_DIR=$BUILD
RESTARTS=${LAUNCHD_RESTARTS:-3}
# Those of Boot/run-xnu.sh and run-xnu-arm64.sh, for one word more.
declare -A boot_args=(
	[x86_64]='debug=0x4e serial=3 -v keepsyms=1'
	[arm64]='debug=0x14e serial=3 -v keepsyms=1 -noprogress ml-timeout-global-scale=20'
)

fail() {
	echo "smoke-launchd: $*" >&2
	exit 1
}

# show_log FILE LINE: what the log has after LINE, and its end, for whoever reads
# the failure: the log itself is gone with the machine that ran the test. The
# line that dyld causes at each start of a program is left out.
show_log() {
	local file=$1 line=$2
	{
		echo "smoke-launchd: ---- $file after line $line ----"
		tail -n "+$((line + 1))" "$file" | grep -avE '^shared_region: ' | head -n 40 || true
		echo "smoke-launchd: ---- the end of $file ----"
		grep -avE '^shared_region: ' "$file" | tail -n 40 || true
		echo "smoke-launchd: ----"
	} >&2
}

# show_like FILE REGEX: the lines that hold the longest plain word of the pattern.
show_like() {
	local file=$1 text word longest=''
	text=${2//\\./.}
	for word in ${text//[^[:alnum:]._-]/ }; do
		[[ ${#word} -le ${#longest} ]] || longest=$word
	done
	echo "smoke-launchd: ---- the lines with '$longest' ----" >&2
	grep -anF -- "$longest" "$file" | head -n 20 >&2 || true
}

# expect_in_order FILE REGEX...: each pattern matches a line after the match of
# the pattern before it.
expect_in_order() {
	local file=$1 prev=0 line want
	shift
	for want in "$@"; do
		line=$(grep -anE -- "$want" "$file" | head -n 1 | cut -d: -f1 || true)
		if [[ -z "$line" || "$line" -le "$prev" ]]; then
			show_like "$file" "$want"
			show_log "$file" "$prev"
			fail "the serial log lacks (or has out of order): $want"
		fi
		prev=$line
	done
}

# expect_absent FILE REGEX...: no line matches.
expect_absent() {
	local file=$1 want
	shift
	for want in "$@"; do
		if grep -aqE -- "$want" "$file"; then
			grep -anE -- "$want" "$file" | head -n 20 >&2 || true
			fail "the serial log has a line that must not appear: $want"
		fi
	done
}

# expect_count FILE REGEX COUNT: the pattern matches exactly COUNT lines.
expect_count() {
	local file=$1 want=$2 count=$3 have
	have=$(grep -acE -- "$want" "$file" || true)
	if [[ "$have" != "$count" ]]; then
		show_like "$file" "$want"
		fail "the serial log has $have lines matching ($want), wanted $count"
	fi
}

# expect_at_least FILE REGEX COUNT: the pattern matches at least COUNT lines.
expect_at_least() {
	local file=$1 want=$2 count=$3 have
	have=$(grep -acE -- "$want" "$file" || true)
	if [[ "$have" -lt "$count" ]]; then
		show_like "$file" "$want"
		fail "the serial log has $have lines matching ($want), wanted at least $count"
	fi
}

boot() {
	local arch=$1 collection run timeout
	local machine=(--smp "${BOOT_CPUS:-1}")
	case $arch in
	x86_64)
		collection=${XNU_KERNELCACHE:-$ROOT/build/xnu-boot/boot.kc}
		run="run-xnu.sh"
		timeout=1800
		;;
	arm64)
		collection=${XNU_ARM64_KERNELCACHE:-$ROOT/build/xnu-boot-arm64/boot.kc}
		run="run-xnu-arm64.sh"
		timeout=2100
		machine+=(--cpu cortex-a710)
		;;
	*) fail "$arch: not x86_64 or arm64" ;;
	esac
	local from out=$BUILD/launchd-$arch file
	from=$(dirname "$collection")
	for file in "$collection" "$from/launchd.img" "$from/launchd-trustcache.img"; do
		[[ -f "$file" ]] || fail "no $file"
	done
	bash "$ROOT/Boot/$run" \
		--kernel "$collection" \
		--ramdisk "$from/launchd.img" \
		--trustcache "$from/launchd-trustcache.img" \
		--out "$out" \
		--timeout "$timeout" \
		"${machine[@]}" \
		--until 'CPU halted'
	bash "$ROOT/Tests/boot/serial-text.sh" "$out/serial.log" >"$out/serial.txt"
	local log=$out/serial.txt

	# The stopper ends a test that stands still, and names what never ended.
	expect_absent "$log" '^job: stopper still waits for '

	# Boot, the old init job and the simple argument job. The old init's userland
	# programs are not in this image, however many it lists, so each exec fails
	# and the old init exits 44; launchd starts it and reports that exit status.
	expect_in_order "$log" \
		'^BSD root: md0,' \
		'^init: begin, process [0-9]+$' \
		'^init: ([0-9]+) of \1 programs failed$' \
		'^\[N\] launchd: org\.graphyx\.init: exited with status 44$'
	expect_in_order "$log" \
		'^job: ok argc=3 umask=022 env=merged$' \
		'^job: arg 2 \[two words\]$'

	# Each job is a session and process group leader of its own.
	expect_in_order "$log" \
		'^\[I\] launchd: org\.graphyx\.session: starting$' \
		'^\[I\] launchd: org\.graphyx\.session: started pid [0-9]+$' \
		'^job: session nofile=256$' \
		'^job: session sid=self pgrp=self$' \
		'^\[N\] launchd: org\.graphyx\.session: exited with status 0$'

	# Without StandardOutPath/StandardErrorPath, fds 1 and 2 are /dev/null.
	expect_in_order "$log" \
		'^\[I\] launchd: org\.graphyx\.stdio: starting$' \
		'^\[N\] launchd: org\.graphyx\.stdio: exited with status 0$'
	expect_absent "$log" 'stdio-leak'

	# Every L1 key, read inside the keys job and copied out by the reader.
	expect_in_order "$log" \
		'^reader: out-line: keys: pid=[0-9]+$' \
		'^reader: out-line: keys: uid=1001 gid=1001 egid=1001$' \
		'^reader: out-line: keys: groups=([0-9]+,)*1002(,[0-9]+)*$' \
		'^reader: out-line: keys: cwd=/private/tmp$' \
		'^reader: out-line: keys: umask=027$' \
		'^reader: out-line: keys: nice=5$' \
		'^reader: out-line: keys: nofile=20/40$' \
		'^reader: out-line: keys: argv0=/bin/launchd-job argc=2$' \
		'^reader: out-line: keys: env=merged second=two words path=/usr/bin:/bin:/usr/sbin:/sbin$' \
		'^reader: out-line: keys: stdin=stdin-hello$' \
		'^reader: out-line: keys: done$' \
		'^reader: err-line: keys: err-marker$'

	# A crash loop is restarted under KeepAlive and ThrottleInterval.
	expect_in_order "$log" \
		'^job: crash pid=[0-9]+$' \
		'^\[N\] launchd: org\.graphyx\.crash: exited on signal 11$' \
		'^\[N\] launchd: org\.graphyx\.crash: throttled for [0-9]+ ms$'
	expect_at_least "$log" '^\[I\] launchd: org\.graphyx\.crash: started pid [0-9]+$' 2
	expect_at_least "$log" '^\[I\] launchd: org\.graphyx\.throttle: started pid [0-9]+$' 2
	expect_in_order "$log" \
		'^job: fail argc=2 ' \
		'^\[N\] launchd: org\.graphyx\.throttle: throttled for [0-9]+ ms$'

	# LaunchOnlyOnce runs the job once even with KeepAlive.
	expect_in_order "$log" \
		'^\[I\] launchd: org\.graphyx\.once: starting$' \
		'^\[I\] launchd: org\.graphyx\.once: started pid [0-9]+$' \
		'^job: once argc=2 umask=022 env=\(unset\)$' \
		'^\[N\] launchd: org\.graphyx\.once: exited with status 0$'
	expect_count "$log" '^\[I\] launchd: org\.graphyx\.once: started pid [0-9]+$' 1
	expect_count "$log" '^job: once argc=2 ' 1

	# Unknown accounts reject the job before it can run. Plists load sorted by
	# name, so badgroup comes before baduser.
	expect_in_order "$log" \
		'^\[E\] launchd: org\.graphyx\.badgroup: GroupName ghostgroup: unknown group$' \
		'^\[E\] launchd: org\.graphyx\.baduser: UserName ghost: unknown user$'

	# Setup failures are reported at the step that failed and the job never runs.
	# The three jobs are independent, so their lines may appear in any order.
	expect_in_order "$log" '^\[E\] launchd: org\.graphyx\.rootmissing: setup failed at root: 2$'
	expect_in_order "$log" '^\[E\] launchd: org\.graphyx\.workmissing: setup failed at working: 2$'
	expect_in_order "$log" '^\[E\] launchd: org\.graphyx\.rootexec: setup failed at exec: 2$'
	# A job with a user is that user before its output is opened: a name in /private/tmp
	# for a file in a directory of root gets it nothing.
	expect_in_order "$log" '^\[E\] launchd: org\.graphyx\.loglink: setup failed at stdout: 13$'

	# Orphans: killed with the process group, or left alone.
	expect_in_order "$log" \
		'^job: orphan parent tag=abandon-true child=[0-9]+$' \
		'^orphan: survived tag=abandon-true pid=[0-9]+$'
	expect_in_order "$log" \
		'^job: orphan parent tag=abandon-false child=[0-9]+$'
	expect_absent "$log" '^orphan: survived tag=abandon-false '

	# A job that a signal stopped has not ended: launchd leaves it and its group alone, reaps
	# what ends meanwhile, and the job goes on when it is continued.
	expect_in_order "$log" \
		'^stopped: begin pid=[0-9]+$' \
		'^stopped-peer: orphan reaped while pid=[0-9]+ is stopped$' \
		'^stopped-peer: job reaped while pid=[0-9]+ is stopped$' \
		'^stopped: went on pid=[0-9]+$'
	expect_absent "$log" '^stopped-peer: FAIL' 'launchd: reap failed'

	# Disabled: never started.  A SIGTERM-ignoring job: SIGKILL after ExitTimeOut.
	expect_absent "$log" \
		'^\[I\] launchd: org\.graphyx\.disabled: starting' \
		'^job: disabled ' \
		'^job: rootmissing ' \
		'^job: workmissing ' \
		'^job: rootexec ' \
		'^job: refused ran' \
		'^reader: timeout' \
		'load ignored in state'
	expect_in_order "$log" \
		'^\[I\] launchd: org\.graphyx\.stubborn: started pid [0-9]+$' \
		'^job: stubborn pid=[0-9]+ ignoring SIGTERM$'

	# L2a: Mach bootstrap services. The echo service starts on its first
	# message, survives 100 lookups, restarts with a queued message after it
	# exits, refuses a check-in from a job that does not own it, answers
	# malformed and short messages without dying, absorbs 10,000 malformed
	# complex messages without growing its port count or memory, and restarts
	# after its job dies holding the receive right.
	expect_in_order "$log" '^mach-start: sent id=4101$'
	expect_in_order "$log" \
		'^mach-echo: got msg id=4101$' \
		'^mach-queue: sent id=4101$' \
		'^mach-queue: restart received queued message$'
	expect_count "$log" '^mach-echo: got msg id=4101$' 2
	expect_count "$log" '^mach-lookup: 100 lookups ok$' 1
	expect_in_order "$log" '^mach-wrong: check-in refused: '
	expect_in_order "$log" \
		'^mach-bad: bootstrap replied -303$' \
		'^mach-bad: bootstrap replied -304$' \
		'^mach-bad: sent 10000 malformed complex messages$' \
		'^mach-bad: launchd ports [0-9]+ -> [0-9]+$' \
		'^mach-bad: launchd memory [0-9]+ -> [0-9]+$' \
		'^mach-bad: launchd ports and memory stable$'
	expect_in_order "$log" \
		'^mach-die: died holding the port$' \
		'^mach-die: restart got msg id=4101$' \
		'^mach-die: client ok$'
	# A registered port answers look-ups, and a service port with a second name
	# returns to launchd with its queued message when the job exits.
	expect_in_order "$log" \
		'^mach-register: registered port answers$' \
		'^mach-register: exiting with a message queued$' \
		'^mach-register: restart got msg id=4101, names gone$'
	expect_absent "$log" \
		'^mach-echo: check-in failed' \
		'^mach-echo: receive failed' \
		'^mach-die: check-in failed' \
		'^mach-die: receive failed' \
		'^mach-wrong: check-in succeeded' \
		'^mach-bad: launchd grew' \
		'^mach-bad: task_for_pid failed' \
		'^mach-bad: sentinel failed' \
		'^mach-bad: malformed send [0-9]+ failed' \
		'^mach-register: .*FAIL$' \
		'^mach: timeout waiting' \
		'^mach-lookup: lookup [0-9]+ failed$'

	# L2b: XPC services. A client that finds something wrong prints a line that
	# ends in FAIL, and the stopper then ends the test at once.
	expect_absent "$log" \
		'^xpc-[a-z]+: .*; FAIL$' \
		'^\[N\] launchd: org\.graphyx\.bundle\.echo: did not exit on SIGTERM'

	# Two clients at one time, root and an ordinary user: each has an instance of
	# its own, with its ids and nothing else of it. A service that is killed,
	# crashes or ends before it reads is started again, and no message is lost.
	local who ids
	for who in root user; do
		case $who in
		root) ids='uid=0 gid=0 groups=[0-9,]*' ;;
		user) ids='uid=1001 gid=1001 groups=([0-9]+,)*1002(,[0-9]+)*' ;;
		esac
		expect_in_order "$log" \
			"^xpc-$who: client [0-9]+ has a reply of its service [0-9]+\$" \
			"^xpc-$who: the service has the client's ids: $ids\$" \
			"^xpc-$who: the service's environment is its own:.* XPC_SERVICE_NAME( |\$)" \
			"^xpc-$who: the service's audit session is new: -?[0-9]+, the client's -?[0-9]+\$" \
			"^xpc-$who: restarts: pids [0-9]+ [0-9]+ [0-9]+ [0-9]+, 3 interruptions, no message lost\$" \
			"^xpc-$who: service [0-9]+ has only its client's 2 connections, the other client has [0-9]+\$" \
			"^xpc-watch: the service of the $who client ended with it\$"
	done

	# Nobody else reaches these services, by name, by pid or by the bundle's path.
	expect_in_order "$log" \
		'^xpc-watch: no look-up finds the service of another client$' \
		"^xpc-watch: the path of another program's bundle is refused\$" \
		'^xpc-(root|user): service [0-9]+ has only '
	expect_count "$log" \
		'^\[E\] launchd: org\.graphyx\.bundle\.echo: setup failed at bundle: [0-9]+ \(.+\)$' 1

	# Every bad bundle: one line of launchd, and an invalid connection.
	local bad why
	for bad in \
		"wrong-id:22 \(CFBundleIdentifier is not the service's name\)" \
		'link:62 \(a symbolic link\)' \
		'open:13 \(writable by group or others\)' \
		'damaged:22 \(expected tag\)' \
		'system:45 \(ServiceType User and System are not supported yet\)'; do
		why=${bad#*:}
		bad=${bad%%:*}
		expect_in_order "$log" \
			"^\[E\] launchd: org\.graphyx\.bundle\.$bad: setup failed at bundle: $why\$" \
			"^xpc-bad: org\.graphyx\.bundle\.$bad is refused for good\$"
		expect_count "$log" "launchd: org\.graphyx\.bundle\.$bad: setup failed at " 1
	done

	# A private name that is also the system's, xpc_main in an ordinary job, and the
	# interruption of its clients when that job is started again.
	expect_in_order "$log" \
		'^xpc-twin: a job named as its Mach service serves with xpc_main$' \
		"^xpc-twin: JoinExistingSession: the service is in the client's session\$" \
		"^xpc-twin: a plain look-up finds the private name, a privileged one the system's\$" \
		'^xpc-twin: a restart of the job interrupts its clients once: pids [0-9]+ [0-9]+$' \
		'^xpc-twin: a private service that exits is started again: pids [0-9]+ [0-9]+$'

	# exec makes another client of a process. xpc_main never runs unnamed.
	expect_in_order "$log" \
		'^xpc-exec: exec: a new domain with service [0-9]+, and [0-9]+ ended$'
	expect_in_order "$log" \
		'^xpc-hand: XPC_SERVICE_NAME of a job is its label$' \
		'^xpc-hand: a forked child has its own name for the bootstrap port$' \
		'^xpc-hand: xpc_main without a name: aborted after \[.+\]$' \
		'^xpc-hand: xpc_main with the name of others: aborted after \[.+\]$'

	# 200 clients leave nothing behind in launchd.
	expect_in_order "$log" \
		'^xpc-many: launchd after 200 clients: ports [0-9]+ -> [0-9]+, memory [0-9]+ -> [0-9]+$' \
		"^xpc-many: launchd's ports and memory are back\$" \
		'^xpc-many: times: look-up [0-9]+ us, first message with start [0-9]+ us, round trip [0-9]+ us$' \
		'^job: stopper running shutdown -h now$'
	expect_at_least "$log" \
		'^\[N\] launchd: org\.graphyx\.bundle\.echo: exited on signal 15$' 200
	echo "smoke-launchd: $arch: $(grep -aE '^xpc-many: times: ' "$log")"

	# launchctl, the domains of a user, and clients that mean harm.
	expect_in_order "$log" \
		"^xpc-many: launchd's ports and memory are back\$" \
		'^control: an agent runs as its user, in its own domain$' \
		"^control: kickstart -k replaced [0-9]+ by [0-9]+, with the domain's variable\$" \
		'^control: a setting is on the disk, and one that cannot be is said to be lost$' \
		"^control: the variables of a user's job reach no program of root\$" \
		'^control: an agent gets no more processes than a user may have$' \
		'^control: a set-up that is killed is a failure$' \
		'^control: every command answers$' \
		'^control: an ordinary user changes its own domains and no others$' \
		'^control: a job goes with its process, and its end is told$' \
		'^control: launchd after 10000 bad requests, [0-9]+ unread answers and [0-9]+ dead clients: ' \
		'^control: launchd sends nothing to a port that came as a send right$' \
		'^control: the kernel ends a client that names a semaphore or a timer, and launchd lives$' \
		'^control: a right that cannot be sent on is refused$' \
		'^control: times: launchctl print system [0-9]+ us$' \
		'^control: a domain ends with its agents$' \
		'^job: stopper running shutdown -h now$'
	expect_absent "$log" '^control: .*FAIL'
	echo "smoke-launchd: $arch: $(grep -aE '^control: launchd after ' "$log")"
	echo "smoke-launchd: $arch: $(grep -aE '^control: times: ' "$log")"

	# What starts a job. A check that finds something wrong prints a line with FAIL.
	expect_in_order "$log" \
		'^control: a domain ends with its agents$' \
		'^demand: a socket waits for its job, outlives it, and starts it again: pids [0-9]+ [0-9]+$' \
		'^demand: a watched path starts its job when it is made, written, replaced and moved away$' \
		'^demand: a queue runs its job until it is empty: 3 runs for 3 files$' \
		'^demand: StartInterval 2: the fourth start came [0-9]+ ms after the first$' \
		'^demand: an XPC activity starts its job when it is due, once, and runs in a process that is none$' \
		'^demand: StartCalendarInterval: at its time, once after a jump of the clock, and again after one back$' \
		'^demand: KeepAlive: Crashed, PathState and OtherJobEnabled hold and end; a mount starts a job$' \
		'^demand: launchd after 1000 jobs, twice: ports [0-9]+ -> [0-9]+, memory [0-9]+ -> [0-9]+$' \
		'^job: stopper running shutdown -h now$'
	expect_absent "$log" '^demand: .*FAIL'
	grep -aE '^demand: (times|launchd after)' "$log" | while read -r want; do
		echo "smoke-launchd: $arch: $want"
	done

	# How jobs end. A check that finds something wrong prints a line with FAIL.
	expect_in_order "$log" \
		'^demand: launchd after 1000 jobs, twice: ' \
		'^leave: an idle job ends after TimeOut, and the next message starts it: pids [0-9]+ [0-9]+, ' \
		'^leave: a clean job is ended at once: pids [0-9]+ [0-9]+$' \
		'^leave: a busy job finishes its work first: pids [0-9]+ [0-9]+$' \
		'^leave: an ordinary user ends the machine with none of 4 programs$' \
		'^job: stopper running shutdown -h now$'
	expect_absent "$log" '^leave: .*FAIL'
	expect_count "$log" '^leave: busy: [0-9]+ has finished its work after SIGTERM$' 2

	# Event streams. The publisher hears of the subscription of a property list before the
	# barrier and of the one of xpc_set_event before or after it, and fires once at each. The
	# event starts the subscriber, whose first run ends in the handler: the event comes again.
	expect_in_order "$log" \
		'^events: publisher add token=[0-9]+ uid=0 key=boot$' \
		'^events: publisher barrier$' \
		'^events: publisher fired rc=0$' \
		'^events: subscriber got name=boot number=42 text=hello start=1$' \
		'^\[N\] launchd: org\.graphyx\.events-subscriber: exited with status 0$' \
		'^events: subscriber got name=boot number=42 text=hello start=2$' \
		'^events: subscriber handled$'
	expect_in_order "$log" \
		'^events: publisher barrier$' \
		'^events: publisher fire of unknown token rc=3$'
	expect_in_order "$log" \
		'^events: publisher add token=[0-9]+ uid=0 key=late$' \
		'^events: dynamic got name=late number=42 text=hello start=1$'
	expect_in_order "$log" '^events: outsider refused error=1$'
	expect_count "$log" '^events: publisher add ' 2
	expect_count "$log" '^events: publisher fired rc=0$' 2
	expect_count "$log" '^events: subscriber got ' 2
	expect_count "$log" '^events: dynamic got ' 1
	expect_count "$log" '^\[I\] launchd: org\.graphyx\.events-subscriber: started pid [0-9]+$' 2
	expect_absent "$log" '^events: .*FAIL' '^events: publisher fired rc=[1-9]'

	# Shutdown: xnu refuses kill(1, SIGTERM) even for root, so shutdown(8) asks launchd. The job
	# that ignores SIGTERM is killed after its ExitTimeOut, the busy one finishes its work, and
	# no job starts any more. The kernel writes its last line when launchd has let it.
	expect_in_order "$log" \
		'^job: stopper kill\(1, SIGTERM\) failed with EPERM$' \
		'^job: stopper running shutdown -h now$' \
		'^\[N\] launchd: shutdown: users$' \
		'^\[N\] launchd: shutdown: services$' \
		'^\[N\] launchd: org\.graphyx\.stubborn: did not exit on SIGTERM; sending SIGKILL$' \
		'^\[N\] launchd: org\.graphyx\.stubborn: exited on signal 9$' \
		'^\[N\] launchd: shutdown: rest$' \
		'^\[N\] launchd: shutdown: disks$' \
		'^\[N\] launchd: shutdown: kernel$' \
		'CPU halted$'
	expect_absent "$log" "${shutdown_faults[@]}" \
		'job: stopper kill\(1, SIGTERM\) did not fail with EPERM' \
		'job: stopper has no '
	local down last
	down=$(grep -an 'launchd: shutdown: services$' "$log" | cut -d: -f1)
	last=$(grep -anE 'launchd: .*: started pid [0-9]+$' "$log" | tail -n 1 | cut -d: -f1)
	[[ "$last" -lt "$down" ]] || fail "a job was started during the shutdown"
	echo "smoke-launchd: $arch: launchd ran the daemons and the XPC services, and halted"
	[[ "$RESTARTS" -eq 0 ]] || restarts "$arch" "$run" "$from" "$collection" "${machine[@]}"
}

# What no shutdown may leave in the log.
shutdown_faults=(
	'initproc exited'
	'^panic\('
	'launchd: shutdown: .*(hangs|nonsense|stays mounted|not all|no time|cannot|refused|do not end|data may be lost)'
	'launchd: shutdown: over'
)

# restarts ARCH RUN FROM COLLECTION MACHINE...: the machine starts, restarts in the middle of
# things, and starts again.
restarts() {
	local arch=$1 run=$2 from=$3 collection=$4 out=$BUILD/launchd-$1-restarts log state
	shift 4
	bash "$ROOT/Boot/$run" \
		--kernel "$collection" \
		--ramdisk "$from/launchd.img" \
		--trustcache "$from/launchd-trustcache.img" \
		--boot-args "${boot_args[$arch]} launchd-restarts=1" \
		--out "$out" \
		--timeout $((300 + RESTARTS * 240)) \
		"$@" \
		--until 'BSD root: md0,' --restarts "$RESTARTS"
	log=$out/serial.txt
	bash "$ROOT/Tests/boot/serial-text.sh" "$out/serial.log" >"$log"
	for state in users services rest disks kernel; do
		expect_count "$log" "launchd: shutdown: $state\$" "$RESTARTS"
	done
	expect_count "$log" 'MACH Reboot$' "$RESTARTS"
	expect_absent "$log" "${shutdown_faults[@]}" 'job: stopper has no '
	echo "smoke-launchd: $arch: the machine restarted $RESTARTS times"
}

[[ $# -gt 0 ]] || set -- x86_64 arm64
for arch in "$@"; do
	boot "$arch"
done
