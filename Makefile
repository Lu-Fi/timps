# timps (Tiny IMP Streamer) - minimal RTSP + fMP4 streamer for Ingenic SoCs
#
# Cross build for the camera (default). The Ingenic SoC is a MIPS target with
# musl libc - NOT the host x86 environment - so a cross toolchain is required:
#
#   make PLATFORM=T31 CROSS_COMPILE=mipsel-linux- IMP_INC=/path/to/ingenic-headers/T31/1.1.6/en
#
# Host test build with the simulation backend (no hardware, feeds files):
#
#   make sim
#
# SIM_CFLAGS: extra flags for the sim build ONLY (never the target). The
# day/night replay harness (scripts/dn-replay.py) uses it to compress time -
# see MS_CLOCK_SCALE in src/util.h - and to override DN_* constants:
#
#   make sim SIM_CFLAGS="-DMS_CLOCK_SCALE=30"
#
# Supported PLATFORM values: T10 T20 T21 T23 T30 T31 T40 T41 C100
#
# Small-RAM targets (e.g. T10, 64 MB): the memory footprint can be tuned via
# CFLAGS defines, e.g.
#   CFLAGS += -DMS_AU_BUF_MAX=524288 -DMS_JPEG_BUF_MAX=262144 \
#             -DMS_RTSP_QCAP=32 -DMS_MP4_QCAP=32 \
#             -DRTSP_MAX_CLIENTS=4 -DHTTP_MAX_CLIENTS=4
# (AU/JPEG buffers already auto-scale with the configured resolution.)

CROSS_COMPILE ?= mipsel-linux-
PLATFORM      ?= T31
IMP_LIB       ?=            # directory containing libimp.a/.so (adds -L)
SYSROOT       ?=            # optional --sysroot for the cross toolchain
USE_FAAC      ?= 0          # 1 = software AAC audio via libfaac (browser audio)
USE_OPENIMP   ?= 0          # 1 = built against OpenIMP (open libimp) instead of the vendor libimp: isp_caps.h/
                            #     enc_caps.h advertise what the open stack really does. Default off = byte-identical build.
USE_CONTROL   ?= 1          # live control endpoint (/control); optional, on by default (0 = off)
USE_DAYNIGHT  ?= 1          # native automatic day/night detection thread; on by default (0 = off)
USE_RECORD    ?= 1          # local SD recording (fMP4 segments + /control clips); on by default (0 = off, saves ~11KB)
USE_TIMELAPSE ?= 1          # native timelapse (periodic JPEG shots to SD); on by default (0 = off, saves ~4KB)
USE_TLS       ?= 0          # 1 = HTTPS + RTSPS via mbedTLS (needs -lmbedtls...); off unless the lib is present
USE_SRT       ?= 0          # 1 = MPEG-TS over SRT output via libsrt; off unless the lib is present
USE_BACKCHANNEL ?= 0        # 1 = ONVIF audio backchannel (client->speaker via native IMP_AO); G.711 pure-C
USE_BC_AAC    ?= 0          # 1 = also decode AAC backchannel (needs libhelix-aac); implies USE_BACKCHANNEL
HELIXLIB      ?= -lhelix-aac # link flag for the helix AAC decoder (USE_BC_AAC)
HELIX_INC     ?=            # optional -I dir for aacdec.h/aaccommon.h (USE_BC_AAC)
USE_BC_WS     ?= 0          # 1 = browser-microphone backchannel over a WebSocket at /talk on
                            #     the http port (RFC 6455 framing + G.711 mu-law in, decoded
                            #     by the g711.c the backchannel already builds; no new library).
                            #     Implies USE_BACKCHANNEL + USE_CONTROL. USE_TLS is optional:
                            #     without it only audio.talk_ws=2 (plain ws://) is usable.
USE_WEBRTC    ?= 0          # 1 = optional WHEP endpoint at /webrtc/whep: ICE-lite responder
                            #     + DTLS (mbedTLS, needs MBEDTLS_SSL_DTLS_SRTP - buildroot
                            #     BR2_PACKAGE_MBEDTLS_DTLS_SRTP) + SRTP, sending H264 video
                            #     plus - only when audio.codec is pcmu/pcma - G.711 audio
                            #     (no Opus, no AAC, no NACK/FEC, no congestion control).
                            #     Implies USE_TLS (the DTLS/crypto machinery) and USE_CONTROL
                            #     (the route reuses the ?token= auth path).
                            #     Gated at runtime by webrtc.enabled in timps.conf (default 0).
USE_WEBTORRENT ?= 0         # 1 = remote viewing through public WebTorrent trackers (wss://),
                            #     wire-compatible with raptor's rwd and viewer.thingino.com:
                            #     TLS + WebSocket client, signed SDP relay, STUN srflx + hole
                            #     punch. Implies USE_WEBRTC. Needs the CA bundle at
                            #     /etc/ssl/certs/ca-certificates.crt unless tls_verify=0.
                            #     Gated at runtime by webtorrent.enabled (default 0).
USE_PLAY      ?= 0          # 1 = /run/timps/audio_out play-FIFO queue (system sounds via native IMP_AO); WAV + raw PCM16
USE_PLAY_OPUS ?= 0          # 1 = also decode Ogg-Opus in the play queue (needs opusfile); implies USE_PLAY
OPUSLIB       ?= -lopusfile -lopus -logg  # link flags for opusfile (USE_PLAY_OPUS)
OPUS_INC      ?=            # optional -I dir for <opus/opus.h> / <opus/opusfile.h> (USE_PLAY_OPUS / USE_STREAM_OPUS)
USE_STREAM_OPUS ?= 0        # 1 = offer Opus as an RTSP/RTP streaming audio codec (RFC 7587);
                            #     needs the bare libopus (encoder), NOT opusfile. Independent of
                            #     USE_PLAY_OPUS (local .opus playback). Default off = no opus stream
                            #     code compiled in and "opus" is not an accepted audio.codec value.
OPUS_ENC_LIB  ?= -lopus     # link flag for the libopus encoder (USE_STREAM_OPUS)
# The implications below use `override`: a plain := is ignored for a variable
# given on the make command line, which is how thingino passes every USE_*.
USE_OSD_HINTING ?= 0        # 1 = compile in the opt-in geometric OSD-text autohinter
                            #     (autohint_glyph() and friends in src/hal/msttf.c).
                            #     Still gated at runtime by the osd.hinting config key
                            #     either way; default off = measured ~2.1KB smaller
                            #     .text (T31/GCC 16.1.0/-Os) and osd.hinting=1 in
                            #     timps.conf is accepted but a no-op.
