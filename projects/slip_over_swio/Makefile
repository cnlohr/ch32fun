all : flash

TARGET:=slip_over_swio

TARGET_MCU?=CH32V003
include ../../ch32fun/ch32fun.mk


tuninterface : tuninterface.c
	gcc -o $@ $^



flash : cv_flash
clean : cv_clean
	rm -rf tuninterface

