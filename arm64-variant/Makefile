# ============================================================================
# FILE: Makefile  (AArch64 variant — split CRC translation unit)
# ============================================================================
CXX        ?= c++
CXXFLAGS   ?= -std=c++23 -O2 -g -Wall -Wextra -Iinclude
ARCHFLAGS  ?= -march=armv8-a+crc     # applied ONLY to src/simd_arm64_crc.cpp

BUILD := build
BIN   := tests/test_simd tests/test_status tests/bench_simd

all: $(BIN)

$(BUILD):
	mkdir -p $@

$(BUILD)/simd_arm64.o: src/simd_arm64.cpp include/ntk/simd.hpp | $(BUILD)
	$(CXX) $(CXXFLAGS) -c $< -o $@

$(BUILD)/simd_arm64_crc.o: src/simd_arm64_crc.cpp | $(BUILD)
	$(CXX) $(CXXFLAGS) $(ARCHFLAGS) -c $< -o $@

$(BUILD)/test_simd.o: tests/test_simd.cpp include/ntk/simd.hpp | $(BUILD)
	$(CXX) $(CXXFLAGS) -c $< -o $@

$(BUILD)/test_status.o: tests/test_status.cpp include/ntk/status.hpp | $(BUILD)
	$(CXX) $(CXXFLAGS) -c $< -o $@

$(BUILD)/bench_simd.o: tests/bench_simd.cpp include/ntk/simd.hpp | $(BUILD)
	$(CXX) $(CXXFLAGS) -c $< -o $@

tests/test_simd: $(BUILD)/test_simd.o $(BUILD)/simd_arm64.o $(BUILD)/simd_arm64_crc.o
	$(CXX) $^ -o $@

tests/test_status: $(BUILD)/test_status.o
	$(CXX) $^ -o $@

tests/bench_simd: $(BUILD)/bench_simd.o $(BUILD)/simd_arm64.o $(BUILD)/simd_arm64_crc.o
	$(CXX) $^ -o $@

run: all
	./tests/test_simd
	./tests/test_status
	@echo "--- bench ---"
	./tests/bench_simd

clean:
	rm -rf $(BUILD) $(BIN)

.PHONY: all run clean