USE_TRACE     ?= 0          # 1 = compile in src/trace.c, the opt-in send-pipeline
                            #     latency instrumentation (see src/trace.h). DEVELOPER
                            #     TOOL, not for production camera images: default off
                            #     means trace.c is not even compiled, ms_trace_on()
                            #     etc. become static-false inline stubs the compiler
                            #     dead-code-eliminates at -Os, and general.trace(_ms)
                            #     in timps.conf are accepted but a no-op - exactly the
                            #     USE_OSD_HINTING pattern above. Still not a menuconfig
                            #     option either way; turn it on with
                            #     `make USE_TRACE=1 ...` for a debug build only.
USE_LTO       ?= 1          # 1 = link-time optimisation (-flto on compile and link): whole-program
                            #     inlining and dead-code removal, ~6 % smaller timpsd. 0 = per-file build.
HOSTCC        ?= cc

# Vendored Ingenic IMP headers (from gtxaspec/ingenic-headers) live under
# ./include/<SoC>/<ver>/<lang>. Pick the matching set per platform, like the
# original prudynt Makefile did. Override IMP_INC to use your own headers.
INC_ROOT ?= ./include
ifeq ($(PLATFORM),T31)
IMP_INC ?= $(INC_ROOT)/T31/1.1.6/en
else ifeq ($(PLATFORM),C100)
IMP_INC ?= $(INC_ROOT)/C100/2.1.0/en
else ifeq ($(PLATFORM),T21)
IMP_INC ?= $(INC_ROOT)/T21/1.0.33/zh
# P-08: smaller-RAM/older-generation SoC - halve the per-queue byte backstop
# (default 2 MB -> 1 MB) so 8 HTTP + 8 RTSP + 8 SRT all-stalled worst case is
# ~24 MB instead of ~48 MB. Lower bitrates on these boards fit comfortably.
PLATFORM_CFLAGS += -DFQ_MAX_BYTES=1048576
else ifeq ($(PLATFORM),T23)
# MUST be 1.1.2+ to match the libimp thingino ships for T23 (SDK 1.3.0, see
# ingenic-lib.mk). The 1.1.0 header lacks the trailing 'fcrop' member of
# IMPFSChnAttr (added in 1.1.2); building with it makes the struct 20 bytes
# short, libimp 1.3.0 then reads stack garbage as the frame-crop and the
# framesource silently delivers NO frames (encoder PollingStream times out
# forever). fs_create() has a compile-time tripwire against this.
IMP_INC ?= $(INC_ROOT)/T23/1.3.0/en
# Access-unit assembly buffer: 2 MiB + 64 KiB instead of the 1 MiB default. A
# 1080p T23 IDR legitimately exceeds 1 MiB (classic controller is quality-led;
# OpenIMP's bitstream window is 2 MiB and the encoder hands out anything below
# it as valid), and a dropped IDR costs a whole GOP of unwatchable stream. The
# extra 64 KiB covers the 4 start-code bytes added per pack. Pool memory is
# demand-driven with one recycled big buffer per source, so the real cost is
# about +1 MB after the first large IDR.
PLATFORM_CFLAGS += -DMS_AU_BUF_MAX=2162688
else ifeq ($(PLATFORM),T30)
IMP_INC ?= $(INC_ROOT)/T30/1.0.5/zh
else ifeq ($(PLATFORM),T40)
# MUST match the libimp thingino ships for T40 (SDK 1.3.1, see ingenic-lib.mk
# and build.sh get_ingenic_lib_src). The 1.2.0 header lacks the trailing
# 'isVI' member of IMPEncoderStream that 1.3.1 added, so IMP_Encoder_GetStream
# writes one word past the caller's struct on every frame - same class of
# silent ABI mismatch as the T23 fcrop note above. video_thread() has a
# compile-time tripwire against this.
IMP_INC ?= $(INC_ROOT)/T40/1.3.1/en
else ifeq ($(PLATFORM),T41)
# 1.2.6 = the libimp thingino ships for T41 (1.2.0 is layout-compatible for
# everything timps uses, but keep header and lib on the same version).
IMP_INC ?= $(INC_ROOT)/T41/1.2.6/en
else ifeq ($(PLATFORM),T32)
IMP_INC ?= $(INC_ROOT)/T32/2.2.0/en
else ifeq ($(PLATFORM),T33)
IMP_INC ?= $(INC_ROOT)/T33/2.0.2.1/en
else ifeq ($(PLATFORM),T20)
IMP_INC ?= $(INC_ROOT)/T20/3.12.0/zh
PLATFORM_CFLAGS += -DFQ_MAX_BYTES=1048576   # P-08: see T21 note above
else ifeq ($(PLATFORM),T10)
IMP_INC ?= $(INC_ROOT)/T20/3.12.0/zh
PLATFORM_CFLAGS += -DFQ_MAX_BYTES=1048576   # P-08: see T21 note above
else ifeq ($(origin IMP_INC),undefined)
$(error unknown PLATFORM '$(PLATFORM)' (T10 T20 T21 T23 T30 T31 T32 T33 T40 T41 C100); it would silently use the T31 headers)
endif

CC  := $(CROSS_COMPILE)gcc
CXX := $(CROSS_COMPILE)g++
BIN := timpsd

# Appended in the recipes, not to CFLAGS/LDFLAGS: thingino passes both on the
# command line. No archive of our own objects is built, so plain ar is never
# fed LTO bytecode.
LTO_FLAGS := $(if $(filter 1,$(USE_LTO)),-flto=auto)

# SRT (libsrt) is C++: compile the C sources to .o with gcc (correct C), then
# LINK the final binary with g++. A single gcc pass left libstdc++.so.6
# dynamic (-Bstatic / -l:libstdc++.a both did), and a single g++ pass
# mis-compiled the C as C++. Non-SRT builds link with gcc.
# The C++ runtime is linked statically: timpsd is its only user on a timps
# image, and the shared libstdc++.so is 2130 KB against a 5 MB rootfs.
ifeq ($(USE_SRT),1)
LINK_DRV := $(CXX)
CXXRT_LDFLAGS := -static-libstdc++ -static-libgcc
else
LINK_DRV := $(CC)
CXXRT_LDFLAGS :=
endif

BASE := src/util.c src/log.c src/config.c src/frame.c src/fanqueue.c src/net.c \
        src/hub.c src/clients.c src/md5.c src/auth.c src/codec/nal.c src/codec/vparam.c src/codec/aac.c src/codec/g711.c \
        src/rtsp/rtp.c src/rtsp/rtsp.c src/mp4/fmp4.c src/mp4/httpd.c src/record.c src/timelapse.c src/srt.c src/main.c \
        $(if $(filter 1,$(USE_TRACE)),src/trace.c)

TARGET_SRC := $(BASE) src/hal/osd_text.c src/hal/msttf.c src/hal/osd_vars.c src/hal/hal_ingenic.c src/hal/libimp_check.c \
              src/hal/imp_osd.c src/hal/imp_motion.c src/control.c src/events.c src/daynight.c src/testpattern.c
