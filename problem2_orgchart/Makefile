CXX ?= g++
WERROR ?=
CXXFLAGS_BASE := -std=c++23 -Iinclude -Wall -Wextra -Wpedantic -Wconversion -Wshadow $(WERROR)
CXXFLAGS ?= -O2
DEPFLAGS := -MMD -MP
SAN_FLAGS := -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer -fno-sanitize-recover=all

UNAME_S := $(shell uname -s)
ifeq ($(UNAME_S),Linux)
ASAN_ENV := ASAN_OPTIONS=detect_leaks=1:strict_string_checks=1
else
ASAN_ENV := ASAN_OPTIONS=strict_string_checks=1
endif
UBSAN_ENV := UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1

BUILD_DIR ?= build
CORE_SRCS := src/org_chart.cpp src/csv.cpp src/fuzzy.cpp src/render.cpp src/cli.cpp
ALL_SRCS := $(CORE_SRCS) src/main.cpp
CORE_OBJS := $(patsubst src/%.cpp,$(BUILD_DIR)/%.o,$(CORE_SRCS))
DEPS := $(patsubst src/%.cpp,$(BUILD_DIR)/%.d,$(ALL_SRCS)) $(BUILD_DIR)/test_main.d $(BUILD_DIR)/bench.d

TARGET ?= orgchart
TEST_BIN := $(BUILD_DIR)/orgchart_tests
SAN_BIN := $(BUILD_DIR)/orgchart_tests_san
BENCH_BIN := $(BUILD_DIR)/orgchart_bench

.PHONY: all test sanitize bench clang clean

all: $(TARGET)

$(BUILD_DIR):
	@mkdir -p $(BUILD_DIR)

$(BUILD_DIR)/%.o: src/%.cpp | $(BUILD_DIR)
	$(CXX) $(CXXFLAGS_BASE) $(CXXFLAGS) $(DEPFLAGS) -c $< -o $@

$(BUILD_DIR)/test_main.o: tests/test_main.cpp | $(BUILD_DIR)
	$(CXX) $(CXXFLAGS_BASE) $(CXXFLAGS) $(DEPFLAGS) -c $< -o $@

$(BUILD_DIR)/bench.o: bench/bench.cpp | $(BUILD_DIR)
	$(CXX) $(CXXFLAGS_BASE) $(CXXFLAGS) $(DEPFLAGS) -c $< -o $@

$(TARGET): $(CORE_OBJS) $(BUILD_DIR)/main.o
	$(CXX) $(CXXFLAGS_BASE) $(CXXFLAGS) $^ -o $@

$(TEST_BIN): $(CORE_OBJS) $(BUILD_DIR)/test_main.o
	$(CXX) $(CXXFLAGS_BASE) $(CXXFLAGS) $^ -o $@

$(BENCH_BIN): $(BUILD_DIR)/org_chart.o $(BUILD_DIR)/fuzzy.o $(BUILD_DIR)/bench.o
	$(CXX) $(CXXFLAGS_BASE) $(CXXFLAGS) $^ -o $@

-include $(DEPS)

test: $(TEST_BIN)
	./$(TEST_BIN)

sanitize: | $(BUILD_DIR)
	$(CXX) $(CXXFLAGS_BASE) -Werror $(SAN_FLAGS) $(CORE_SRCS) tests/test_main.cpp -o $(SAN_BIN)
	$(ASAN_ENV) $(UBSAN_ENV) ./$(SAN_BIN)

bench: $(BENCH_BIN)
	./$(BENCH_BIN)

clang:
	rm -rf build-clang
	$(MAKE) CXX=clang++ WERROR=-Werror BUILD_DIR=build-clang TARGET=build-clang/orgchart all test

clean:
	rm -rf build build-clang $(TARGET)
