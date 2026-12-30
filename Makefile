CC ?= gcc
AR ?= ar
# Cross tools for `make windows`; override to use a different mingw flavour
# (CI uses the UCRT prefix, e.g. WIN_CC=x86_64-w64-mingw32ucrt-gcc).
WIN_CC ?= x86_64-w64-mingw32-gcc
WIN_AR ?= x86_64-w64-mingw32-ar
CFLAGS ?= -std=c11 -Wall -Wextra -O2 -g
# -Werror for first-party code only; vendor/ compiles without it.
WERROR_SRC ?= -Werror
CPPFLAGS ?=
INCLUDES = -Iinclude -Isrc -Isrc/common -Ivendor/tre-regex -Ivendor/zlib -Ivendor/mbedtls228/include
PROFILE ?= full
PROFILE_DEF = -DLB_PROFILE_FULL
WITH_SHELL = 1
ifeq ($(PROFILE),core)
PROFILE_DEF = -DLB_PROFILE_CORE
WITH_SHELL = 0
endif
ifeq ($(PROFILE),shell)
PROFILE_DEF = -DLB_PROFILE_SHELL
endif
ifeq ($(PROFILE),basic)
PROFILE_DEF = -DLB_PROFILE_BASIC
endif
ifdef LB_WITH_SHELL
WITH_SHELL = $(LB_WITH_SHELL)
endif
PROFILE_DEF += -DLB_WITH_SHELL=$(WITH_SHELL)
SECTION_FLAGS = -ffunction-sections -fdata-sections
SECTION_LD = -Wl,--gc-sections
STATIC ?= 0
HOST_LIBS = -lpthread -lm
ifeq ($(STATIC),1)
HOST_LIBS = -static -Wl,--whole-archive -lpthread -Wl,--no-whole-archive -lm
endif

UNAME_S := $(shell uname -s 2>/dev/null)
POSIX_DEFS = -D_POSIX_C_SOURCE=200809L -D_DEFAULT_SOURCE
ifeq ($(UNAME_S),Darwin)
POSIX_DEFS += -D_DARWIN_C_SOURCE
endif

SHELL_SRC = src/shell/lexer.c src/shell/parser.c src/shell/expand.c \
	src/shell/exec.c src/shell/shell.c src/shell/builtin.c
