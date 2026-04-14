# ─── FlexQL C++ Makefile ──────────────────────────────────────────────────────

CXX      ?= g++
CXXFLAGS := -std=c++17 -Wall -Wextra -O2 -g \
            -I$(CURDIR)/include
LDFLAGS  := -lpthread

BUILD    := build
BIN      := bin

# ─── Source groups ─────────────────────────────────────────────────────────────
COMMON_SRCS := \
    src/network/net.cpp         \
    src/parser/parser.cpp       \
    src/storage/storage.cpp     \
    src/cache/cache.cpp         \
    src/expiration/expiration.cpp

CLIENT_SRC  := src/client/client.cpp
REPL_SRC    := src/client/repl.cpp
SERVER_SRC  := src/server/server.cpp

# ─── Object files ──────────────────────────────────────────────────────────────
COMMON_OBJS := $(patsubst src/%.cpp,$(BUILD)/%.o,$(COMMON_SRCS))
CLIENT_OBJ  := $(BUILD)/client/client.o
REPL_OBJ    := $(BUILD)/client/repl.o
SERVER_OBJ  := $(BUILD)/server/server.o

ALL_OBJS    := $(COMMON_OBJS) $(CLIENT_OBJ) $(REPL_OBJ) $(SERVER_OBJ)

# ─── Phony targets ─────────────────────────────────────────────────────────────
.PHONY: all clean dirs test benchmark

all: dirs $(BIN)/flexql-server $(BIN)/flexql-client $(BIN)/libflexql.a

# ─── Create output directories ─────────────────────────────────────────────────
dirs:
	@mkdir -p $(BIN) \
	    $(BUILD)/network    \
	    $(BUILD)/parser     \
	    $(BUILD)/storage    \
	    $(BUILD)/cache      \
	    $(BUILD)/expiration \
	    $(BUILD)/server     \
	    $(BUILD)/client     \
	    $(BUILD)/tests

# ─── Server binary ─────────────────────────────────────────────────────────────
$(BIN)/flexql-server: $(COMMON_OBJS) $(SERVER_OBJ)
	$(CXX) $(CXXFLAGS) -o $@ $^ $(LDFLAGS)
	@echo "  LD  $@"

# ─── Static client library (embed in user apps) ────────────────────────────────
$(BIN)/libflexql.a: $(COMMON_OBJS) $(CLIENT_OBJ)
	ar rcs $@ $^
	@echo "  AR  $@"

# ─── Interactive REPL client ───────────────────────────────────────────────────
$(BIN)/flexql-client: $(REPL_OBJ) $(CLIENT_OBJ) $(COMMON_OBJS)
	$(CXX) $(CXXFLAGS) -o $@ $^ $(LDFLAGS)
	@echo "  LD  $@"

# ─── Generic compile rule ──────────────────────────────────────────────────────
$(BUILD)/%.o: src/%.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -c -o $@ $<
	@echo "  CXX $<"

# ─── Tests ─────────────────────────────────────────────────────────────────────
TEST_SRCS := $(filter-out tests/benchmark.cpp, $(wildcard tests/*.cpp))
TEST_BINS := $(patsubst tests/%.cpp,$(BIN)/test_%,$(TEST_SRCS))

$(BIN)/test_%: tests/%.cpp $(COMMON_OBJS) $(CLIENT_OBJ)
	@mkdir -p $(BUILD)/tests
	$(CXX) $(CXXFLAGS) -o $@ $^ $(LDFLAGS)

test: dirs all $(TEST_BINS)
	@echo ""; \
	PASS=0; FAIL=0; \
	for t in $(TEST_BINS); do \
	    echo "──── $$t ────"; \
	    if $$t; then PASS=$$((PASS+1)); else FAIL=$$((FAIL+1)); fi; \
	done; \
	echo ""; echo "Tests: $$PASS passed, $$FAIL failed"; \
	[ $$FAIL -eq 0 ]

# ─── Benchmark ─────────────────────────────────────────────────────────────────
$(BIN)/benchmark: tests/benchmark.cpp $(COMMON_OBJS) $(CLIENT_OBJ)
	$(CXX) $(CXXFLAGS) -O3 -o $@ $^ $(LDFLAGS)

benchmark: dirs $(BIN)/benchmark
	@echo "Starting server for benchmark..."
	@$(BIN)/flexql-server 9001 &
	@sleep 0.3
	@$(BIN)/benchmark 127.0.0.1 9001
	@pkill -f "flexql-server 9001" || true

# ─── Clean ─────────────────────────────────────────────────────────────────────
clean:
	rm -rf $(BUILD) $(BIN)