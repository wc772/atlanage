CC      = gcc
NASM    = nasm
CFLAGS  = -O2 -Wall -Wno-unused-but-set-variable -Wno-unused-variable -std=c11 -IC参考 -IC参考/运行时
SRCDIR  = C参考
RTDIR   = C参考/运行时
SRC     = $(SRCDIR)/lexer.c $(SRCDIR)/ast.c $(SRCDIR)/parser.c $(SRCDIR)/semantic.c $(SRCDIR)/codegen.c $(SRCDIR)/main.c
OBJ     = $(SRC:.c=.o)
TARGET  = atlc.exe

RT_OBJS = atl_entry.obj atl_lib.obj runtime.obj common.obj gc.obj atl_ui.obj atl_ctx.obj

all: $(TARGET) $(RT_OBJS)

$(TARGET): $(OBJ)
	$(CC) $(CFLAGS) -o $@ $(OBJ) -lkernel32 -luser32 -lgdi32 -lwininet -lws2_32 -lshell32

%.o: %.c
	$(CC) $(CFLAGS) -c -o $@ $<

atl_entry.obj: $(RTDIR)/atl_entry.asm
	$(NASM) -f win64 $< -o $@

atl_lib.obj: $(RTDIR)/atl_lib.c
	$(CC) -c -O2 -ffreestanding -std=c11 -IC参考 -IC参考/运行时 $< -o $@

runtime.obj: $(RTDIR)/runtime.c
	$(CC) -c -O2 -ffreestanding -std=c11 -IC参考 -IC参考/运行时 $< -o $@

common.obj: $(RTDIR)/common.c
	$(CC) -c -O2 -ffreestanding -std=c11 -IC参考 -IC参考/运行时 $< -o $@

gc.obj: $(RTDIR)/gc.c
	$(CC) -c -O2 -ffreestanding -std=c11 -IC参考 -IC参考/运行时 $< -o $@

atl_ui.obj: $(RTDIR)/atl_ui.c
	$(CC) -c -O2 -ffreestanding -std=c11 -IC参考 -IC参考/运行时 $< -o $@

atl_ctx.obj: $(RTDIR)/atl_ctx.asm
	$(NASM) -f win64 $< -o $@

$(SRCDIR)/lexer.o:  $(SRCDIR)/lexer.c  $(SRCDIR)/lexer.h  $(RTDIR)/common.h $(RTDIR)/atl_lib.h
$(SRCDIR)/ast.o:    $(SRCDIR)/ast.c    $(SRCDIR)/ast.h    $(RTDIR)/common.h $(SRCDIR)/lexer.h
$(SRCDIR)/parser.o: $(SRCDIR)/parser.c $(SRCDIR)/parser.h $(SRCDIR)/ast.h $(SRCDIR)/lexer.h $(RTDIR)/common.h
$(SRCDIR)/semantic.o: $(SRCDIR)/semantic.c $(SRCDIR)/semantic.h $(SRCDIR)/ast.h $(SRCDIR)/lexer.h $(RTDIR)/common.h
$(SRCDIR)/codegen.o: $(SRCDIR)/codegen.c $(SRCDIR)/codegen.h $(SRCDIR)/semantic.h $(SRCDIR)/lexer.h $(RTDIR)/common.h
$(SRCDIR)/main.o:   $(SRCDIR)/main.c   $(RTDIR)/common.h $(SRCDIR)/lexer.h $(SRCDIR)/ast.h $(SRCDIR)/parser.h $(SRCDIR)/semantic.h $(SRCDIR)/codegen.h

clean:
	del /Q $(OBJ) $(TARGET) $(RT_OBJS) 2>nul || true

test: $(TARGET)
	$(TARGET) --lex 测试\01_变量声明.at > test_lex.txt 2>&1
	type test_lex.txt

.PHONY: all clean test
