CC      = gcc
CFLAGS  = -Wall -Wextra -g
FUSE_CF = $(shell pkg-config fuse --cflags) -DFUSE_USE_VERSION=26
FUSE_LD = $(shell pkg-config fuse --libs)

all: mkfs miFUSE

test_fs_ops: test_fs_ops.c miFUSE.c disco.c miFUSE.h disco.h
	$(CC) $(CFLAGS) $(FUSE_CF) -o $@ test_fs_ops.c $(FUSE_LD)

test: test_fs_ops
	./test_fs_ops

mkfs: mkfs.c disco.c miFUSE.h disco.h
	$(CC) $(CFLAGS) -o $@ mkfs.c disco.c

miFUSE: miFUSE.c disco.c miFUSE.h disco.h
	$(CC) $(CFLAGS) $(FUSE_CF) -o $@ miFUSE.c disco.c $(FUSE_LD)

clean:
	rm -f mkfs miFUSE test_fs_ops *.o

.PHONY: all clean test
