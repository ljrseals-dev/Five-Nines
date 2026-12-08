# Portable Makefile for ntk (Linux / macOS / Windows-with-MinGW-or-Clang)
# Default: g++ or clang++ on the host. Override CXX= as needed.
#
# Windows notes:
#   - MinGW/MSYS2 or LLVM clang: `make` works (use -pthread or omit; std::thread is enough).
#   - MSVC: prefer the CI job that invokes cl.exe directly; this Makefile is POSIX-oriented.
#
CXX         ?= g++
STD         := -std=c++23
WARN        := -Wall -Wextra -Wpedantic
INC         := -Iinclude
BUILD       ?= build
TARGET_ARCH ?= $(shell uname -m 2>/dev/null || echo unknown)
RUNNER      ?=
UNAME_S     := $(shell uname -s 2>/dev/null || echo Unknown)

# Link flags: -pthread is required on Linux/glibc for std::thread; harmless or
# equivalent on macOS/Clang; on Windows MinGW it pulls winpthread.
ifeq ($(UNAME_S),Darwin)
  LDFLAGS   := -pthread
  # Apple Clang is fine with C++23 on recent Xcode.
  CXX       ?= clang++
else ifeq ($(findstring MINGW,$(UNAME_S))$(findstring MSYS,$(UNAME_S))$(findstring CYGWIN,$(UNAME_S)),)
  # Linux and other Unix
  LDFLAGS   := -pthread
else
  # Windows-ish environments that still speak make
  LDFLAGS   := -pthread
endif

CORE := $(filter-out src/demo_main.cpp src/simd_arm64_crc.cpp,$(wildcard src/*.cpp))
ifneq (,$(filter aarch64 arm64,$(TARGET_ARCH)))
ARCH_OBJ := $(BUILD)/simd_arm64_crc.o
endif

.PHONY: all test test-asan test-tsan test-arm-shim demo cross-arm64 clean help

all: $(BUILD)/ntk_demo $(BUILD)/ntk_tests

$(BUILD)/simd_arm64_crc.o: src/simd_arm64_crc.cpp | $(BUILD)
	$(CXX) $(STD) -O2 $(WARN) $(INC) -march=armv8-a+crc -c $< -o $@

$(BUILD)/ntk_demo: $(CORE) src/demo_main.cpp $(ARCH_OBJ) | $(BUILD)
	$(CXX) $(STD) -O2 $(WARN) $(INC) $^ $(LDFLAGS) -o $@

$(BUILD)/ntk_tests: $(CORE) tests/test_ntk.cpp $(ARCH_OBJ) | $(BUILD)
	$(CXX) $(STD) -O2 $(WARN) $(INC) $^ $(LDFLAGS) -o $@

# Sanitizer builds (Linux + macOS with recent Clang/GCC; not used on MSVC).
$(BUILD)/ntk_tests_asan: $(CORE) tests/test_ntk.cpp $(ARCH_OBJ) | $(BUILD)
	$(CXX) $(STD) -O1 -g $(WARN) $(INC) -fsanitize=address,undefined -fno-sanitize-recover=undefined $^ $(LDFLAGS) -o $@

$(BUILD)/ntk_tests_tsan: $(CORE) tests/test_ntk.cpp $(ARCH_OBJ) | $(BUILD)
	$(CXX) $(STD) -O1 -g $(WARN) $(INC) -fsanitize=thread $^ $(LDFLAGS) -o $@

# AArch64 code path on an x86 host, against portable stand-ins for the NEON/CRC intrinsics.
$(BUILD)/simd_arm_shim_test: src/simd.cpp src/simd_arm64_crc.cpp tests/test_simd_arm_shim.cpp | $(BUILD)
	$(CXX) $(STD) -O1 -g $(WARN) $(INC) -Itests/arm_shim -DNTK_ARM_SHIM_TEST -D__ARM_FEATURE_CRC32=1 $^ -o $@

test: $(BUILD)/ntk_tests
	$(RUNNER) $(BUILD)/ntk_tests
test-asan: $(BUILD)/ntk_tests_asan
	$(RUNNER) $(BUILD)/ntk_tests_asan
test-tsan: $(BUILD)/ntk_tests_tsan
	$(RUNNER) $(BUILD)/ntk_tests_tsan
test-arm-shim: $(BUILD)/simd_arm_shim_test
	$(BUILD)/simd_arm_shim_test
demo: $(BUILD)/ntk_demo
	$(RUNNER) $(BUILD)/ntk_demo

# Cross-build for AArch64 and run under qemu-user (needs g++-aarch64-linux-gnu and qemu-user).
cross-arm64:
	$(MAKE) BUILD=build-arm64 CXX=aarch64-linux-gnu-g++ TARGET_ARCH=aarch64 \
	  RUNNER="qemu-aarch64 -L /usr/aarch64-linux-gnu" test

$(BUILD):
	mkdir -p $@
clean:
	rm -rf build build-arm64
help:
	@echo "Targets: all test test-asan test-tsan test-arm-shim demo cross-arm64 clean"
	@echo "Override: CXX=clang++ BUILD=out TARGET_ARCH=aarch64"
