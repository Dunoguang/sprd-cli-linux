CC      ?= gcc
CFLAGS  ?= -O2 -Wall -Wextra
CFLAGS  += -Iinclude $(shell pkg-config --cflags libusb-1.0)
LDLIBS  += $(shell pkg-config --libs libusb-1.0)

LIB_SRCS := src/checksum.c src/hdlc.c src/transport.c src/protocol.c src/flash_utils.c src/efi_table.c
LIB_OBJS := $(LIB_SRCS:.c=.o)

all: libsprd.a sprd_cli

libsprd.a: $(LIB_OBJS)
	ar rcs $@ $^

sprd_cli: examples/sprd_cli.c libsprd.a include/sprd.h
	$(CC) $(CFLAGS) -o $@ $< libsprd.a $(LDLIBS)

%.o: %.c include/sprd.h
	$(CC) $(CFLAGS) -c -o $@ $<

test: tests/test_protocol
	python3 tests/cross_validate.py

tests/test_protocol: tests/test_protocol.c libsprd.a include/sprd.h
	$(CC) $(CFLAGS) -o $@ $< libsprd.a $(LDLIBS)

clean:
	rm -f $(LIB_OBJS) libsprd.a sprd_cli tests/test_protocol

.PHONY: all clean test