ifeq ($(WITH_SHELL),0)
SHELL_SRC =
endif
# New applets: add src/applets/<name>.c (and register in registry.c).
# Shared helpers: src/common/*.c — do not grow legacy *_ops.c / align_*.c.
COMMON_SRC := $(sort $(wildcard src/common/*.c))
APPLET_SRC := $(sort $(wildcard src/applets/*.c))
CORE = src/path.c src/runtime.c src/dispatch.c $(SHELL_SRC) src/shell/vars.c \
	$(COMMON_SRC) $(APPLET_SRC)
TRE = vendor/tre-regex/regcomp.c vendor/tre-regex/regexec.c \
	vendor/tre-regex/regerror.c vendor/tre-regex/tre-mem.c
ZLIB_SRC = vendor/zlib/adler32.c vendor/zlib/compress.c vendor/zlib/crc32.c \
	vendor/zlib/deflate.c vendor/zlib/infback.c vendor/zlib/inffast.c \
	vendor/zlib/inflate.c vendor/zlib/inftrees.c vendor/zlib/trees.c \
	vendor/zlib/uncompr.c vendor/zlib/zutil.c
MBEDTLS_SRC := $(sort $(wildcard vendor/mbedtls228/library/*.c))

HOST_SRC = $(CORE) src/pal/pal_posix.c $(TRE) $(ZLIB_SRC) $(MBEDTLS_SRC)
WIN_SRC = $(CORE) src/pal/pal_win32.c $(TRE) $(ZLIB_SRC) $(MBEDTLS_SRC)

# Per-source objects under build*/ so basenames cannot collide (e.g. zlib
# compress.c vs src/common/lb_compress.c).
HOST_OBJS = $(patsubst %.c,build/%.o,$(HOST_SRC))
WIN_OBJS = $(patsubst %.c,build-win/%.o,$(WIN_SRC))
ANDROID_OBJS = $(patsubst %.c,build-android/%.o,$(HOST_SRC))
MAIN_OBJ = build/src/main.o
MAIN_WIN_OBJ = build-win/src/main.o

.PHONY: all windows android clean check check-san check-windows check-docker docker docker-multi core shell basic full check-profiles check-werror fuzz-smoke check-embed-soak install-lib

ANDROID_AR ?= $(NDK)/toolchains/llvm/prebuilt/linux-x86_64/bin/llvm-ar

all: lazybox liblazybox.a

.profile-stamp: FORCE
	@echo '$(PROFILE) $(WITH_SHELL) $(STATIC)' > $@.new
	@if ! cmp -s $@.new $@; then mv $@.new $@; else rm -f $@.new; fi

FORCE:

# First-party sources: -Werror. Vendor: warnings allowed.
build/vendor/%.o: vendor/%.c .profile-stamp
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(SECTION_FLAGS) $(CPPFLAGS) $(PROFILE_DEF) $(POSIX_DEFS) $(INCLUDES) -c $< -o $@

build/%.o: %.c .profile-stamp
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(WERROR_SRC) $(SECTION_FLAGS) $(CPPFLAGS) $(PROFILE_DEF) $(POSIX_DEFS) $(INCLUDES) -c $< -o $@

build-win/vendor/%.o: vendor/%.c .profile-stamp
	@mkdir -p $(dir $@)
	$(WIN_CC) $(CFLAGS) $(SECTION_FLAGS) $(CPPFLAGS) $(PROFILE_DEF) -D_WIN32_WINNT=0x0A00 $(INCLUDES) -c $< -o $@

build-win/%.o: %.c .profile-stamp
	@mkdir -p $(dir $@)
	$(WIN_CC) $(CFLAGS) $(WERROR_SRC) $(SECTION_FLAGS) $(CPPFLAGS) $(PROFILE_DEF) -D_WIN32_WINNT=0x0A00 $(INCLUDES) -c $< -o $@

build-android/vendor/%.o: vendor/%.c .profile-stamp
	@mkdir -p $(dir $@)
	$(ANDROID_CC) $(CFLAGS) $(SECTION_FLAGS) $(CPPFLAGS) $(PROFILE_DEF) $(POSIX_DEFS) $(INCLUDES) -c $< -o $@

build-android/%.o: %.c .profile-stamp
	@mkdir -p $(dir $@)
	$(ANDROID_CC) $(CFLAGS) $(WERROR_SRC) $(SECTION_FLAGS) $(CPPFLAGS) $(PROFILE_DEF) $(POSIX_DEFS) $(INCLUDES) -c $< -o $@

lazybox: $(HOST_OBJS) $(MAIN_OBJ) .profile-stamp
	$(CC) $(CFLAGS) -o $@ $(HOST_OBJS) $(MAIN_OBJ) $(SECTION_LD) $(HOST_LIBS)

liblazybox.a: $(HOST_OBJS)
	$(AR) rcs $@ $(HOST_OBJS)

windows: lazybox.exe liblazybox-win.a

lazybox.exe: $(WIN_OBJS) $(MAIN_WIN_OBJ) .profile-stamp
	$(WIN_CC) $(CFLAGS) -o $@ $(WIN_OBJS) $(MAIN_WIN_OBJ) $(SECTION_LD) -static -lm -lws2_32

liblazybox-win.a: $(WIN_OBJS)
	$(WIN_AR) rcs $@ $(WIN_OBJS)

# Newest NDK under the usual SDK locations, then the two environment
# variables the Android tooling sets. Machine-independent on purpose.
NDK ?= $(or $(ANDROID_NDK_HOME),$(ANDROID_NDK_ROOT),$(lastword $(sort $(wildcard $(HOME)/android-sdk/ndk/*) $(wildcard $(HOME)/Android/Sdk/ndk/*))))
ANDROID_CC ?= $(NDK)/toolchains/llvm/prebuilt/linux-x86_64/bin/aarch64-linux-android24-clang

android: lazybox-android liblazybox-android.a

lazybox-android: $(HOST_SRC) src/main.c .profile-stamp
	$(ANDROID_CC) $(CFLAGS) $(SECTION_FLAGS) $(CPPFLAGS) $(PROFILE_DEF) $(POSIX_DEFS) $(INCLUDES) -o $@ $(HOST_SRC) src/main.c $(SECTION_LD) -pthread -lm

# Install public headers + static libraries for host embedders (e.g. hermit).
PREFIX ?= /usr/local
DESTDIR ?=
install-lib: liblazybox.a
	install -d "$(DESTDIR)$(PREFIX)/include/lazybox"
	install -m 644 include/lazybox.h include/lb_pal.h "$(DESTDIR)$(PREFIX)/include/lazybox/"
	install -d "$(DESTDIR)$(PREFIX)/lib"
	install -m 644 liblazybox.a "$(DESTDIR)$(PREFIX)/lib/"
	@if [ -f liblazybox-win.a ]; then install -m 644 liblazybox-win.a "$(DESTDIR)$(PREFIX)/lib/"; fi
	@if [ -f liblazybox-android.a ]; then install -m 644 liblazybox-android.a "$(DESTDIR)$(PREFIX)/lib/"; fi

liblazybox-android.a: $(ANDROID_OBJS)
	$(ANDROID_AR) rcs $@ $(ANDROID_OBJS)
core shell basic full:
	$(MAKE) PROFILE=$@ all

check: 
	$(MAKE) PROFILE=full lazybox liblazybox.a
	sh tests/slice.sh ./lazybox
	sh tests/stage1.sh ./lazybox
	sh tests/p1.sh ./lazybox
	sh tests/p2.sh ./lazybox
	sh tests/stage2.sh ./lazybox
	sh tests/embed.sh ./lazybox
	sh tests/shell.sh ./lazybox
	sh tests/shellbound.sh ./lazybox
	sh tests/path.sh ./lazybox
	sh tests/sys.sh ./lazybox
	sh tests/sysshell.sh ./lazybox
	sh tests/admin.sh ./lazybox
	sh tests/small.sh ./lazybox
	sh tests/pack.sh ./lazybox
	sh tests/pack_sandbox.sh ./lazybox
	sh tests/edit.sh ./lazybox
	sh tests/proc.sh ./lazybox
	sh tests/bootacct.sh ./lazybox
	sh tests/disk.sh ./lazybox
	sh tests/net.sh ./lazybox
	sh tests/shellsvc.sh ./lazybox
	sh tests/consolehw.sh ./lazybox
	sh tests/opts.sh ./lazybox
	sh tests/align.sh ./lazybox
	sh tests/review_kerupt.sh ./lazybox
	sh tests/corpus.sh ./lazybox
	sh tests/corpus_real.sh ./lazybox

check-windows: windows
	LB_RUN=wine sh tests/path.sh ./lazybox.exe
	LB_RUN=wine sh tests/winpath.sh ./lazybox.exe
	LB_RUN=wine sh tests/pack_sandbox.sh ./lazybox.exe
	LB_RUN=wine sh tests/shell.sh ./lazybox.exe
	LB_RUN=wine sh tests/small.sh ./lazybox.exe
	LB_RUN=wine CORPUS_WIN=1 sh tests/corpus.sh ./lazybox.exe
	LB_RUN=wine CORPUS_WIN=1 sh tests/corpus_real.sh ./lazybox.exe

.PHONY: corpus-fetch corpus-heatmap
corpus-fetch:
	sh tools/fetch_corpus.sh
corpus-heatmap:
	python3 tools/corpus_heatmap.py

check-profiles:
	$(MAKE) PROFILE=core lazybox
	sh tests/profile.sh core ./lazybox
	$(MAKE) PROFILE=shell lazybox
	sh tests/profile.sh shell ./lazybox
	$(MAKE) PROFILE=basic lazybox
	sh tests/profile.sh basic ./lazybox
	$(MAKE) PROFILE=full lazybox
	sh tests/profile.sh full ./lazybox

# First-party -Werror gate (vendor excluded via build/vendor rule).
check-werror:
	$(MAKE) clean
	$(MAKE) -j$${NPROC:-$$(nproc 2>/dev/null || echo 2)} WERROR_SRC=-Werror lazybox liblazybox.a

# Address/UB sanitizer gate (does not replace `make check`).
SAN_CFLAGS = -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer
SAN_LDFLAGS = -fsanitize=address,undefined
check-san:
	$(MAKE) clean
	$(MAKE) -j$${NPROC:-$$(nproc 2>/dev/null || echo 2)} \
		CFLAGS='$(SAN_CFLAGS)' \
		LDFLAGS='$(SAN_LDFLAGS)' \
		HOST_LIBS='$(SAN_LDFLAGS) -lpthread -lm' \
		PROFILE=full lazybox liblazybox.a
	@export CFLAGS='$(SAN_CFLAGS)' LDFLAGS='$(SAN_LDFLAGS)' \
		ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1; \
	sh tests/pack.sh ./lazybox && \
	sh tests/pack_sandbox.sh ./lazybox && \
	sh tests/edit.sh ./lazybox && \
	sh tests/shell.sh ./lazybox && \
	sh tests/shellbound.sh ./lazybox && \
	sh tests/small.sh ./lazybox && \
	sh tests/embed.sh ./lazybox && \
	sh tests/path.sh ./lazybox && \
	./lazybox awk 'BEGIN{print 1}' >/dev/null

# Light libFuzzer-compatible smoke (gcc driver when clang/libFuzzer absent).
FUZZ_TARGETS = tar cpio unzip xz awk sed httpd
FUZZ_SMOKE_ROUNDS ?= 64
FUZZ_SAN_CFLAGS = -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer
FUZZ_SAN_LDFLAGS = -fsanitize=address,undefined
fuzz-smoke: liblazybox.a
	@mkdir -p build/fuzz
	@set -e; \
	for t in $(FUZZ_TARGETS); do \
		echo "fuzz-smoke: $$t"; \
		$(CC) $(FUZZ_SAN_CFLAGS) $(POSIX_DEFS) $(INCLUDES) -Ifuzz \
			-o build/fuzz/fuzz_$$t fuzz/fuzz_$$t.c fuzz/smoke_main.c \
			liblazybox.a $(FUZZ_SAN_LDFLAGS) -lpthread -lm; \
		FUZZ_SMOKE_ROUNDS=$(FUZZ_SMOKE_ROUNDS) \
		ASAN_OPTIONS=detect_leaks=0:allocator_may_return_null=1 \
		UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 \
			./build/fuzz/fuzz_$$t fuzz/seeds/$$t.bin >build/fuzz/$$t.out 2>build/fuzz/$$t.err \
			|| { echo "fuzz-smoke FAIL $$t"; cat build/fuzz/$$t.err; exit 1; }; \
	done
	@echo "fuzz-smoke ok"

# Host-process soak: many in-process applet/shell calls + RSS/FD gate.
EMBED_SOAK_N ?= 10000
check-embed-soak: liblazybox.a
	@mkdir -p build/fuzz
	$(CC) $(CFLAGS) $(POSIX_DEFS) $(INCLUDES) -o build/fuzz/embed_soak \
		tests/embed_soak.c liblazybox.a $(HOST_LIBS)
	EMBED_SOAK_N=$(EMBED_SOAK_N) ./build/fuzz/embed_soak

DOCKER_IMAGE ?= lazybox:local
DOCKER_PLATFORMS ?= linux/amd64,linux/arm64
LB_SRC_ID ?= $(shell cksum src/applets/boot_ops.c src/applets/tls_ops.c src/common/lb_compress.c Dockerfile docker/rootfs/etc/init.d/rcS 2>/dev/null | cksum | awk '{print $$1}')
docker:
	docker build --build-arg PROFILE=$(PROFILE) --build-arg LB_SRC_ID=$(LB_SRC_ID) -t $(DOCKER_IMAGE) .

# Multi-arch via buildx (needs qemu/binfmt for cross). Loads one local tag per arch.
docker-multi:
	docker buildx build --platform $(DOCKER_PLATFORMS) \
		--build-arg PROFILE=$(PROFILE) --build-arg LB_SRC_ID=$(LB_SRC_ID) \
		-t $(DOCKER_IMAGE) --pull=false .
	@echo "docker-multi: built $(DOCKER_IMAGE) for $(DOCKER_PLATFORMS) (use --push to a registry to keep all platforms)"

check-docker: docker
	DOCKER_IMAGE=$(DOCKER_IMAGE) sh tests/docker.sh
	DOCKER_IMAGE=$(DOCKER_IMAGE) sh tests/bootstrap.sh

clean:
	rm -f lazybox lazybox.exe lazybox-android liblazybox.a liblazybox-win.a liblazybox-android.a *.o .profile-stamp .profile-stamp.new
	rm -rf build build-win build-android
	rm -f fuzz_sink_* fuzz_in_* fuzz_tar_out_* fuzz_cpio_out_* fuzz_unzip_out_* fuzz_httpd_root_* 2>/dev/null || true
