#!/bin/sh
# Host tests that need no camera and no mbedTLS (CI job "host-tests").
# Runs every target, then lists the failed ones. Usage: scripts/ci-host-tests.sh
set -u
cd "$(dirname "$0")/.." || exit 1

TESTS="test-config test-hub-idr test-hub-pool test-hub-hold test-fanqueue
test-clients test-stun test-srtp test-wt test-http-host test-persist-gate
test-hang-wd test-presync test-record-ring test-timelapse-prune
test-daynight-sun test-daynight-read test-fs-ref test-fs-rot test-roi
test-libimp-check test-stopgate test-auth test-http-sim"

LOGDIR=${LOGDIR:-ci-logs}
mkdir -p "$LOGDIR"
failed=""
for t in $TESTS; do
	if make -s "$t" >"$LOGDIR/$t.log" 2>&1; then
		echo "ok   $t"
	else
		echo "FAIL $t (tail of $LOGDIR/$t.log):"
		tail -n 30 "$LOGDIR/$t.log"
		failed="$failed $t"
	fi
done

if ! scripts/check-config-keys.sh >"$LOGDIR/check-config-keys.log" 2>&1; then
	cat "$LOGDIR/check-config-keys.log"
	failed="$failed check-config-keys"
fi

if [ -n "$failed" ]; then
	echo "failed:$failed"
	exit 1
fi
echo "all host tests passed"
