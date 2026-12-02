ifneq ($(KERNELRELEASE),)
obj-m := syle_host.o
syle_host-y := main.o session.o
else
KDIR ?= /lib/modules/$(shell uname -r)/build
.PHONY: all clean
all:
	$(MAKE) -C $(KDIR) M=$(CURDIR) modules
	$(CC) -Wall -Wextra -Werror -O2 ctl.c -o syle-hostctl
clean:
	$(MAKE) -C $(KDIR) M=$(CURDIR) clean
	$(RM) syle-hostctl
endif
