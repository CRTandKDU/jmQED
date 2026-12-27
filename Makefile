CC			= gcc
CFLAGS		= -Wall -Wextra -std=c99 -g -O2 #-D JOY_GC_COLLECT_DEBUG


MM_SRC		= jipc_mm.c
VM_SRC		= jipc_vm.c
JOY_SRC		= joy.c joy_gc.c joy_parser.c joy_prim.c

MM_HDR		= jipc_mm.h
VM_HDR		= jipc.h jipc_internal.h
JOY_HDR		= joy.h joy_internal.h

CURSES_DIR	= C:\Users\chauv\Documents\PDCurses-3.9
LDLIBS		= 

all: test_joy joy_repl joy_tui joy_tui1

# JIPC bytecode VM (needs MM + VM)
main: $(MM_SRC) $(VM_SRC) main.c $(MM_HDR) $(VM_HDR)
	$(CC) $(CFLAGS) -o main $(MM_SRC) $(VM_SRC) main.c $(LDLIBS)

test: $(MM_SRC) $(VM_SRC) test_jipc.c $(MM_HDR) $(VM_HDR)
	$(CC) $(CFLAGS) -o test $(MM_SRC) $(VM_SRC) test_jipc.c $(LDLIBS)

# Joy: MM only — the bytecode engine is not linked
test_joy: $(MM_SRC) $(JOY_SRC) test_joy.c $(MM_HDR) $(JOY_HDR)
	$(CC) $(CFLAGS) -o test_joy $(MM_SRC) $(JOY_SRC) test_joy.c $(LDLIBS)

joy_repl: $(MM_SRC) $(JOY_SRC) joy_repl.c $(MM_HDR) $(JOY_HDR)
	$(CC) $(CFLAGS) -o joy_repl $(MM_SRC) $(JOY_SRC) joy_repl.c $(LDLIBS)

joy_tui: $(MM_SRC) $(JOY_SRC) joy_repl_tui.c $(MM_HDR) $(JOY_HDR)
	$(CC) $(CFLAGS) -I$(CURSES_DIR) -o joy_tui $(MM_SRC) $(JOY_SRC) joy_repl_tui.c $(CURSES_DIR)\wincon\pdcurses.a

joy_tui1: $(MM_SRC) $(JOY_SRC) joy_repl_tui1.c $(MM_HDR) $(JOY_HDR)
	$(CC) $(CFLAGS) -I$(CURSES_DIR) -o joy_tui1 $(MM_SRC) $(JOY_SRC) joy_repl_tui1.c $(CURSES_DIR)\wincon\pdcurses.a


run_test: test
	./test

run_joy: test_joy
	./test_joy

run_repl: joy_repl
	./joy_repl

run_all: run_test run_joy

gc_stress: CFLAGS += -DJOY_GC_THRESHOLD=1
gc_stress: test_joy

clean:
	-rm -f main test test_joy joy_repl joy_repl_tui\
	       main.exe test.exe test_joy.exe joy_repl.exe joy_repl_tui.exe *.o

.PHONY: all run_test run_joy run_repl run_all clean
