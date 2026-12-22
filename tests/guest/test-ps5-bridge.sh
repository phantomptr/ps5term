#!/bin/sh
# PS5Term - the guest's `ps5` against the app's real bridge code, on the host.
# SPDX-License-Identifier: GPL-3.0-or-later
#
#   sh tests/guest/test-ps5-bridge.sh <ps5-script> <linux-bridge-test-binary>
#
# The binary is tests/terminal/test_linux_bridge.cpp built by tools/test-terminal.sh; its
# "serve" mode answers requests in a folder the way the app does while Linux runs.
set -eu
ps5=$1 server=$2
fail() { echo "FAIL: $*" >&2; exit 1; }
work=$(mktemp -d)
trap 'kill "$pid" 2>/dev/null || true; rm -rf "$work"' EXIT
mkdir "$work/bridge"
"$server" serve "$work/bridge" 20 &
pid=$!
export PS5TERM_BRIDGE="$work/bridge"
out=$(sh "$ps5" df -h /) || fail "df failed: $out"
echo "$out" | grep -q 'Mounted on' || fail "df output: $out"
# The command's own status and message come back.
if out=$(sh "$ps5" df /definitely/not/here 2>&1); then fail 'a missing path succeeded'; fi
echo "$out" | grep -q 'df: /definitely/not/here' || fail "df error: $out"
# Not on the list: refused, with the list.
if out=$(sh "$ps5" rm -rf /tmp/x 2>&1); then fail 'rm was accepted'; fi
echo "$out" | grep -q 'commands are:' || fail "refusal: $out"
# Quoting never reaches the app's shell: this is one argument to notify (which a host refuses).
if out=$(sh "$ps5" notify "x' ; df / ; echo '" 2>&1); then fail 'notify worked on a host'; fi
echo "$out" | grep -q 'Mounted on' && fail "injection ran df: $out"
sh "$ps5" 2>/dev/null && fail 'no arguments succeeded'
[ "$(ls "$work/bridge" | wc -l)" -eq 0 ] || fail "left files: $(ls "$work/bridge")"
# No app answering: a clear error, and nothing left behind.
kill "$pid"; wait "$pid" 2>/dev/null || true
unset PS5TERM_BRIDGE
if out=$(sh "$ps5" temps 2>&1); then fail 'worked without a shared folder'; fi
echo "$out" | grep -q 'not shared' || fail "no-folder message: $out"
echo 'PASS: ps5 from Linux: answers, statuses, refusal, quoting, cleanup'
