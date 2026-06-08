obj-m += mcc_intercept.o
all:
	$(MAKE) -C /lib/modules/$(KVER)/build M=$(PWD) modules
clean:
	$(MAKE) -C /lib/modules/$(KVER)/build M=$(PWD) clean
