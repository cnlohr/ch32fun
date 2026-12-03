all : flash

TARGET:=slip_over_swio

TARGET_MCU?=CH32V003
include ../../ch32fun/ch32fun.mk


dummyinterface : dummyinterface.c
	gcc -o $@ $^

test : dummyinterface
	(mkfifo fifo0 fifo1)||(true)
	./dummyinterface > fifo0 < fifo1 &
	$(MINICHLINK)/minichlink -T < fifo0 > fifo1
	

#tuninterface : tuninterface.c
#	gcc -o $@ $^



flash : cv_flash
clean : cv_clean
	rm -rf tuninterface

