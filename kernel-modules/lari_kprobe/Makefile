obj-m := lari_kprobe.o
KVER := 6.6.142-0-lts
all:
	make -C /lib/modules/$(KVER)/build M=$(PWD) modules
clean:
	make -C /lib/modules/$(KVER)/build M=$(PWD) clean
