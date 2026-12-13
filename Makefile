CC      = gcc
CFLAGS  = -Wall -Wextra -g
FUSE_CF = $(shell pkg-config fuse --cflags) -DFUSE_USE_VERSION=26
FUSE_LD = $(shell pkg-config fuse --libs)

all: mkfs miFUSE

mkfs: mkfs.c disco.c miFUSE.h disco.h
	$(CC) $(CFLAGS) -o $@ mkfs.c disco.c

miFUSE: miFUSE.c disco.c miFUSE.h disco.h
	$(CC) $(CFLAGS) $(FUSE_CF) -o $@ miFUSE.c disco.c $(FUSE_LD)

clean:
	rm -f mkfs miFUSE *.o

.PHONY: all clean
