CC      ?= cc
AR      ?= ar
CFLAGS  ?= -std=c99 -O2 -Wall -Wextra -Wpedantic
CPPFLAGS += -Iinclude
# Needed by the tree search only.
LDLIBS  += -lm
# For Windows (MinGW-w64), programs are named *.exe and threads need no flag.
# Elsewhere the parallel module, and it alone, needs POSIX threads.
TARGET := $(shell $(CC) -dumpmachine)
ifneq (,$(findstring mingw,$(TARGET))$(findstring windows-gnu,$(TARGET)))
EXE     := .exe
THREADS :=
else
EXE     :=
THREADS := -pthread
endif
# Command that runs the tests, e.g. wine for a cross build.
RUN     ?=

# Largest board radius, if not the default of 8, for example MAX_RADIUS=20. Such
# a build gets a directory of its own, because its objects fit no other build.
MAX_RADIUS ?=
ifneq ($(MAX_RADIUS),)
CPPFLAGS += -DHR_MAX_RADIUS=$(MAX_RADIUS)
BUILD := build/r$(MAX_RADIUS)
else
BUILD := build
endif
LIB   := $(BUILD)/libhexreclaim.a
OBJS  := $(BUILD)/hexreclaim.o $(BUILD)/hexreclaim_mcts.o \
         $(BUILD)/hexreclaim_solve.o $(BUILD)/hexreclaim_parallel.o
TESTS := $(patsubst %,$(BUILD)/%$(EXE),test_hexreclaim test_sim test_mcts \
                                        test_solve test_parallel)
PROGS := $(patsubst %,$(BUILD)/%$(EXE),play mc solve) $(TESTS)

.PHONY: all test clean

all: $(LIB) $(PROGS)

$(BUILD):
	mkdir -p $@

$(BUILD)/hexreclaim.o: src/hexreclaim.c include/hexreclaim.h | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) -c $< -o $@

$(BUILD)/hexreclaim_mcts.o: src/hexreclaim_mcts.c include/hexreclaim_mcts.h \
		include/hexreclaim.h | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) -c $< -o $@

$(BUILD)/hexreclaim_solve.o: src/hexreclaim_solve.c include/hexreclaim_solve.h \
		include/hexreclaim.h | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) -c $< -o $@

$(BUILD)/hexreclaim_parallel.o: src/hexreclaim_parallel.c \
		include/hexreclaim_parallel.h include/hexreclaim_mcts.h \
		include/hexreclaim.h | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(THREADS) -c $< -o $@

$(LIB): $(OBJS)
	$(AR) rcs $@ $^

$(BUILD)/play$(EXE): examples/play.c $(LIB) include/hexreclaim.h \
		include/hexreclaim_mcts.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) $< $(LIB) $(LDLIBS) -o $@

$(BUILD)/mc$(EXE): examples/mc.c $(LIB) include/hexreclaim.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) $< $(LIB) -o $@

$(BUILD)/solve$(EXE): examples/solve.c $(LIB) include/hexreclaim.h \
		include/hexreclaim_solve.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) $< $(LIB) -o $@

$(BUILD)/test_hexreclaim$(EXE): tests/test_hexreclaim.c $(LIB) \
		include/hexreclaim.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) $< $(LIB) -o $@

$(BUILD)/test_sim$(EXE): tests/test_sim.c $(LIB) include/hexreclaim.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) $< $(LIB) -o $@

$(BUILD)/test_mcts$(EXE): tests/test_mcts.c tests/tree_check.h $(LIB) \
		include/hexreclaim.h include/hexreclaim_mcts.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) $< $(LIB) $(LDLIBS) -o $@

$(BUILD)/test_solve$(EXE): tests/test_solve.c $(LIB) include/hexreclaim.h \
		include/hexreclaim_mcts.h include/hexreclaim_solve.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) $< $(LIB) $(LDLIBS) -o $@

$(BUILD)/test_parallel$(EXE): tests/test_parallel.c tests/tree_check.h $(LIB) \
		include/hexreclaim.h include/hexreclaim_mcts.h \
		include/hexreclaim_parallel.h include/hexreclaim_solve.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $(THREADS) $(LDFLAGS) $< $(LIB) $(LDLIBS) -o $@

test: $(TESTS)
	$(RUN) ./$(BUILD)/test_hexreclaim$(EXE)
	$(RUN) ./$(BUILD)/test_sim$(EXE)
	$(RUN) ./$(BUILD)/test_mcts$(EXE)
	$(RUN) ./$(BUILD)/test_solve$(EXE)
	$(RUN) ./$(BUILD)/test_parallel$(EXE)

clean:
	rm -rf $(BUILD)
