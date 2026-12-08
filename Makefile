CXX      ?= c++
CXXFLAGS ?= -std=c++23 -O2 -g -Wall -Wextra -Iinclude
LDFLAGS  ?=

BIN := tests/test_simd tests/test_status

all: $(BIN)

tests/test_simd: tests/test_simd.cpp src/simd.cpp
	$(CXX) $(CXXFLAGS) $^ -o $@ $(LDFLAGS)

tests/test_status: tests/test_status.cpp
	$(CXX) $(CXXFLAGS) $^ -o $@ $(LDFLAGS)

run: all
	./tests/test_simd
	./tests/test_status

clean:
	rm -f $(BIN)

.PHONY: all run clean