SIM_SRC    := $(BASE) src/hal/osd_text.c src/hal/hal_sim.c src/hal/libimp_check.c src/hal/imp_motion.c src/control.c src/events.c src/daynight.c src/testpattern.c

# full target source list (+ optional tls.c) and the .o names (unique basenames)
# for the compile-then-link two-step
# USE_BC_AAC implies the backchannel feature; USE_PLAY_OPUS implies the play queue
ifeq ($(USE_BC_AAC),1)
override USE_BACKCHANNEL := 1
endif
ifeq ($(USE_PLAY_OPUS),1)
override USE_PLAY := 1
endif
# USE_BC_WS implies the backchannel (it feeds bc_feed_pcm) AND the control
# endpoint: a browser's WebSocket constructor cannot set request headers, so
# the ONLY credential it can present is the per-boot ?token=, and the whole
# token path (http_header/http_check_token/http_cors and the tok_ok that
# unlocks the global auth gate) is compiled only under USE_CONTROL. Without it
# /talk still builds but 401s every browser on a camera that has credentials.
#
# TLS is NOT required to build this: ws.c terminates nothing itself (httpd.c
# hands it an already-terminated connection, or a NULL tls handle for a plain
# socket) and every mbedTLS-facing line in it is behind #ifdef USE_TLS, so a
# USE_TLS=0 build links cleanly. What such a build cannot offer is the strict
# audio.talk_ws=1 mode, which requires a TLS listener; only audio.talk_ws=2
# (plain ws:// accepted) does anything there, and the browser then needs a
# secure-context override to reach its microphone at all. httpd_start() warns
# about the unsatisfiable combination at boot.
ifeq ($(USE_BC_WS),1)
override USE_BACKCHANNEL := 1
override USE_CONTROL     := 1
endif
# USE_WEBRTC implies TLS (the DTLS handshake, the X.509 parse and the SHA-256
# fingerprint all come from the same mbedTLS the HTTPS listener links) and the
# control endpoint (the WHEP route rides the ?token= unlock and the CORS
# reflection that are only compiled under USE_CONTROL - a browser fetch() has
# no other credential to offer a camera that has one configured).
# USE_WEBTORRENT is a WebRTC answerer with a different signalling path
ifeq ($(USE_WEBTORRENT),1)
override USE_WEBRTC  := 1
endif
ifeq ($(USE_WEBRTC),1)
override USE_TLS     := 1
override USE_CONTROL := 1
endif
# speaker.c (native IMP_AO owner) + the shared resampler are pulled in whenever
# either audio-output producer is built.
USE_AUDIO_OUT :=
ifeq ($(USE_BACKCHANNEL),1)
USE_AUDIO_OUT := 1
endif
ifeq ($(USE_PLAY),1)
USE_AUDIO_OUT := 1
endif
# src/sha1.c is wanted by BOTH the WebSocket accept key (USE_BC_WS) and the
# STUN MESSAGE-INTEGRITY HMAC and the SRTP auth tag (USE_WEBRTC). Listing it under each flag puts
# sha1.o on the link line twice when both are on - a multiple-definition
# error, not a harmless duplicate - so the webrtc group only adds it when
# USE_BC_WS has not already. Written this way round rather than as one shared
# variable so the existing USE_BC_WS file ORDER is untouched: the link order
# decides the binary layout, and a build that gains no feature must not
# change a byte.
WEBRTC_SHA1 := $(if $(filter 1,$(USE_BC_WS)),,src/sha1.c)
TARGET_ALLSRC := $(TARGET_SRC) $(if $(filter 1,$(USE_TLS)),src/tls.c) \
                 $(if $(filter 1,$(USE_BACKCHANNEL)),src/rtsp/backchannel.c) \
                 $(if $(filter 1,$(USE_BC_WS)),src/ws.c src/sha1.c src/rtsp/talk_ws.c) \
                 $(if $(filter 1,$(USE_WEBRTC)),$(WEBRTC_SHA1) src/webrtc/stun.c src/webrtc/srtp.c src/webrtc/dtls.c src/webrtc/webrtc.c) \
                 $(if $(filter 1,$(USE_WEBTORRENT)),src/webtorrent/wt.c src/webtorrent/wt_ws.c src/webtorrent/wt_proto.c) \
                 $(if $(filter 1,$(USE_AUDIO_OUT)),src/rtsp/speaker.c src/codec/resample.c)
TARGET_OBJS   := $(notdir $(TARGET_ALLSRC:.c=.o))

# --- Build hardening (M14) --------------------------------------------------
# Compiler/linker defense-in-depth for the root-running network daemon. All of
# it flows through two central switches so a stubborn target toolchain can dial
# it back without touching the recipes:
#
#   HARDEN=0    turn off ALL compiler hardening (bare build)
#   FORTIFY=0   keep the rest but drop only _FORTIFY_SOURCE
#
# Notes on the individual flags:
#   * -D_FORTIFY_SOURCE=2 needs an optimising build to do anything; we compile
#     with -Os here, so it is effective. It also needs libc _*_chk wrappers -
#     glibc/musl have them, uClibc's are incomplete (see build.sh), hence the
#     FORTIFY switch.
#   * -fstack-protector-strong needs libssp in the toolchain. The host and the
#     thingino musl toolchain have it; the thingino uClibc toolchain is built
#     --disable-libssp, so SSP_CFLAGS probes a link first.
#   * -Wl,-z,relro -Wl,-z,now (full RELRO) and -Wl,-z,noexecstack (NX stack)
#     are linker-only and safe with -no-pie under both libcs.
#
# build.sh drives the MIPS cross build and passes its own CFLAGS/LDFLAGS (which
# override the defaults below), so it carries an equivalent, libc-aware copy of
# this logic. thingino's package/timps/timps.mk passes its own CFLAGS/LDFLAGS
# too and gets none of this - only what buildroot's TARGET_CFLAGS/LDFLAGS carry.
# These defaults cover `make sim` and any direct `make target`.
HARDEN  ?= 1
FORTIFY ?= 1

ifeq ($(HARDEN),1)
# only where the toolchain links it (the thingino uClibc one has no libssp)
SSP_CC     := $(if $(filter all target,$(or $(MAKECMDGOALS),all)),$(CC),$(HOSTCC))
SSP_CFLAGS := $(shell printf 'void f(char *p){p[0]=0;}int main(void){char b[64];f(b);return b[1];}' | \
              $(SSP_CC) -fstack-protector-strong -x c - -o /dev/null 2>/dev/null && echo -fstack-protector-strong)
HARDEN_CFLAGS  := $(SSP_CFLAGS) $(if $(filter 1,$(FORTIFY)),-D_FORTIFY_SOURCE=2)
HARDEN_LDFLAGS := -Wl,-z,relro -Wl,-z,now -Wl,-z,noexecstack
else
HARDEN_CFLAGS  :=
HARDEN_LDFLAGS := -Wl,-z,noexecstack
endif

