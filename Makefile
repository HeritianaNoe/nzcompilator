CC ?= clang
CFLAGS ?= -std=c17 -Wall -Wextra -O2 $(shell llvm-config --cflags)
LDFLAGS ?= $(shell llvm-config --ldflags --libs core bitwriter analysis)

SRCS = main.c nz_lexer.c nz_ast.c nz_parser.c nz_sema.c nz_codegen.c
OBJS = $(SRCS:.c=.o)

all: nzc nz_runtime.o

nzc: $(OBJS)
	$(CC) $(OBJS) -o $@ $(LDFLAGS)

nz_runtime.o: nz_runtime.c
	$(CC) -std=c17 -Wall -Wextra -O2 -c nz_runtime.c -o nz_runtime.o

%.o: %.c
	$(CC) $(CFLAGS) -c $< -o $@

run-sample: nzc nz_runtime.o test.nz
	./nzc test.nz -o test.ll --bc test.bc
	$(CC) -O2 test.ll nz_runtime.o -o test_app
	./test_app

clean:
	rm -f $(OBJS) nz_runtime.o nzc test.ll test.bc test_app test_app.exe