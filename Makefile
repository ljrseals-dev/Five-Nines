CXX ?= g++
CC ?= cc
STD := -std=c++23
WARN := -Wall -Wextra -Wpedantic
CFLAGS := -std=c11 -O2 -Wall -Wextra -Wpedantic -Werror
INC := -Iinclude -Ithird_party/sds/include
BUILD ?= build
TARGET_ARCH ?= $(shell uname -m 2>/dev/null || echo unknown)
RUNNER ?=
LDFLAGS := -pthread
CORE := $(filter-out src/demo_main.cpp src/simd_arm64_crc.cpp,$(wildcard src/*.cpp))
SDS_OBJ := $(BUILD)/sds.o
SDS_ASAN_OBJ := $(BUILD)/sds_asan.o
SDS_TSAN_OBJ := $(BUILD)/sds_tsan.o
ifneq (,$(filter aarch64 arm64,$(TARGET_ARCH)))
ARCH_OBJ := $(BUILD)/simd_arm64_crc.o
endif
.PHONY: all compiler-info test test-asan test-tsan test-arm-shim demo cross-arm64 clean help
all: $(BUILD)/ntk_demo $(BUILD)/ntk_tests
compiler-info:
	$(CXX) --version
	$(CC) --version
$(BUILD)/sds.o: third_party/sds/src/sds.c third_party/sds/include/sds.h | $(BUILD)
	$(CC) $(CFLAGS) -Ithird_party/sds/include -c $< -o $@
$(BUILD)/sds_asan.o: third_party/sds/src/sds.c third_party/sds/include/sds.h | $(BUILD)
	$(CC) -std=c11 -O1 -g -Wall -Wextra -Wpedantic -Werror -fsanitize=address,undefined -fno-sanitize-recover=undefined -Ithird_party/sds/include -c $< -o $@
$(BUILD)/sds_tsan.o: third_party/sds/src/sds.c third_party/sds/include/sds.h | $(BUILD)
	$(CC) -std=c11 -O1 -g -Wall -Wextra -Wpedantic -Werror -fsanitize=thread -Ithird_party/sds/include -c $< -o $@
$(BUILD)/simd_arm64_crc.o: src/simd_arm64_crc.cpp | $(BUILD)
	$(CXX) $(STD) -O2 $(WARN) $(INC) -march=armv8-a+crc -c $< -o $@
$(BUILD)/ntk_demo: $(CORE) src/demo_main.cpp $(ARCH_OBJ) $(SDS_OBJ) | $(BUILD)
	$(CXX) $(STD) -O2 $(WARN) $(INC) $(CORE) src/demo_main.cpp $(ARCH_OBJ) $(SDS_OBJ) $(LDFLAGS) -o $@
$(BUILD)/ntk_tests: $(CORE) tests/test_ntk.cpp $(ARCH_OBJ) $(SDS_OBJ) | $(BUILD)
	$(CXX) $(STD) -O2 $(WARN) $(INC) $(CORE) tests/test_ntk.cpp $(ARCH_OBJ) $(SDS_OBJ) $(LDFLAGS) -o $@
$(BUILD)/ntk_tests_asan: $(CORE) tests/test_ntk.cpp $(ARCH_OBJ) $(SDS_ASAN_OBJ) | $(BUILD)
	$(CXX) $(STD) -O1 -g $(WARN) $(INC) -fsanitize=address,undefined -fno-sanitize-recover=undefined $(CORE) tests/test_ntk.cpp $(ARCH_OBJ) $(SDS_ASAN_OBJ) $(LDFLAGS) -o $@
$(BUILD)/ntk_tests_tsan: $(CORE) tests/test_ntk.cpp $(ARCH_OBJ) $(SDS_TSAN_OBJ) | $(BUILD)
	$(CXX) $(STD) -O1 -g $(WARN) $(INC) -fsanitize=thread $(CORE) tests/test_ntk.cpp $(ARCH_OBJ) $(SDS_TSAN_OBJ) $(LDFLAGS) -o $@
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
cross-arm64:
	$(MAKE) BUILD=build-arm64 CXX=aarch64-linux-gnu-g++ CC=aarch64-linux-gnu-gcc TARGET_ARCH=aarch64 RUNNER="qemu-aarch64 -L /usr/aarch64-linux-gnu" test
$(BUILD):
	mkdir -p $@
clean:
	rm -rf build build-arm64
help:
	@echo "Targets: all compiler-info test test-asan test-tsan test-arm-shim demo cross-arm64 clean"