# -Os + gc-sections keeps the binary small; static libimp for a single dropin.
CFLAGS  ?= -std=c11 -D_GNU_SOURCE -Os -Wall -Wextra -Wno-unused-parameter -Wno-misleading-indentation \
           -Wno-stringop-truncation -ffunction-sections -fdata-sections $(HARDEN_CFLAGS)
LDFLAGS ?= -Wl,--gc-sections $(HARDEN_LDFLAGS)
LIBS    ?= -lpthread -lrt -lm

# Version baked into the binary (timps -h / startup log). git-describe for local
# builds; the buildroot package overrides it with VERSION=$(TIMPS_VERSION).
VERSION ?= $(shell git describe --tags --always --dirty 2>/dev/null || echo 0.1.0)

# vendor libs: static drop-in by default (adjust to your SDK: alog/sysutils/muslshim)
IMPLIBS ?= -l:libimp.a -l:libalog.a -l:libsysutils.a

# software AAC (libfaac) link flag: static archive by default for a single
# self-contained drop-in; override to shared (e.g. FAACLIB=-lfaac) when building
# against a distro/buildroot that only ships libfaac.so.
FAACLIB ?= -l:libfaac.a

.PHONY: all target sim clean strip test-auth test-clients test-config test-fmp4 test-fanqueue test-hub-pool test-hub-idr test-stun test-srtp test-wt test-wt-e2e test-wt-talk sim-wt test-daynight-sun test-daynight-read test-timelapse-prune test-record-ring test-fs-rot test-fs-ref test-libimp-check test-stopgate test-presync test-dn-replay test-hub-hold test-roi

all: target

target:
	@test -f "$(IMP_INC)/imp/imp_isp.h" || { echo "error: IMP headers not found: $(IMP_INC)/imp/imp_isp.h (empty include/ submodule? run 'git submodule update --init' or set IMP_INC); the compiler would fall back to the sysroot's headers" >&2; exit 1; }
	$(CC) $(CFLAGS) $(LTO_FLAGS) $(if $(SYSROOT),--sysroot=$(SYSROOT)) \
	  $(if $(filter 1,$(USE_FAAC)),-DUSE_FAAC) \
	  $(if $(filter 1,$(USE_OPENIMP)),-DUSE_OPENIMP) \
	  $(if $(filter 1,$(USE_CONTROL)),-DUSE_CONTROL) \
	  $(if $(filter 1,$(USE_DAYNIGHT)),-DUSE_DAYNIGHT) \
	  $(if $(filter 1,$(USE_RECORD)),-DUSE_RECORD) \
	  $(if $(filter 1,$(USE_TIMELAPSE)),-DUSE_TIMELAPSE) \
	  $(if $(filter 1,$(USE_TLS)),-DUSE_TLS) \
	  $(if $(filter 1,$(USE_SRT)),-DUSE_SRT) \
	  $(if $(filter 1,$(USE_BACKCHANNEL)),-DUSE_BACKCHANNEL) \
	  $(if $(filter 1,$(USE_BC_AAC)),-DUSE_BC_AAC $(if $(HELIX_INC),-I$(HELIX_INC))) \
	  $(if $(filter 1,$(USE_BC_WS)),-DUSE_BC_WS) \
	  $(if $(filter 1,$(USE_WEBRTC)),-DUSE_WEBRTC) \
	  $(if $(filter 1,$(USE_WEBTORRENT)),-DUSE_WEBTORRENT) \
	  $(if $(filter 1,$(USE_PLAY)),-DUSE_PLAY) \
	  $(if $(filter 1,$(USE_PLAY_OPUS)),-DUSE_PLAY_OPUS $(if $(OPUS_INC),-I$(OPUS_INC) -I$(OPUS_INC)/opus)) \
	  $(if $(filter 1,$(USE_STREAM_OPUS)),-DUSE_STREAM_OPUS $(if $(OPUS_INC),-I$(OPUS_INC))) \
	  $(if $(filter 1,$(USE_OSD_HINTING)),-DUSE_OSD_HINTING) \
	  $(if $(filter 1,$(USE_TRACE)),-DUSE_TRACE) \
	  -DHAL_INGENIC -DPLATFORM_$(PLATFORM) $(PLATFORM_CFLAGS) -DMS_VERSION='"$(VERSION)"' -Isrc -I$(IMP_INC) -I$(IMP_INC)/imp \
	  -c $(TARGET_ALLSRC)
	$(LINK_DRV) $(TARGET_OBJS) $(LTO_FLAGS) \
	  $(LDFLAGS) $(CXXRT_LDFLAGS) $(if $(IMP_LIB),-L$(IMP_LIB)) $(IMPLIBS) \
	  $(if $(filter 1,$(USE_FAAC)),$(FAACLIB)) $(if $(filter 1,$(USE_BC_AAC)),$(HELIXLIB)) \
	  $(if $(filter 1,$(USE_PLAY_OPUS)),$(OPUSLIB)) \
	  $(if $(filter 1,$(USE_STREAM_OPUS)),$(OPUS_ENC_LIB)) $(LIBS) -o $(BIN)
	@rm -f $(TARGET_OBJS)
	@echo "built $(BIN) for $(PLATFORM) (USE_FAAC=$(USE_FAAC) USE_OPENIMP=$(USE_OPENIMP) USE_CONTROL=$(USE_CONTROL) USE_DAYNIGHT=$(USE_DAYNIGHT) USE_RECORD=$(USE_RECORD) USE_TIMELAPSE=$(USE_TIMELAPSE) USE_TLS=$(USE_TLS) USE_SRT=$(USE_SRT) USE_BACKCHANNEL=$(USE_BACKCHANNEL) USE_BC_AAC=$(USE_BC_AAC) USE_BC_WS=$(USE_BC_WS) USE_WEBRTC=$(USE_WEBRTC) USE_WEBTORRENT=$(USE_WEBTORRENT) USE_PLAY=$(USE_PLAY) USE_PLAY_OPUS=$(USE_PLAY_OPUS) USE_STREAM_OPUS=$(USE_STREAM_OPUS) USE_OSD_HINTING=$(USE_OSD_HINTING) USE_TRACE=$(USE_TRACE) USE_LTO=$(USE_LTO))"

