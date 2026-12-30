all : flash

TARGET:=ch570_tuneisler
TARGET_MCU:=CH570

include ../../ch32fun/ch32fun.mk

flash_fresh :
	$(MINICHLINK)/minichlink -P
	make all

flash : cv_flash
clean : cv_clean
