all : flash

TARGET:=slip_over_swio

TARGET_MCU?=CH32V003
include ../../ch32fun/ch32fun.mk


tapgateway : tapgateway.c
	gcc -o $@ $^

test : tapgateway
ifneq ($(shell id -u), 0)
	@echo "You must be root to perform this action."
	exit 1
else
	(mkfifo fifo0 fifo1 2>/dev/null)||(true)
	./tapgateway > fifo0 < fifo1 &
	$(MINICHLINK)/minichlink -T < fifo0 > fifo1
endif


flash : cv_flash
clean : cv_clean
	rm -rf tapgateway