sim:
	$(HOSTCC) $(CFLAGS) $(LTO_FLAGS) -DMS_VERSION='"$(VERSION)"' $(if $(filter 1,$(USE_CONTROL)),-DUSE_CONTROL) \
	  $(if $(filter 1,$(USE_DAYNIGHT)),-DUSE_DAYNIGHT) \
	  $(if $(filter 1,$(USE_RECORD)),-DUSE_RECORD) \
	  $(if $(filter 1,$(USE_TIMELAPSE)),-DUSE_TIMELAPSE) \
	  $(if $(filter 1,$(USE_TRACE)),-DUSE_TRACE) \
	  $(if $(filter 1,$(USE_SRT)),-DUSE_SRT) \
	  $(SIM_CFLAGS) \
	  -Isrc $(SIM_SRC) $(SIM_EXTRA_SRC) $(LDFLAGS) $(if $(filter 1,$(USE_SRT)),-lsrt) $(SIM_LIBS) -lpthread -lm -o $(BIN)-sim
	@echo "built $(BIN)-sim (host simulation backend, USE_CONTROL=$(USE_CONTROL) USE_DAYNIGHT=$(USE_DAYNIGHT) USE_RECORD=$(USE_RECORD) USE_TIMELAPSE=$(USE_TIMELAPSE) USE_TRACE=$(USE_TRACE) USE_SRT=$(USE_SRT) USE_LTO=$(USE_LTO))"

# Self-contained authentication fail-closed test: build the host sim (with
# /control), start it on unprivileged ports, run scripts/test_auth.sh against
# it, then stop it. Exit code propagates (non-zero if any surface leaked
# unauthenticated access). NOTE: over loopback the HTTP negative tests are
# skipped by design (httpd trusts 127.0.0.0/8) - RTSP is fully exercised here;
# point scripts/test_auth.sh at a real device's LAN IP for the HTTP negatives.
test-auth:
	$(MAKE) sim USE_CONTROL=1
	@echo "== starting $(BIN)-sim for auth test =="
	@./$(BIN)-sim -c scripts/test_auth.conf >/tmp/timps-test-auth-sim.log 2>&1 & \
	 simpid=$$!; \
	 trap 'kill $$simpid 2>/dev/null; wait $$simpid 2>/dev/null' EXIT; \
	 sleep 2; \
	 HOST=127.0.0.1 RTSP_PORT=8554 HTTP_PORT=8880 \
	   RTSP_USER=thingino RTSP_PASS=thingino HTTP_USER=webuser HTTP_PASS=webpass \
	   PATH_MAIN=ch0 scripts/test_auth.sh; \
	 rc=$$?; \
	 kill $$simpid 2>/dev/null; wait $$simpid 2>/dev/null; \
	 exit $$rc

# Host-only test for the DNS-rebinding Host policy and the Origin/Host
# comparison (src/auth.c: auth_host_ok, auth_origin_ok). Exit code is the result.
test-http-host:
	$(HOSTCC) $(CFLAGS) -Isrc scripts/test_http_host.c src/auth.c src/md5.c src/util.c src/log.c \
	  $(LDFLAGS) -lpthread -o $(BIN)-hosttest
	@./$(BIN)-hosttest; rc=$$?; rm -f $(BIN)-hosttest; exit $$rc

# Host-only test for the /control config-write rate limit (src/persist_gate.h)
test-persist-gate:
	$(HOSTCC) $(CFLAGS) -Isrc scripts/test_persist_gate.c -o $(BIN)-pgtest
	@./$(BIN)-pgtest; rc=$$?; rm -f $(BIN)-pgtest; exit $$rc

# Host-only test for the request-thread hang stamps (src/hang_wd.h)
test-hang-wd:
	$(HOSTCC) $(CFLAGS) -Isrc scripts/test_hang_wd.c $(LDFLAGS) -lpthread -o $(BIN)-hwdtest
	@./$(BIN)-hwdtest; rc=$$?; rm -f $(BIN)-hwdtest; exit $$rc

# Sim run: the Host gate, PNA consent, /control persistence, the wedged-
# apply supervisor and the /control error codes over real sockets (scripts/test_http_sim.sh, its own ports 18554/18880).
test-http-sim:
	$(MAKE) sim USE_CONTROL=1
	$(MAKE) sim USE_CONTROL=1 BIN=$(BIN)-hang \
	  SIM_CFLAGS='-DCTL_LOCK_S=2 -DCTL_HANG_S=4 -DMS_STARTUP_REBOOT_MARKER=\"/nonexistent/timps-test.flag\"'
	$(MAKE) sim USE_CONTROL=1 BIN=$(BIN)-rot SIM_CFLAGS='-DSIM_ROT_ENV=FS_ROT_ENV_T1X'
	@scripts/test_http_sim.sh ./$(BIN)-sim ./$(BIN)-hang-sim ./$(BIN)-rot-sim; rc=$$?; \
	 rm -f $(BIN)-hang-sim $(BIN)-rot-sim; exit $$rc

# Host-only unit test for the config-file line parser (quoting, inline
# comments, the writer/loader round trip). Links the real src/config.c, needs
# no hardware and no running daemon; exit code is the test result.
CFGTEST_SRC := scripts/test_config.c src/config.c src/log.c src/util.c \
               src/fanqueue.c src/frame.c
test-config:
	$(HOSTCC) $(CFLAGS) -DMS_VERSION='"$(VERSION)"' -Isrc $(CFGTEST_SRC) \
	  $(LDFLAGS) -lpthread -lm -o $(BIN)-cfgtest
	@./$(BIN)-cfgtest; rc=$$?; rm -f $(BIN)-cfgtest; exit $$rc

# Host-only unit test for the fMP4 muxer's gather-write path: proves
# fmp4_video_fragment_iov() emits byte-for-byte what fmp4_video_fragment()
# emits (this is an ISO BMFF wire format) and that the mux state both leave
# behind is identical. Links the real src/mp4/fmp4.c, needs no hardware and no
# running daemon; exit code is the test result.
FMP4TEST_SRC := scripts/test_fmp4.c src/mp4/fmp4.c src/codec/nal.c \
                src/codec/vparam.c src/codec/aac.c src/util.c src/log.c \
                src/config.c src/fanqueue.c src/frame.c
test-fmp4:
	$(HOSTCC) $(CFLAGS) -DMS_VERSION='"$(VERSION)"' -Isrc $(FMP4TEST_SRC) \
	  $(LDFLAGS) -lpthread -lm -o $(BIN)-fmp4test
	@./$(BIN)-fmp4test; rc=$$?; rm -f $(BIN)-fmp4test; exit $$rc

# Host-only unit test for the fanqueue overflow contract: drop-oldest keeps the
# newest packets, the FQ_MAX_BYTES budget and the slot cap each bound what a
# stalled consumer pins, and the drop flags still fire at small capacities
# (MS_MJPEG_QCAP = 2). Links the real src/fanqueue.c, needs no hardware and no
# running daemon; exit code is the test result.
FQTEST_SRC := scripts/test_fanqueue.c src/fanqueue.c src/frame.c
# Host-only unit test for the streaming-client table (src/clients.c)
test-clients:
	$(HOSTCC) $(CFLAGS) -Isrc scripts/test_clients.c src/clients.c src/util.c src/log.c \
	  $(LDFLAGS) -lpthread -o $(BIN)-clientstest
	@./$(BIN)-clientstest; rc=$$?; rm -f $(BIN)-clientstest; exit $$rc

