#!/bin/sh
# Compile (no link) the camera build for one PLATFORM with the host compiler
# against the vendored IMP headers: once with the defaults (vendor libimp) and
# once with OpenIMP and every optional feature. Catches build breaks in
# hal_ingenic.c and the #ifdef paths the host sim never compiles.
# Usage: scripts/ci-compile-check.sh <PLATFORM> [mbedtls-include-dir]
# Exit 1 on an error; warnings are printed (as GitHub annotations in CI).
set -u
cd "$(dirname "$0")/.." || exit 1

P=${1:?usage: $0 <PLATFORM> [mbedtls-include-dir]}
MBEDTLS_INC=${2:-}
LOGDIR=${LOGDIR:-ci-logs}
mkdir -p "$LOGDIR"

FULL=${FULL:-"USE_OPENIMP=1 USE_TLS=1 USE_WEBRTC=1 USE_WEBTORRENT=1 USE_SRT=1
USE_BACKCHANNEL=1 USE_BC_WS=1 USE_PLAY=1 USE_PLAY_OPUS=1 USE_STREAM_OPUS=1
USE_FAAC=1 USE_OSD_HINTING=1 USE_TRACE=1 OPUS_INC=/usr/include"}

# timps needs the faac_encoder_* API (faac 3.x); distributions ship 1.x
grep -qs faac_encoder_open /usr/include/faac.h || FULL=$(echo "$FULL" | sed 's/USE_FAAC=1//')

rc=0
for variant in default full; do
	log=$LOGDIR/compile-$P-$variant.log
	if [ "$variant" = full ]; then
		set -- $FULL
	else
		set --
	fi
	# compile only: LINK_DRV=true skips the link (no MIPS libimp here)
	if CPATH=$MBEDTLS_INC make -s target PLATFORM="$P" "$@" CROSS_COMPILE= \
		LINK_DRV=true USE_LTO=0 BIN="$LOGDIR/timpsd-$P" >"$log" 2>&1; then
		echo "ok   $P $variant"
	else
		echo "FAIL $P $variant"
		rc=1
	fi
	grep -E 'error|warning:' "$log" | while IFS= read -r l; do
		case $l in
			*warning:*) echo "::warning::$P $variant: $l" ;;
			*) echo "$l" ;;
		esac
	done
done
exit $rc
