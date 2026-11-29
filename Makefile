CC      ?= cc
AR      ?= ar
CFLAGS  ?= -std=c99 -O2 -Wall -Wextra -Wpedantic
CPPFLAGS += -Iinclude
# Needed by the tree search only.
LDLIBS  += -lm
# Needed by the parallel module only, which requires POSIX threads.
THREADS := -pthread

BUILD := build
LIB   := $(BUILD)/libhexreclaim.a
OBJS  := $(BUILD)/hexreclaim.o $(BUILD)/hexreclaim_mcts.o \
         $(BUILD)/hexreclaim_solve.o $(BUILD)/hexreclaim_parallel.o
TESTS := $(BUILD)/test_hexreclaim $(BUILD)/test_sim $(BUILD)/test_mcts \
         $(BUILD)/test_solve $(BUILD)/test_parallel
PROGS := $(BUILD)/play $(BUILD)/mc $(BUILD)/solve $(TESTS)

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

$(BUILD)/play: examples/play.c $(LIB) include/hexreclaim.h \
		include/hexreclaim_mcts.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) $< $(LIB) $(LDLIBS) -o $@

$(BUILD)/mc: examples/mc.c $(LIB) include/hexreclaim.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) $< $(LIB) -o $@

$(BUILD)/solve: examples/solve.c $(LIB) include/hexreclaim.h \
		include/hexreclaim_solve.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) $< $(LIB) -o $@

$(BUILD)/test_hexreclaim: tests/test_hexreclaim.c $(LIB) include/hexreclaim.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) $< $(LIB) -o $@

$(BUILD)/test_sim: tests/test_sim.c $(LIB) include/hexreclaim.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) $< $(LIB) -o $@

$(BUILD)/test_mcts: tests/test_mcts.c tests/tree_check.h $(LIB) \
		include/hexreclaim.h include/hexreclaim_mcts.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) $< $(LIB) $(LDLIBS) -o $@

$(BUILD)/test_solve: tests/test_solve.c $(LIB) include/hexreclaim.h \
		include/hexreclaim_mcts.h include/hexreclaim_solve.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) $< $(LIB) $(LDLIBS) -o $@

$(BUILD)/test_parallel: tests/test_parallel.c tests/tree_check.h $(LIB) \
		include/hexreclaim.h include/hexreclaim_mcts.h \
		include/hexreclaim_parallel.h include/hexreclaim_solve.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $(THREADS) $(LDFLAGS) $< $(LIB) $(LDLIBS) -o $@

test: $(TESTS)
	./$(BUILD)/test_hexreclaim
	./$(BUILD)/test_sim
	./$(BUILD)/test_mcts
	./$(BUILD)/test_solve
	./$(BUILD)/test_parallel

clean:
	rm -rf $(BUILD)