test-fanqueue:
	$(HOSTCC) $(CFLAGS) -Isrc $(FQTEST_SRC) \
	  $(LDFLAGS) -lpthread -o $(BIN)-fqtest
	@./$(BIN)-fqtest; rc=$$?; rm -f $(BIN)-fqtest; exit $$rc

# Host-only unit test for the sunrise/sunset calendar's day-selection
# (src/daynight.c: dn_sun_times(), opened for test via -DDN_SUN_TEST). Links
# the real src/daynight.c; needs no hardware and no running daemon; exit code
# is the test result.
DNSUNTEST_SRC := scripts/test_daynight_sun.c src/daynight.c
test-daynight-sun:
	$(HOSTCC) $(CFLAGS) -DUSE_DAYNIGHT -DDN_SUN_TEST -Isrc $(DNSUNTEST_SRC) \
	  $(LDFLAGS) -lm -o $(BIN)-dnsuntest
	@./$(BIN)-dnsuntest; rc=$$?; rm -f $(BIN)-dnsuntest; exit $$rc

# Host-only unit test for dn_read() (src/daynight.c, opened via -DDN_READ_TEST):
# the open-tx-isp T41 dump and the GetAeExprInfo AE reserve, HAL stubbed.
DNREADTEST_SRC := scripts/test_daynight_read.c src/daynight.c
test-daynight-read:
	$(HOSTCC) $(CFLAGS) -DUSE_DAYNIGHT -DDN_READ_TEST -Isrc $(DNREADTEST_SRC) \
	  $(LDFLAGS) -lm -o $(BIN)-dnreadtest
	@./$(BIN)-dnreadtest; rc=$$?; rm -f $(BIN)-dnreadtest; exit $$rc

# Host-only unit test for the timelapse retention cutoff (src/timelapse.c:
# prune_cutoff(), opened for test via -DTL_PRUNE_TEST). Needs no hardware and
# no running daemon; exit code is the test result.
TLPRUNETEST_SRC := scripts/test_timelapse_prune.c src/timelapse.c src/hub.c \
                   src/frame.c src/fanqueue.c src/util.c src/log.c src/config.c \
                   src/codec/vparam.c src/codec/nal.c
test-timelapse-prune:
	$(HOSTCC) $(CFLAGS) -DMS_VERSION='"$(VERSION)"' -DUSE_TIMELAPSE -DTL_PRUNE_TEST \
	  -Isrc $(TLPRUNETEST_SRC) $(LDFLAGS) -lpthread -lm -o $(BIN)-tlprunetest
	@./$(BIN)-tlprunetest; rc=$$?; rm -f $(BIN)-tlprunetest; exit $$rc

# Host-only unit test for the motion pre-roll ring (src/record.c: ring_push(),
# opened for test via -DREC_RING_TEST). Needs no hardware and no running
# daemon; exit code is the test result.
RECRINGTEST_SRC := scripts/test_record_ring.c src/record.c src/hub.c \
                   src/frame.c src/fanqueue.c src/util.c src/log.c src/config.c \
                   src/mp4/fmp4.c src/codec/aac.c src/codec/vparam.c src/codec/nal.c
test-record-ring:
	$(HOSTCC) $(CFLAGS) -DMS_VERSION='"$(VERSION)"' -DUSE_RECORD -DREC_RING_TEST \
	  -Isrc $(RECRINGTEST_SRC) $(LDFLAGS) -lpthread -lm -o $(BIN)-recringtest
	@./$(BIN)-recringtest; rc=$$?; rm -f $(BIN)-recringtest; exit $$rc

# Host-only unit test for the packet recycling pool (src/frame.c): the
# oversized-buffer slot recycles every IDR/JPEG instead of malloc+free-ing it,
# is handed out only to over-keep_cap borrows (so no published packet carries
# cap >> len), and pkt_pool_trim() gives it back. The property under test is
# "which allocations are NOT made", so the harness counts frame.c's own
# malloc/free calls via --wrap - hence the extra link flags. Needs no hardware
# and no running daemon; exit code is the test result.
#   make test-hub-pool SAN=asan   memory safety (leaks, UAF, double free)
#   make test-hub-pool SAN=tsan   the concurrent producer/consumer/trim case
POOLTEST_SRC := scripts/test_hub_pool.c src/frame.c
ifeq ($(SAN),asan)
POOLTEST_SAN := -fsanitize=address,undefined -fno-omit-frame-pointer -g -O1
endif
ifeq ($(SAN),tsan)
POOLTEST_SAN := -fsanitize=thread -g -O1
endif
test-hub-pool:
	$(HOSTCC) $(CFLAGS) $(POOLTEST_SAN) -Isrc $(POOLTEST_SRC) \
	  $(LDFLAGS) -Wl,--wrap=malloc -Wl,--wrap=free -lpthread -o $(BIN)-pooltest
	@./$(BIN)-pooltest; rc=$$?; rm -f $(BIN)-pooltest; exit $$rc

# Host-only unit test for the hub's shared IDR clock (src/hub.c): a coalesced
# recovery request is retired by the keyframe that satisfies it, and still
# issued when no keyframe arrives; a cold-start warm-up does not defer the
# start request behind it. Links the real src/hub.c with the recovery
# interval shortened so the cases run in milliseconds. Needs no hardware and no
# running daemon; exit code is the test result.
HUBIDRTEST_SRC := scripts/test_hub_idr.c src/hub.c src/frame.c src/fanqueue.c \
                  src/util.c src/log.c src/config.c src/codec/vparam.c \
                  src/codec/nal.c
test-hub-idr:
	$(HOSTCC) $(CFLAGS) -DMS_VERSION='"$(VERSION)"' -DHUB_IDR_RECOVERY_MIN_US=50000LL -DHUB_IDR_START_MIN_US=25000LL \
	  -DHUB_IDR_RECOVERY_MAX_US=200000LL -DHUB_IDR_STORM_US=200000LL \
	  -Isrc $(HUBIDRTEST_SRC) $(LDFLAGS) -lpthread -lm -o $(BIN)-hubidrtest
	@./$(BIN)-hubidrtest; rc=$$?; rm -f $(BIN)-hubidrtest; exit $$rc

# Host-only unit test for the snapshot warm-up hold (src/hub.c,
# hub_set_image_ready_at): Idle-Dark's first JPEG after the illuminator came
# on waits for the AE. The cap is shortened so the cases run in a second or
# two. Needs no hardware and no running daemon; exit code is the test result.
test-hub-hold:
	$(HOSTCC) $(CFLAGS) -DMS_VERSION='"$(VERSION)"' -DHUB_IMAGE_HOLD_MAX_MS=500 \
	  -Isrc scripts/test_hub_hold.c $(filter-out scripts/test_hub_idr.c,$(HUBIDRTEST_SRC)) \
	  $(LDFLAGS) -lpthread -lm -o $(BIN)-hubholdtest
	@./$(BIN)-hubholdtest; rc=$$?; rm -f $(BIN)-hubholdtest; exit $$rc

