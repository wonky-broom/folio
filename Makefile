CC       := gcc
CXX      := g++
AR       := ar
CFLAGS   := -std=c11 -O2 -Wall -Wextra -Ithird_party/monocypher -Ithird_party/micro-ecc -DuECC_PLATFORM=uECC_arch_other -DuECC_OPTIMIZATION_LEVEL=2 -DuECC_SUPPORTS_secp256r1=1 -DuECC_SUPPORTS_secp160r1=0 -DuECC_SUPPORTS_secp192r1=0 -DuECC_SUPPORTS_secp224r1=0 -DuECC_SUPPORTS_secp256k1=0
CXXFLAGS := -std=c++20 -O2 -Wall -Wextra -Wpedantic -MMD -MP -Iinclude -Ithird_party/monocypher -Ithird_party/micro-ecc -Ithird_party/stb

BUILD_DIR := build
LIB_SRCS  := src/sha256.cpp src/json.cpp src/zip.cpp src/fpg.cpp src/crypto.cpp src/forms.cpp src/ttf_subset.cpp src/math.cpp src/folio.cpp src/folio_c.cpp src/markdown.cpp src/odt.cpp src/render.cpp src/pdf_export.cpp
C_SRCS    := third_party/monocypher/monocypher.c third_party/monocypher/monocypher-ed25519.c third_party/micro-ecc/uECC.c
LIB_OBJS  := $(patsubst src/%.cpp,$(BUILD_DIR)/%.o,$(LIB_SRCS))
DEPS      := $(LIB_OBJS:.o=.d)
MONO_OBJS := $(BUILD_DIR)/monocypher.o $(BUILD_DIR)/monocypher-ed25519.o $(BUILD_DIR)/uECC.o

LIB       := $(BUILD_DIR)/libfolio.a
CLI       := $(BUILD_DIR)/folio
TEST_BIN  := $(BUILD_DIR)/test_folio

.PHONY: all test wasm clean

all: $(LIB) $(CLI)

$(BUILD_DIR):
	mkdir -p $(BUILD_DIR)

$(BUILD_DIR)/monocypher.o: third_party/monocypher/monocypher.c | $(BUILD_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD_DIR)/monocypher-ed25519.o: third_party/monocypher/monocypher-ed25519.c | $(BUILD_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD_DIR)/uECC.o: third_party/micro-ecc/uECC.c | $(BUILD_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD_DIR)/%.o: src/%.cpp | $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) -c $< -o $@

$(LIB): $(LIB_OBJS) $(MONO_OBJS)
	$(AR) rcs $@ $^

$(CLI): src/cli.cpp $(LIB) | $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) src/cli.cpp $(LIB) -o $@

$(TEST_BIN): tests/test_folio.cpp $(LIB) | $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) tests/test_folio.cpp $(LIB) -o $@

test: $(TEST_BIN)
	./$(TEST_BIN)

wasm: web/folio_wasm.cpp $(LIB_SRCS) $(C_SRCS)
	em++ -std=c++20 -O2 -Iinclude -Ithird_party/monocypher -Ithird_party/stb \
	  web/folio_wasm.cpp $(LIB_SRCS) $(C_SRCS) \
	  -s MODULARIZE=1 -s EXPORT_NAME=FolioModule \
	  -s EXPORTED_FUNCTIONS='["_malloc","_free","_folio_wasm_open","_folio_wasm_render_page","_folio_wasm_rgba_ptr","_folio_wasm_rgba_width","_folio_wasm_rgba_height","_folio_wasm_close"]' \
	  -s EXPORTED_RUNTIME_METHODS='["ccall","HEAPU8"]' \
	  -s ALLOW_MEMORY_GROWTH=1 -o web/folio.js

clean:
	rm -rf $(BUILD_DIR)

-include $(DEPS)
