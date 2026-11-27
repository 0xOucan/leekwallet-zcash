# Host tests for the RP2350 port's flash store and the camera's pure parts,
# under ASan and UBSan.
#   make -C firmware/ports/rp2350/host-test test
CC      ?= gcc
SAN     := -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer
CFLAGS  := -O1 -g -std=c11 -D_DEFAULT_SOURCE -Wall -Wextra -Werror $(SAN) \
           -I../store -I../compat/include -I.
BUILD   := build

STORE   := ../store/kvstore.c ../store/kvstore.h

TESTS := test_kvstore test_nvs_api test_camera_rp

all: $(addprefix $(BUILD)/,$(TESTS))

$(BUILD):
	mkdir -p $(BUILD)

$(BUILD)/test_kvstore: test_kvstore.c fake_flash.c fake_flash.h $(STORE) | $(BUILD)
	$(CC) $(CFLAGS) -o $@ $(filter %.c,$^)

$(BUILD)/test_nvs_api: test_nvs_api.c fake_flash.c fake_flash.h ../store/nvs_compat.c $(STORE) | $(BUILD)
	$(CC) $(CFLAGS) -o $@ $(filter %.c,$^)

CAMERA  := ../drivers/ov5640-regs.c ../drivers/ov5640-regs.h ../../../src/camera-tune.c \
           ../../../src/camera-tune.h

$(BUILD)/test_camera_rp: test_camera_rp.c $(CAMERA) | $(BUILD)
	$(CC) $(CFLAGS) -I../drivers -I../../../src -o $@ $(filter %.c,$^)

test: all
	@fail=0; for t in $(TESTS); do echo "== $$t"; ./$(BUILD)/$$t || fail=1; done; exit $$fail

clean:
	rm -rf $(BUILD)

.PHONY: all test clean
