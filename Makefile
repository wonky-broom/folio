CXX      := g++
AR       := ar
CXXFLAGS := -std=c++20 -O2 -Wall -Wextra -Wpedantic -Iinclude

BUILD_DIR := build
LIB_SRCS  := src/sha256.cpp src/json.cpp src/zip.cpp src/fpg.cpp src/folio.cpp
LIB_OBJS  := $(patsubst src/%.cpp,$(BUILD_DIR)/%.o,$(LIB_SRCS))

LIB       := $(BUILD_DIR)/libfolio.a
CLI       := $(BUILD_DIR)/folio
TEST_BIN  := $(BUILD_DIR)/test_folio

.PHONY: all test clean

all: $(LIB) $(CLI)

$(BUILD_DIR):
	mkdir -p $(BUILD_DIR)

$(BUILD_DIR)/%.o: src/%.cpp | $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) -c $< -o $@

$(LIB): $(LIB_OBJS)
	$(AR) rcs $@ $^

$(CLI): src/cli.cpp $(LIB) | $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) src/cli.cpp $(LIB) -o $@

$(TEST_BIN): tests/test_folio.cpp $(LIB) | $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) tests/test_folio.cpp $(LIB) -o $@

test: $(TEST_BIN)
	./$(TEST_BIN)

clean:
	rm -rf $(BUILD_DIR)
