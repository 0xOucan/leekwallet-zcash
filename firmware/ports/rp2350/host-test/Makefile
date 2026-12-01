# Host tests for the RP2350 port's flash store and the camera's pure parts,
# under ASan and UBSan.
#   make -C firmware/ports/rp2350/host-test test
CC      ?= gcc
SAN     := -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer
CFLAGS  := -O1 -g -std=c11 -D_DEFAULT_SOURCE -Wall -Wextra -Werror $(SAN) \
           -I../store -I../compat/include -I.
BUILD   := build

STORE   := ../store/kvstore.c ../store/kvstore.h

TESTS := test_kvstore test_nvs_api test_camera_rp test_scan_keys test_touch_list
# The same layouts on a narrow portrait panel (240 x 284, touch-panel.h).
TESTS += test_scan_keys_small test_touch_list_small

all: $(addprefix $(BUILD)/,$(TESTS))

$(BUILD):
	mkdir -p $(BUILD)

$(BUILD)/test_kvstore: test_kvstore.c fake_flash.c fake_flash.h $(STORE) | $(BUILD)
	$(CC) $(CFLAGS) -o $@ $(filter %.c,$^)

$(BUILD)/test_nvs_api: test_nvs_api.c fake_flash.c fake_flash.h ../store/nvs_compat.c $(STORE) | $(BUILD)
	$(CC) $(CFLAGS) -o $@ $(filter %.c,$^)

$(BUILD)/test_touch_list: test_touch_list.c ../../../src/touch-list.c ../../../src/touch-list.h | $(BUILD)
	$(CC) $(CFLAGS) -I../../../src -o $@ $(filter %.c,$^)

$(BUILD)/test_touch_list_small: test_touch_list.c ../../../src/touch-list.c ../../../src/touch-list.h | $(BUILD)
	$(CC) $(CFLAGS) $(SMALL_FLAGS) -I../../../src -o $@ $(filter %.c,$^)

$(BUILD)/test_scan_keys_small: test_scan_keys.c ../../../src/scan-keys.c ../../../src/scan-keys.h | $(BUILD)
	$(CC) $(CFLAGS) $(SMALL_FLAGS) -I../../../src -o $@ $(filter %.c,$^)

$(BUILD)/test_scan_keys: test_scan_keys.c ../../../src/scan-keys.c ../../../src/scan-keys.h | $(BUILD)
	$(CC) $(CFLAGS) -I../../../src -o $@ $(filter %.c,$^)

CAMERA  := ../drivers/ov5640-regs.c ../drivers/ov5640-regs.h ../../../src/camera-tune.c \
           ../../../src/camera-tune.h

$(BUILD)/test_camera_rp: test_camera_rp.c $(CAMERA) | $(BUILD)
	$(CC) $(CFLAGS) -I../drivers -I../../../src -o $@ $(filter %.c,$^)


test: all $(BUILD)/look_preview $(BUILD)/look_preview_small
	@fail=0; for t in $(TESTS); do echo "== $$t"; ./$(BUILD)/$$t || fail=1; done; \
	echo "== look_preview"; mkdir -p $(BUILD)/look; ./$(BUILD)/look_preview $(BUILD)/look > /dev/null || fail=1; \
	echo "== look_preview_small"; mkdir -p $(BUILD)/look-small; \
	./$(BUILD)/look_preview_small $(BUILD)/look-small > /dev/null || fail=1; \
	exit $$fail

# The board's look (ports/touch/look): the touch demo's key screens through
# the real backend, as PNGs in OUT (needs python3 with Pillow for the PNGs;
# the PPMs are written either way). It also checks that the key spark never
# reaches a protected screen and leaves nothing behind.
#   make -C firmware/ports/rp2350/host-test preview OUT=/tmp/look
FW      := ../../..
TZ      := $(FW)/components/trezor-crypto
OUT     ?= $(BUILD)/look
LOOK_CFLAGS := -O1 -g -std=c11 -D_DEFAULT_SOURCE -Wall -Wextra -Wno-unused-parameter -Wno-format -Werror $(SAN) \
               -DLEEK_BOARD_RP2350T=1 -DUSE_BIP39_CACHE=0 -DUSE_BIP32_CACHE=0 \
               -I../touchdemo/shim -I../drivers -I../../touch -I../../touch/look -I$(FW)/src -I$(TZ)
LOOK_SRC := look_preview.c fake_st7796.c ../../touch/oled-st7796.c ../../touch/look/look.c ../../touch/look/look-art.c \
            $(FW)/src/oled-core.c $(FW)/src/font5x7.c $(FW)/src/qrcode.c $(FW)/src/panel-color.c \
            $(FW)/src/touch-ui.c $(FW)/src/fonts/spleen16x32.c $(FW)/src/fonts/spleen12x24.c $(FW)/src/fonts/spleen8x16.c $(FW)/src/pin-pad.c \
            $(FW)/src/seed-keys.c $(FW)/src/seed-flow.c $(FW)/src/scan-keys.c $(FW)/src/touch-list.c $(TZ)/sha2.c $(TZ)/memzero.c $(TZ)/bip39_english.c

$(BUILD)/look_preview: $(LOOK_SRC) ../../touch/look/look.h ../../touch/look/look-art.h ../../touch/oled-st7796.h | $(BUILD)
	$(CC) $(LOOK_CFLAGS) -o $@ $(filter %.c,$^)

# The same screens on a narrow portrait panel (touch-panel.h): the AI
# Camera's 240x284.
#   make -C firmware/ports/rp2350/host-test preview-small OUT=/tmp/look-small
SMALL_FLAGS := -DLEEK_PANEL_W=240 -DLEEK_PANEL_H=284

$(BUILD)/look_preview_small: $(LOOK_SRC) ../../touch/look/look.h ../../touch/look/look-art.h ../../touch/oled-st7796.h | $(BUILD)
	$(CC) $(LOOK_CFLAGS) $(SMALL_FLAGS) -o $@ $(filter %.c,$^)

preview-small: $(BUILD)/look_preview_small
	mkdir -p $(OUT)
	./$(BUILD)/look_preview_small $(OUT) || true
	-python3 -I -c 'import sys, pathlib; from PIL import Image; \
	  [Image.open(p).save(p.with_suffix(".png")) for p in sorted(pathlib.Path(sys.argv[1]).glob("*.ppm"))]' $(OUT) \
	  && rm -f $(OUT)/*.ppm

preview: $(BUILD)/look_preview
	mkdir -p $(OUT)
	./$(BUILD)/look_preview $(OUT)
	-python3 -I -c 'import sys, pathlib; from PIL import Image; \
	  [Image.open(p).save(p.with_suffix(".png")) for p in sorted(pathlib.Path(sys.argv[1]).glob("*.ppm"))]' $(OUT) \
	  && rm -f $(OUT)/*.ppm

clean:
	rm -rf $(BUILD)

.PHONY: all test clean preview preview-small
