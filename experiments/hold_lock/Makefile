KDIR ?= /lib/modules/7.0.0-48-generic/build
obj-m += sbpipe.o
PWD := /home/vboxuser/sbpipe-project/experiments/hold_lock
CC := x86_64-linux-gnu-gcc

all:
	$(MAKE) -C $(KDIR) M=$(PWD) CC=$(CC) modules

clean:
	$(MAKE) -C $(KDIR) M=$(PWD) clean

.PHONY: all clean
