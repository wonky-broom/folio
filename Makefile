CC       := gcc
CXX      := g++
AR       := ar
CFLAGS   := -std=c11 -O2 -Wall -Wextra -Ithird_party/monocypher
CXXFLAGS := -std=c++20 -O2 -Wall -Wextra -Wpedantic -MMD -MP -Iinclude -Ithird_party/monocypher -Ithird_party/stb

BUILD_DIR := build
LIB_SRCS  := src/sha256.cpp src/json.cpp src/zip.cpp src/fpg.cpp src/crypto.cpp src/forms.cpp src/ttf_subset.cpp src/math.cpp src/folio.cpp src/folio_c.cpp src/markdown.cpp src/render.cpp
LIB_OBJS  := $(patsubst src/%.cpp,$(BUILD_DIR)/%.o,$(LIB_SRCS))
DEPS      := $(LIB_OBJS:.o=.d)
MONO_OBJS := $(BUILD_DIR)/monocypher.o $(BUILD_DIR)/monocypher-ed25519.o

LIB       := $(BUILD_DIR)/libfolio.a
CLI       := $(BUILD_DIR)/folio
TEST_BIN  := $(BUILD_DIR)/test_folio
VIEWER    := FolioViewer.app/app
SYS1_SDK  := ../sys1-dev/sdk

.PHONY: all test viewer clean

all: $(LIB) $(CLI)

$(BUILD_DIR):
	mkdir -p $(BUILD_DIR)

$(BUILD_DIR)/monocypher.o: third_party/monocypher/monocypher.c | $(BUILD_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD_DIR)/monocypher-ed25519.o: third_party/monocypher/monocypher-ed25519.c | $(BUILD_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD_DIR)/%.o: src/%.cpp | $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) -c $< -o $@

$(LIB): $(LIB_OBJS) $(MONO_OBJS)
	$(AR) rcs $@ $^

$(CLI): src/cli.cpp $(LIB) | $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) src/cli.cpp $(LIB) -o $@

$(TEST_BIN): tests/test_folio.cpp $(LIB) | $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) tests/test_folio.cpp $(LIB) -o $@

viewer: $(VIEWER)

$(VIEWER): apps/folio_viewer.cpp $(LIB)
	mkdir -p FolioViewer.app
	$(CXX) $(CXXFLAGS) -I$(SYS1_SDK) apps/folio_viewer.cpp $(LIB) $(SYS1_SDK)/libsys1.a -lm -o $@.new
	mv -f $@.new $@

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