# Host-only test for the ICE-lite STUN layer (src/webrtc/stun.c). The C side
# is only a hex-in/hex-out harness; the checking happens in Python against
# hmac/hashlib/zlib, so MESSAGE-INTEGRITY and FINGERPRINT are validated
# against an implementation that shares no code with ours (and a tampered one
# of each must be rejected). No hardware, no daemon; exit code is the result.
STUNTEST_SRC := scripts/test_stun.c src/webrtc/stun.c src/sha1.c
test-stun:
	$(HOSTCC) $(CFLAGS) -DUSE_WEBRTC -DUSE_WEBTORRENT -Isrc -Isrc/webrtc $(STUNTEST_SRC) \
	  $(LDFLAGS) -o $(BIN)-stuntest
	@python3 scripts/test_stun.py ./$(BIN)-stuntest; rc=$$?; rm -f $(BIN)-stuntest; exit $$rc

# Host-only test for the SRTP/SRTCP transform (src/webrtc/srtp.c) - the piece
# whose failure mode is silently undecryptable media rather than a crash. Same
# shape as test-stun: the C side only marshals hex, and the expected bytes are
# produced by a Python reimplementation (its own AES-128) that is additionally
# pinned to RFC 3711 B.3's published key-derivation vector.
SRTPTEST_SRC := scripts/test_srtp.c src/webrtc/srtp.c src/sha1.c
test-srtp:
	$(HOSTCC) $(CFLAGS) -DUSE_WEBRTC -Isrc -Isrc/webrtc $(SRTPTEST_SRC) \
	  $(LDFLAGS) -o $(BIN)-srtptest
	@python3 scripts/test_srtp.py ./$(BIN)-srtptest; rc=$$?; rm -f $(BIN)-srtptest; exit $$rc

# Host-only test for the WebTorrent wire forms and the WebSocket client
# (src/webtorrent/wt_proto.c, wt_ws.c). Same shape as test-stun: the C side
# marshals hex, scripts/test_wt.py checks against hashlib/hmac/json, the
# viewer's test/auth.js vector, raptor's key fold and a stdlib WebSocket server
# on a loopback port. The daemon's SHA-256 is mbedTLS; the harness carries its
# own, checked against hashlib first.
WTTEST_SRC := scripts/test_wt.c src/webtorrent/wt_proto.c src/webtorrent/wt_ws.c \
              src/sha1.c src/util.c src/log.c
test-wt:
	$(HOSTCC) $(CFLAGS) -DUSE_WEBTORRENT -Isrc $(WTTEST_SRC) \
	  $(LDFLAGS) -lpthread -o $(BIN)-wttest
	@python3 scripts/test_wt.py ./$(BIN)-wttest; rc=$$?; rm -f $(BIN)-wttest; exit $$rc

# End-to-end signalling of the WebTorrent path on loopback: a host sim with
# WebRTC + WebTorrent (needs a host mbedTLS 3.x with MBEDTLS_THREADING_C and
# MBEDTLS_SSL_DTLS_SRTP, e.g. built from thingino's mbedtls source), the
# local tracker scripts/wt_test_tracker.py, a fake STUN server and a scripted
# viewer. Needs openssl and ffmpeg. Not part of the plain `make sim`.
WT_SIM_SRC := src/tls.c src/sha1.c src/webrtc/stun.c src/webrtc/srtp.c src/webrtc/dtls.c \
              src/webrtc/webrtc.c src/webtorrent/wt.c src/webtorrent/wt_ws.c src/webtorrent/wt_proto.c
sim-wt:
	@test -n "$(MBEDTLS_INC)" -a -n "$(MBEDTLS_LIB)" || { echo "set MBEDTLS_INC and MBEDTLS_LIB" >&2; exit 1; }
	$(MAKE) sim USE_CONTROL=1 BIN=$(BIN) SIM_EXTRA_SRC="$(WT_SIM_SRC)" \
	  SIM_CFLAGS="-DUSE_TLS -DUSE_WEBRTC -DUSE_WEBTORRENT -I$(MBEDTLS_INC) $(SIM_CFLAGS)" \
	  SIM_LIBS="-L$(MBEDTLS_LIB) -lmbedtls -lmbedx509 -lmbedcrypto"
test-wt-e2e: sim-wt
	@python3 scripts/test_wt_e2e.py ./$(BIN)-sim --audio=g711
	@python3 scripts/test_wt_e2e.py ./$(BIN)-sim --audio=none
	@python3 scripts/test_wt_e2e.py ./$(BIN)-sim --audio=pcma
	$(MAKE) sim-wt BIN=$(BIN)-opus SIM_CFLAGS="-DUSE_STREAM_OPUS $(SIM_CFLAGS)"
	@python3 scripts/test_wt_e2e.py ./$(BIN)-opus-sim --audio=opus; rc=$$?; rm -f $(BIN)-opus-sim; exit $$rc
# Talk-back over the share session with real DTLS-SRTP (openssl s_client) and
# PCMU into the sim's file-backed speaker (TIMPS_SIM_AO). Same mbedTLS needs.
test-wt-talk:
	$(MAKE) sim-wt BIN=$(BIN)-talk WT_SIM_SRC="$(WT_SIM_SRC) src/rtsp/backchannel.c src/rtsp/speaker.c src/codec/resample.c" \
	  SIM_CFLAGS="-DUSE_BACKCHANNEL $(SIM_CFLAGS)"
	@python3 scripts/test_wt_talk.py ./$(BIN)-talk-sim; rc=$$?; rm -f $(BIN)-talk-sim; exit $$rc

# Host-only test for the libimp fit decision (src/hal/libimp_check.c) with an
# injected symbol lookup: flavour mismatch, missing required name, exit codes;
# then the dlopen/dlsym glue against fake host libimp.so files.
test-libimp-check:
	$(HOSTCC) $(CFLAGS) -Isrc scripts/test_libimp_check.c src/hal/libimp_check.c \
	  -o $(BIN)-libimptest
	@./$(BIN)-libimptest; rc=$$?; rm -f $(BIN)-libimptest; [ $$rc = 0 ] || exit $$rc; \
	 scripts/test_libimp_dl.sh $(HOSTCC)

# Host-only test for the FrameSource-rotate safe envelope (src/hal/fs_rot_env.h):
# which 90/270 requests fs_create() refuses per SoC family, and how the T1x
# SetChnRotate check classifies the OpenIMP pins. Exit code is the result.
test-fs-rot:
	$(HOSTCC) $(CFLAGS) -Isrc scripts/test_fs_rot.c -o $(BIN)-fsrottest
	@./$(BIN)-fsrottest; rc=$$?; rm -f $(BIN)-fsrottest; exit $$rc

