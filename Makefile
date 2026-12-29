PS5_PAYLOAD_SDK ?= $(HOME)/.local/opt/ps5-payload-sdk

include $(PS5_PAYLOAD_SDK)/toolchain/prospero.mk

CFLAGS := -Wall -Wextra -Werror -O2

FTPSRV_SRC := $(addprefix ftpsrv/src/, cmd.c cmd-pkg.c cmd-prospero.c io.c io-freebsd.c \
	io-recv.c notify.c self.c self-prospero.c sha256.c srv.c)

all: ethftp.elf ifprobe.elf bench.elf

ethftp.elf: main.c ethlink.c ethlink.h $(FTPSRV_SRC) $(wildcard ftpsrv/src/*.h)
	$(CC) -Wall -Werror -O2 -Iftpsrv/src -DVERSION_TAG='"ethftp"' \
		-o $@ main.c ethlink.c $(FTPSRV_SRC)

%.elf: %.c
	$(CC) $(CFLAGS) -o $@ $<

clean:
	rm -f *.elf

.PHONY: all clean
