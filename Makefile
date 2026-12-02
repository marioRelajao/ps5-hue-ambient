# PS5 payload build (ps5-payload-sdk, prospero-clang).
#
#   export PS5_PAYLOAD_SDK=/opt/ps5-payload-sdk
#   make deps        # once: mbedTLS + FFmpeg (H.264 decoder) for the console
#   make             # build/HueAmbient-0.1.0-ps5.elf
#   make test-elf    # build/HueAmbient-test-ps5.elf (synthetic colours, no encoder)
#   make deploy PS5_HOST=192.168.1.20   # send to the ELF loader on :9021
#
# Host build and tests: see Makefile.host.

ifndef PS5_PAYLOAD_SDK
$(error PS5_PAYLOAD_SDK is undefined: point it at the installed ps5-payload-sdk)
endif
include $(PS5_PAYLOAD_SDK)/toolchain/prospero.mk

VERSION  := 0.2.1
PS5_HOST ?= ps5
PS5_PORT ?= 9021

DEPS := deps/ps5
OUT  := build
ELF  := $(OUT)/HueAmbient-$(VERSION)-ps5.elf
TEST_ELF := $(OUT)/HueAmbient-test-ps5.elf

CFLAGS := -O2 -g -std=gnu11 -Wall -Wextra -Wno-unused-parameter \
          -DHA_PS5 -DSL_PS5 -DHA_HAVE_DECODER -DHA_HAVE_GLINT \
          -DMBEDTLS_CONFIG_FILE=\"mbedtls_config_hue.h\" \
          -Isrc -Ithird_party/glint -I$(DEPS)/include

LIBS := -L$(DEPS)/lib -lavcodec -lavutil -lmbedtls_hue -lSceRegMgr

SRC := src/main.c src/config.c src/log.c src/zones.c src/hfr.c \
       src/tls_common.c src/hue_rest.c src/setup.c src/json.c src/hue_dtls.c src/huestream.c \
       src/capture_common.c src/capture_test.c src/capture_glint.c src/capture_file.c \
       src/h264dec.c \
       third_party/glint/capture_ps5.c third_party/glint/inject.c

# Test payload: the same program without the encoder or the decoder, so the
# Hue side can be checked on the console first (capture = test).
TEST_SRC := src/main.c src/config.c src/log.c src/zones.c src/hfr.c \
            src/tls_common.c src/hue_rest.c src/setup.c src/json.c src/hue_dtls.c src/huestream.c \
            src/capture_common.c src/capture_test.c
TEST_CFLAGS := $(filter-out -DSL_PS5 -DHA_HAVE_DECODER -DHA_HAVE_GLINT,$(CFLAGS))

all: $(ELF) $(TEST_ELF)

deps: $(DEPS)/lib/libmbedtls_hue.a $(DEPS)/lib/libavcodec.a

$(DEPS)/lib/libmbedtls_hue.a:
	scripts/build-mbedtls.sh ps5

$(DEPS)/lib/libavcodec.a:
	scripts/build-ffmpeg.sh ps5

$(ELF): $(SRC) $(wildcard src/*.h) | deps
	@mkdir -p $(OUT)
	$(CC) $(CFLAGS) -o $@ $(SRC) $(LIBS)

$(TEST_ELF): $(TEST_SRC) $(wildcard src/*.h) | $(DEPS)/lib/libmbedtls_hue.a
	@mkdir -p $(OUT)
	$(CC) $(TEST_CFLAGS) -o $@ $(TEST_SRC) -L$(DEPS)/lib -lmbedtls_hue

test-elf: $(TEST_ELF)

# Release assets: both ELFs without debug info (no build paths inside) + checksums.
dist: $(ELF) $(TEST_ELF)
	@mkdir -p dist
	rm -f dist/*.elf dist/SHA256SUMS   # keeps dist/RELEASE_NOTES.md
	$(PS5_PAYLOAD_SDK)/bin/prospero-strip --strip-debug -o dist/$(notdir $(ELF)) $(ELF)
	$(PS5_PAYLOAD_SDK)/bin/prospero-strip --strip-debug -o dist/$(notdir $(TEST_ELF)) $(TEST_ELF)
	cd dist && sha256sum *.elf > SHA256SUMS && cat SHA256SUMS

deploy: $(ELF)
	$(PS5_DEPLOY) -h $(PS5_HOST) -p $(PS5_PORT) $(ELF)

deploy-test: $(TEST_ELF)
	$(PS5_DEPLOY) -h $(PS5_HOST) -p $(PS5_PORT) $(TEST_ELF)

clean:
	rm -rf $(OUT)

distclean: clean
	rm -rf deps/ps5

.PHONY: all deps test-elf dist deploy deploy-test clean distclean
