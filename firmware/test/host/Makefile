# Tests de la lógica pura del firmware, compilados para el PC.
#   make -C firmware/test/host
CC ?= cc
CFLAGS ?= -std=c11 -Wall -Wextra -Werror -O1 -g -fsanitize=address,undefined
SRC_DIR := ../../main

test_devices: test_devices.c $(SRC_DIR)/devices.c $(SRC_DIR)/devices.h
	$(CC) $(CFLAGS) -I$(SRC_DIR) -o $@ test_devices.c $(SRC_DIR)/devices.c

.PHONY: run clean
.DEFAULT_GOAL := run
run: test_devices
	./test_devices

clean:
	rm -f test_devices
