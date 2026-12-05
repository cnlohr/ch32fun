all : flash

TARGET:=usart2_irq_echo

# USART2 and its interrupt exist on the CH32V005, CH32V006, CH32V007 and CH32M007
TARGET_MCU?=CH32V007
include ../../ch32fun/ch32fun.mk

flash : cv_flash
clean : cv_clean
