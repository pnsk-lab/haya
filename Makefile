# The host compiler only builds a seed. Every shipped byte of the compiler,
# runtime and embedded resource object is subsequently emitted by Haya.
CC ?= cc
CFLAGS ?= -O3 -g
WARN = -Wall -Wextra -Wpedantic
CPPFLAGS += -D_GNU_SOURCE
PREFIX ?= /usr/local
HAYA ?= ./haya
# Set SEED to the path of a previous Haya binary to bypass CC entirely.
SEED ?= $(if $(wildcard build/previous),./build/previous,build/seed)

SRC := $(sort $(wildcard src/*.c))
HEADERS := $(wildcard src/*.h)
OBJ := $(SRC:src/%.c=build/%.o)
RUNTIME := $(sort $(wildcard rt/*.c))
MATH := $(sort $(wildcard libm/*.c))
LIBS := lib/haya.o lib/hayam.o
INCLUDES := $(sort $(wildcard include/*.h include/*/*.h))
PACK := tools/pack.c src/base.c src/object.c src/elfobj.c
SELF := -static -DHAYA_BUNDLED $(SRC) build/resources.o
.DELETE_ON_ERROR:
.PHONY: all self bootstrap check test test-fast test-abi differential sanitize bench bench-self package install clean linux-smoke
all: haya

# The distributed single-file executable serves as a bootstrap compiler.
# Use a distinct seed path so rebuilding ./haya never creates a dependency cycle.
# An older compiler may have emitted different instructions. Promote the
# new generation before checking reproducibility whenever this happens.
self:
	@mkdir -p build
	@cp "$(HAYA)" build/previous
	@$(MAKE) --no-print-directory -B SEED=./build/previous build/stage1
	@if cmp -s build/stage1 build/previous; then \
		$(MAKE) --no-print-directory SEED=./build/previous bootstrap; \
	else \
		cp build/stage1 build/previous && \
		$(MAKE) --no-print-directory -B SEED=./build/previous bootstrap; \
	fi

build/seed: $(OBJ)
	$(CC) $(CFLAGS) $(LDFLAGS) $^ $(LDLIBS) -o $@

build/%.o: src/%.c $(HEADERS)
	@mkdir -p build
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) -std=c11 -c $< -o $@

lib/haya.o: $(SEED) $(RUNTIME) $(wildcard rt/*.h) $(INCLUDES) src/fpconvert.h
	@mkdir -p lib
	HAYA_HOME=. $(SEED) -r $(RUNTIME) -o $@

lib/hayam.o: $(SEED) $(MATH) $(wildcard libm/*.h) $(INCLUDES)
	@mkdir -p lib
	HAYA_HOME=. $(SEED) -r $(MATH) -o $@

build/pack: $(SEED) lib/haya.o $(PACK) $(HEADERS)
	@mkdir -p build
	HAYA_HOME=. $(SEED) -static -Isrc $(PACK) -o $@

build/resources.o: build/pack $(INCLUDES) $(LIBS)
	./build/pack $@ $(INCLUDES) $(LIBS)

build/stage1: $(SEED) build/resources.o $(SRC) $(HEADERS)
	HAYA_HOME=. $(SEED) $(SELF) -o $@

haya: build/stage1
	HAYA_HOME= ./build/stage1 $(SELF) -o build/stage2
	@cmp build/stage1 build/stage2
	@cp build/stage2 build/verified
	@chmod 755 build/verified
	@mv build/verified $@

# Reproduce the entire build after the seed stage with an empty PATH.
bootstrap: haya
	@mkdir -p build/bootstrap/lib
	PATH= HAYA_HOME= ./haya -j4 -r $(RUNTIME) -o build/bootstrap/lib/haya.o
	@cmp lib/haya.o build/bootstrap/lib/haya.o
	PATH= HAYA_HOME= ./haya -j4 -r $(MATH) -o build/bootstrap/lib/hayam.o
	@cmp lib/hayam.o build/bootstrap/lib/hayam.o
	PATH= HAYA_HOME= ./haya -static -Isrc $(PACK) -o build/bootstrap/pack
	@cmp build/pack build/bootstrap/pack
	PATH= HAYA_HOME= ./build/bootstrap/pack build/bootstrap/resources.o $(INCLUDES) $(LIBS)
	@cmp build/resources.o build/bootstrap/resources.o
	PATH= HAYA_HOME= ./haya -j4 $(SELF) -o build/bootstrap/haya
	@cmp haya build/bootstrap/haya
	@echo 'Bootstrap passed. Runtime, packer, resources and compiler reproduce byte for byte.'

test-fast: haya
	HAYA="$(HAYA)" tests/run.sh

test-abi: haya
	CC="$(CC)" HAYA="$(HAYA)" HAYA_LINK=1 tests/abi/run.sh

differential: haya
	CC="$(CC)" HAYA="$(HAYA)" python3 tests/differential/run.py

check: test
SUITES = driver diagnostics asm elfobj elfexe link-archive tls complex trim debug parallel gnuasm wide abi128 msabi cfi prune sections cleanup ilp32 realmode thunks sibling pie pic shared stack8
test: bootstrap test-fast test-abi differential
	@set -e; for suite in $(SUITES) standalone; do \
		CC="$(CC)" HAYA="$(HAYA)" tests/$$suite/run.sh; \
	done
	HAYA="$(HAYA)" tests/shared/bootstrap.sh
	HAYA="$(HAYA)" tests/linux/check-adapter
	HAYA="$(HAYA)" tests/linux/check-host.sh
	python3 tests/linux/check-boot.py

linux-smoke: bootstrap
	HAYA="$(HAYA)" tests/linux/run.sh "$(LINUX_SRC)"

# Instrument the compiler that processes the test programs.
build/sanitize: $(SRC) $(HEADERS) build/resources.o
	$(CC) $(CPPFLAGS) $(WARN) -std=c11 -O1 -g -DHAYA_BUNDLED \
		-fno-omit-frame-pointer -no-pie -fsanitize=address,undefined \
		-fno-sanitize-recover=all $(SRC) build/resources.o -o $@

sanitize: build/sanitize build/stage1
	@set -e; export HAYA="$(CURDIR)/build/sanitize" HAYA_HOME=; \
		export ASAN_OPTIONS=detect_leaks=0 UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1; \
		"$$HAYA" $(SELF) -o build/sanitized-stage; \
		"$$HAYA" -r $(RUNTIME) -o build/sanitized-runtime.o; \
		"$$HAYA" -r $(MATH) -o build/sanitized-math.o; \
		cmp build/sanitized-stage build/stage1; \
		cmp build/sanitized-runtime.o lib/haya.o; \
		cmp build/sanitized-math.o lib/hayam.o; \
		tests/run.sh; \
		for suite in $(SUITES); do \
			CC="$(CC)" tests/$$suite/run.sh; \
		done

bench: haya
	CC="$(CC)" HAYA="$(HAYA)" python3 bench/run.py

bench-self: haya
	python3 bench/self.py

package: bootstrap
	python3 tools/package.py

install: haya
	install -d "$(DESTDIR)$(PREFIX)/bin"
	install -m 755 haya "$(DESTDIR)$(PREFIX)/bin/haya"

clean:
	$(RM) -r build
	$(RM) haya $(LIBS)