# Host-only test for the FrameSource refcount, the chn0 latch-kick hold and
# the keepalive reference (src/hal/fs_ref.h), IMP enable/disable stubbed; then
# the general.fs_keepalive = -1 resolution, built per PLATFORM:USE_OPENIMP
# with the expected result (HOST = the sim, no PLATFORM_*). Exit code is the
# result.
FSREF_MATRIX := T10:0:0 T10:1:0 T20:0:0 T20:1:0 T21:0:0 T21:1:0 T23:0:0 T23:1:1 \
                T30:0:0 T31:0:0 T31:1:0 T40:0:0 T40:1:1 T41:0:0 T41:1:1 C100:0:0 HOST:0:0
test-fs-ref:
	$(HOSTCC) $(CFLAGS) -Isrc scripts/test_fs_ref.c -o $(BIN)-fsreftest
	@./$(BIN)-fsreftest; rc=$$?; \
	 for m in $(FSREF_MATRIX); do \
	   p=$${m%%:*}; o=$$(echo $$m | cut -d: -f2); w=$${m##*:}; \
	   d="-DFSR_EXPECT_AUTO=$$w"; [ $$p = HOST ] || d="$$d -DPLATFORM_$$p"; \
	   [ $$o = 1 ] && d="$$d -DUSE_OPENIMP"; \
	   $(HOSTCC) $(CFLAGS) -Isrc $$d -DFSR_LABEL='"'$$p/$$o'"' scripts/test_fs_ref.c \
	     -o $(BIN)-fsreftest && ./$(BIN)-fsreftest || rc=1; \
	 done; rm -f $(BIN)-fsreftest; exit $$rc

# Host-only test for the stop-gate kick (src/util.c) that wakes the
# day/night thread for an Idle-Dark consumer. Exit code is the result.
test-presync:
	$(HOSTCC) $(CFLAGS) -Isrc scripts/test_presync.c src/util.c src/log.c \
	  $(LDFLAGS) -lpthread -o $(BIN)-presynctest
	@./$(BIN)-presynctest; rc=$$?; rm -f $(BIN)-presynctest; exit $$rc

test-stopgate:
	$(HOSTCC) $(CFLAGS) -Isrc scripts/test_stopgate.c src/util.c src/log.c \
	  $(LDFLAGS) -lpthread -o $(BIN)-stopgatetest
	@./$(BIN)-stopgatetest; rc=$$?; rm -f $(BIN)-stopgatetest; exit $$rc

# Day/night behaviour families x camera profiles (scripts/dn-families), on the
# replay harness in parallel; bounds only, no log text. DN_JOBS parallel runs.
DN_JOBS ?= 8
test-dn-replay:
	$(MAKE) -s sim USE_CONTROL=1 BIN=$(BIN)-dnfam SIM_CFLAGS="-DMS_CLOCK_SCALE=60"
	@python3 scripts/dn-families/run.py --bin ./$(BIN)-dnfam-sim --jobs $(DN_JOBS); \
	  rc=$$?; rm -f $(BIN)-dnfam-sim; exit $$rc

# Host-only test for the encoder ROI / FrontCrop validation (src/hal/roi_geom.h:
# macroblock corners, QP ranges, the top,left order), then the tier matrix of
# src/roi_caps.h per PLATFORM:USE_OPENIMP:roi:fcrop:fcrop_live (tiers 0
# unsupported, 1 experimental, 2 effective, 3 sim). Exit code is the result.
# SoC:openimp:roi:fcrop:live, then fcrop:live without fcrop_upscale_pct (T41:
# without OpenIMP_Cap_AutoZoom), then
# the FCROP_FLIP_MIRROR axis mask, then (optional) roi without the libimp
# ROI capability marker
ROI_MATRIX := T10:0:1:0:0:0:0:0 T10:1:2:2:1:2:1:2 T20:0:1:0:0:0:0:0 T20:1:2:2:1:2:1:2 \
              T21:0:1:0:0:0:0:0 T21:1:2:2:1:2:1:3 T23:0:0:0:0:0:0:0 T23:1:2:2:1:1:0:3:0 \
              T30:0:0:0:0:0:0:0 T30:1:2:0:0:0:0:0 T31:0:0:1:1:1:1:0 T31:1:2:2:1:1:1:3 T40:0:0:0:0:0:0:0 \
              T40:1:1:1:1:0:0:0:0 T41:0:0:0:0:0:0:0 T41:1:1:1:1:0:0:0:0 C100:0:0:0:0:0:0:0 \
              HOST:0:3:3:1:3:1:0
test-roi:
	$(HOSTCC) $(CFLAGS) -Isrc scripts/test_roi.c -o $(BIN)-roitest
	@./$(BIN)-roitest; rc=$$?; \
	 for m in $(ROI_MATRIX); do \
	   p=$$(echo $$m | cut -d: -f1); o=$$(echo $$m | cut -d: -f2); \
	   r=$$(echo $$m | cut -d: -f3); f=$$(echo $$m | cut -d: -f4); \
	   l=$$(echo $$m | cut -d: -f5); fa=$$(echo $$m | cut -d: -f6); la=$$(echo $$m | cut -d: -f7); \
	   fm=$$(echo $$m | cut -d: -f8); rn=$$(echo $$m | cut -d: -f9); \
	   d="-DRT_EXPECT_ROI=$$r -DRT_EXPECT_FCROP=$$f -DRT_EXPECT_FLIVE=$$l"; \
	   d="$$d -DRT_EXPECT_FCROP_NP=$$fa -DRT_EXPECT_FLIVE_NP=$$la -DRT_EXPECT_FMIRROR=$$fm"; [ -n "$$rn" ] && d="$$d -DRT_EXPECT_ROI_NM=$$rn"; [ $$p = HOST ] || d="$$d -DPLATFORM_$$p"; \
	   [ $$o = 1 ] && d="$$d -DUSE_OPENIMP"; \
	   $(HOSTCC) $(CFLAGS) -Isrc $$d -DRT_LABEL='"'$$p/$$o'"' scripts/test_roi.c \
	     -o $(BIN)-roitest && ./$(BIN)-roitest || rc=1; \
	 done; [ $$rc = 0 ] && echo "test_roi: tier matrix $(words $(ROI_MATRIX)) builds ok"; \
	 rm -f $(BIN)-roitest; exit $$rc

strip: target
	$(CROSS_COMPILE)strip $(BIN)

clean:
	rm -f $(BIN) $(BIN)-sim $(BIN)-cfgtest $(BIN)-fmp4test $(BIN)-fqtest $(BIN)-pooltest $(BIN)-hubidrtest $(BIN)-stuntest $(BIN)-tlprunetest $(BIN)-recringtest $(BIN)-fsrottest $(BIN)-fsreftest $(BIN)-dnidletest $(BIN)-dnreachtest $(BIN)-hubholdtest $(BIN)-roitest $(BIN)-hosttest $(BIN)-pgtest $(BIN)-hwdtest
