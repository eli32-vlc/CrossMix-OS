CC ?= aarch64-linux-gnu-gcc
CFLAGS ?= -O2 -Wall -Wextra -Werror
OUT ?= ../../../System/bin/hapticd

$(OUT): hapticd.c
	$(CC) $(CFLAGS) -static -s -o $@ $<

.PHONY: clean
clean:
	rm -f $(OUT)
