# Tests de la lógica pura del firmware, compilados para el PC.
#   make -C firmware/test/host
#
# test_central_proto usa el cJSON del registro de componentes: si falta, ejecutar antes
#   idf.py reconfigure   (en firmware/, descarga managed_components/)
CC ?= cc
CFLAGS ?= -std=c11 -Wall -Wextra -Werror -O1 -g -fsanitize=address,undefined
SRC_DIR := ../../main
CJSON_DIR := ../../managed_components/espressif__cjson/cJSON

TESTS := test_devices test_central_proto

.PHONY: run clean
.DEFAULT_GOAL := run

test_devices: test_devices.c $(SRC_DIR)/devices.c $(SRC_DIR)/devices.h
	$(CC) $(CFLAGS) -I$(SRC_DIR) -o $@ test_devices.c $(SRC_DIR)/devices.c

$(CJSON_DIR)/cJSON.c:
	@echo "Falta cJSON: ejecuta 'idf.py reconfigure' en firmware/ para descargar los componentes." && false

# cJSON es código de terceros: se compila sin -Werror.
cJSON.o: $(CJSON_DIR)/cJSON.c
	$(CC) -std=c11 -O1 -g -fsanitize=address,undefined -c -o $@ $<

test_central_proto: test_central_proto.c $(SRC_DIR)/central_proto.c $(SRC_DIR)/central_proto.h cJSON.o
	$(CC) $(CFLAGS) -I$(SRC_DIR) -I$(CJSON_DIR) -o $@ test_central_proto.c $(SRC_DIR)/central_proto.c cJSON.o

run: $(TESTS)
	@for t in $(TESTS); do ./$$t || exit 1; done

clean:
	rm -f $(TESTS) cJSON.o
