# Host-native test harness for LeekWallet.
# Compiles firmware logic for the build machine so defects can be reproduced
# without an ESP32 attached. See README.md in this directory.

CC      ?= gcc
CRYPTO  := ../components/trezor-crypto
CFLAGS  := -O1 -g -Wall -Wextra -Wno-unused-parameter \
           -I$(CRYPTO) -I../src -I../components/leek-wallet/include -I. -Ishim -I../components/zsign-rust/include \
           -DUSE_BIP39_CACHE=0 -DUSE_BIP32_CACHE=0
BUILD   := build

CRYPTO_SRC := $(CRYPTO)/bip39.c $(CRYPTO)/bip39_english.c $(CRYPTO)/sha2.c \
              $(CRYPTO)/pbkdf2.c $(CRYPTO)/hmac.c $(CRYPTO)/memzero.c $(CRYPTO)/rand.c

# The real vault, and the crypto it drags in. Two suites link it: the PIN
# change (for its write ordering) and the PIN gate itself, which since the
# second verifier was removed has nothing to verify against but this.
VAULT_SRC := ../components/leek-wallet/leek-wallet.c \
             ../components/leek-wallet/vault-kdf.c \
             ../components/leek-wallet/vault-crypt.c
VAULT_CRYPTO :=                 $(CRYPTO)/bip39.c $(CRYPTO)/bip39_english.c \
                $(CRYPTO)/bip32.c $(CRYPTO)/ecdsa.c $(CRYPTO)/bignum.c \
                $(CRYPTO)/secp256k1.c $(CRYPTO)/nist256p1.c \
                $(CRYPTO)/curves.c $(CRYPTO)/ripemd160.c \
                $(CRYPTO)/base58.c $(CRYPTO)/blake256.c $(CRYPTO)/blake2b.c \
                $(CRYPTO)/hasher.c $(CRYPTO)/address.c $(CRYPTO)/segwit_addr.c \
                $(CRYPTO)/base32.c \
                $(CRYPTO)/groestl.c $(CRYPTO)/sha2.c $(CRYPTO)/sha3.c \
                $(CRYPTO)/hmac.c $(CRYPTO)/pbkdf2.c $(CRYPTO)/rfc6979.c $(CRYPTO)/hmac_drbg.c \
                $(CRYPTO)/memzero.c $(CRYPTO)/rand.c \
                $(CRYPTO)/ed25519-donna/ed25519.c \
                $(CRYPTO)/ed25519-donna/curve25519-donna-32bit.c \
                $(CRYPTO)/ed25519-donna/curve25519-donna-helpers.c \
                $(CRYPTO)/ed25519-donna/curve25519-donna-scalarmult-base.c \
                $(CRYPTO)/ed25519-donna/ed25519-donna-32bit-tables.c \
                $(CRYPTO)/ed25519-donna/ed25519-donna-impl-base.c \
                $(CRYPTO)/ed25519-donna/modm-donna-32bit.c \
                $(CRYPTO)/ed25519-donna/ed25519-sha3.c $(CRYPTO)/ed25519-donna/ed25519-keccak.c \
                $(CRYPTO)/aes/aescrypt.c $(CRYPTO)/aes/aeskey.c \
                $(CRYPTO)/aes/aestab.c $(CRYPTO)/aes/aes_modes.c \
                $(CRYPTO)/aes/aesgcm.c $(CRYPTO)/aes/gf128mul.c

TESTS := test_mnemonic_entry test_pin test_passphrase test_entropy test_vault_kdf test_cbor test_session test_text_entry test_vault_crypt test_device_wipe test_ui test_button test_pin_change test_protocol test_ble_chunk test_xfp test_slip39 test_temp_seed test_ur test_ur_fountain test_ur_decoder test_qrcode test_ur_encoder test_ur_fixtures test_qr_out test_oled_qr test_viewfinder test_scan_timing test_scan_autoexp test_camera_tune test_zcash_keys test_zcash_pczt test_zcash_account

all: $(addprefix $(BUILD)/,$(TESTS))

$(BUILD)/test_qrcode: test_qrcode.c host_stubs.c ../src/qrcode.c | $(BUILD)
	$(CC) $(CFLAGS) -o $@ $^

$(BUILD)/test_ur_decoder: test_ur_decoder.c host_stubs.c ../src/ur-decoder.c ../src/ur.c ../src/ur-fountain.c ../src/cbor.c $(CRYPTO)/sha2.c $(CRYPTO)/memzero.c | $(BUILD)
	$(CC) $(CFLAGS) -o $@ $^

# The sending half, checked against bc-ur's own parts and then read back by
# ur-decoder.c with frames dropped.
UR_ENCODER_SRC := test_ur_encoder.c host_stubs.c ../src/ur-encoder.c ../src/ur-decoder.c ../src/ur.c ../src/ur-fountain.c ../src/cbor.c $(CRYPTO)/sha2.c $(CRYPTO)/memzero.c

$(BUILD)/test_ur_encoder: $(UR_ENCODER_SRC) | $(BUILD)
	$(CC) $(CFLAGS) -o $@ $^

$(BUILD)/test_ur_encoder_asan: $(UR_ENCODER_SRC) | $(BUILD)
	$(CC) $(CFLAGS) -fsanitize=address,undefined -fno-sanitize-recover=all \
	      -fno-omit-frame-pointer -o $@ $^

# The air-gap fixtures the host's UR crate (host/leek-ur) wrote, in vectors/ur:
# the board's encoder must print them and its decoder must read them.
$(BUILD)/test_ur_fixtures: test_ur_fixtures.c host_stubs.c ../src/ur-encoder.c ../src/ur-decoder.c ../src/ur.c ../src/ur-fountain.c ../src/cbor.c $(CRYPTO)/sha2.c $(CRYPTO)/memzero.c | $(BUILD)
	$(CC) $(CFLAGS) -o $@ $^

# The return path's schedule, against the real QR encoder: every frame of every
# mode has to fit the version it will be drawn at.
QR_OUT_SRC := test_qr_out.c host_stubs.c ../src/qr-out.c ../src/ur-encoder.c ../src/ur-decoder.c ../src/ur.c ../src/ur-fountain.c ../src/cbor.c ../src/qrcode.c $(CRYPTO)/sha2.c $(CRYPTO)/memzero.c

$(BUILD)/test_qr_out: $(QR_OUT_SRC) | $(BUILD)
	$(CC) $(CFLAGS) -o $@ $^

$(BUILD)/test_qr_out_asan: $(QR_OUT_SRC) | $(BUILD)
	$(CC) $(CFLAGS) -fsanitize=address,undefined -fno-sanitize-recover=all \
	      -fno-omit-frame-pointer -o $@ $^

# The renderer itself, into oled-core.c's framebuffer. Pins the address QR to
# the pixels it drew before the version choice existed.
$(BUILD)/test_oled_qr: test_oled_qr.c host_stubs.c ../src/oled-core.c ../src/font5x7.c ../src/qrcode.c ../src/ur.c | $(BUILD)
	$(CC) $(CFLAGS) -o $@ $^

$(BUILD)/test_ur_fountain: test_ur_fountain.c host_stubs.c ../src/ur-fountain.c $(CRYPTO)/sha2.c $(CRYPTO)/memzero.c | $(BUILD)
	$(CC) $(CFLAGS) -o $@ $^

$(BUILD)/test_ur: test_ur.c host_stubs.c ../src/ur.c | $(BUILD)
	$(CC) $(CFLAGS) -o $@ $^

$(BUILD)/test_mnemonic_entry: test_mnemonic_entry.c host_stubs.c ../src/mnemonic-entry.c $(CRYPTO_SRC) | $(BUILD)
	$(CC) $(CFLAGS) -o $@ $^

$(BUILD)/test_session: test_session.c host_stubs.c ../src/session.c \
                       $(CRYPTO)/ed25519-donna/curve25519-donna-scalarmult-base.c \
                       $(CRYPTO)/ed25519-donna/curve25519-donna-32bit.c \
                       $(CRYPTO)/ed25519-donna/curve25519-donna-helpers.c \
                       $(CRYPTO)/ed25519-donna/ed25519-donna-32bit-tables.c \
                       $(CRYPTO)/chacha20poly1305/chacha20poly1305.c \
                       $(CRYPTO)/chacha20poly1305/chacha_merged.c \
                       $(CRYPTO)/chacha20poly1305/poly1305-donna.c \
                       $(CRYPTO)/chacha20poly1305/rfc7539.c \
                       $(CRYPTO)/hmac.c $(CRYPTO)/sha2.c $(CRYPTO)/memzero.c \
                       $(CRYPTO)/rand.c esp_stubs.c | $(BUILD)
	$(CC) $(CFLAGS) -I$(CRYPTO)/ed25519-donna -o $@ $^

$(BUILD)/test_text_entry: test_text_entry.c ../src/text-entry.c $(CRYPTO)/memzero.c | $(BUILD)
	$(CC) $(CFLAGS) -o $@ $^

# AES_VAR selects the variable-key-length entry point that gcm_init_and_key
# calls; without it aes_encrypt_key is compiled out and the link fails.
$(BUILD)/test_vault_crypt: CFLAGS += -DAES_VAR
$(BUILD)/test_vault_crypt: test_vault_crypt.c host_stubs.c ../components/leek-wallet/vault-crypt.c \
                           $(CRYPTO)/aes/aesgcm.c $(CRYPTO)/aes/aescrypt.c \
                           $(CRYPTO)/aes/aeskey.c $(CRYPTO)/aes/aestab.c \
                           $(CRYPTO)/aes/gf128mul.c $(CRYPTO)/memzero.c \
                           $(CRYPTO)/rand.c | $(BUILD)
	$(CC) $(CFLAGS) -o $@ $^

# BIP32/BIP39 only - the wallet wrapper needs an unlocked vault, and that
# plumbing is covered in test_pin_change.
# Zcash keys: trezor-crypto (seed, BIP44/133) and the host build of zsign-rust
# (Orchard ZIP 32) against librustzcash vectors.
ZSIGN := ../components/zsign-rust
$(ZSIGN)/target/release/libzsign_rust.a: FORCE
	cd $(ZSIGN) && cargo +stable build --release -q

$(BUILD)/test_zcash_keys: test_zcash_keys.c ../../vectors/keys_vectors.h host_stubs.c $(ZSIGN)/platform/zsign_platform_host.c \
                          $(ZSIGN)/target/release/libzsign_rust.a \
                   $(CRYPTO)/bip32.c $(CRYPTO)/bip39.c $(CRYPTO)/bip39_english.c \
                   $(CRYPTO)/ecdsa.c $(CRYPTO)/bignum.c $(CRYPTO)/secp256k1.c \
                   $(CRYPTO)/nist256p1.c $(CRYPTO)/curves.c $(CRYPTO)/ripemd160.c \
                   $(CRYPTO)/base58.c $(CRYPTO)/blake256.c $(CRYPTO)/blake2b.c \
                   $(CRYPTO)/hasher.c $(CRYPTO)/address.c $(CRYPTO)/segwit_addr.c \
                   $(CRYPTO)/base32.c $(CRYPTO)/groestl.c \
                   $(CRYPTO)/sha2.c $(CRYPTO)/sha3.c $(CRYPTO)/hmac.c \
                   $(CRYPTO)/pbkdf2.c $(CRYPTO)/rfc6979.c $(CRYPTO)/hmac_drbg.c \
                   $(CRYPTO)/memzero.c $(CRYPTO)/rand.c \
                   $(CRYPTO)/ed25519-donna/ed25519.c \
                   $(CRYPTO)/ed25519-donna/curve25519-donna-32bit.c \
                   $(CRYPTO)/ed25519-donna/curve25519-donna-helpers.c \
                   $(CRYPTO)/ed25519-donna/curve25519-donna-scalarmult-base.c \
                   $(CRYPTO)/ed25519-donna/ed25519-donna-32bit-tables.c \
                   $(CRYPTO)/ed25519-donna/ed25519-donna-impl-base.c \
                   $(CRYPTO)/ed25519-donna/modm-donna-32bit.c \
                   $(CRYPTO)/ed25519-donna/ed25519-sha3.c \
                   $(CRYPTO)/ed25519-donna/ed25519-keccak.c | $(BUILD)
	$(CC) $(CFLAGS) -I$(CRYPTO)/ed25519-donna -I$(ZSIGN)/include -o $@ $(filter %.c,$^) \
	    $(ZSIGN)/target/release/libzsign_rust.a -lpthread -ldl -lm

$(BUILD)/test_zcash_pczt: test_zcash_pczt.c ../../vectors/pczt_vectors.h host_stubs.c \
                          $(ZSIGN)/platform/zsign_platform_host.c \
                          $(ZSIGN)/target/release/libzsign_rust.a \
                          $(CRYPTO)/bip39.c $(CRYPTO)/bip39_english.c $(CRYPTO)/sha2.c \
                          $(CRYPTO)/pbkdf2.c $(CRYPTO)/hmac.c $(CRYPTO)/memzero.c $(CRYPTO)/rand.c | $(BUILD)
	$(CC) $(CFLAGS) -I$(ZSIGN)/include -o $@ $(filter %.c,$^) \
	    $(ZSIGN)/target/release/libzsign_rust.a -lpthread -ldl -lm

# The Zcash account through the real vault (wallet_with_seed), trezor-crypto
# for the transparent half and zsign-rust for the Orchard half.
$(BUILD)/test_zcash_account: CFLAGS += -DAES_VAR
$(BUILD)/test_zcash_account: test_zcash_account.c ../src/zcash-account.c ../src/zcash-worker.c ../../vectors/keys_vectors.h \
                             esp_stubs.c host_stubs.c $(ZSIGN)/platform/zsign_platform_host.c \
                             $(ZSIGN)/target/release/libzsign_rust.a $(BUILD)/libzsign_c.a \
                             $(VAULT_SRC) $(VAULT_CRYPTO) | $(BUILD)
	$(CC) $(CFLAGS) -I$(CRYPTO)/ed25519-donna -I$(ZSIGN)/include -I$(ZSIGNC)/include -I$(ZSIGNC) \
	    -DLEEK_HOST_TEST -o $@ \
	    $(filter %.c,$^) $(BUILD)/libzsign_c.a $(ZSIGN)/target/release/libzsign_rust.a -lpthread -ldl -lm

# Check address (zcash-addrcheck.h): scanned addresses against the real
# derivation through the real vault, librustzcash's diversified addresses.
TESTS += test_zcash_addrcheck
all: $(BUILD)/test_zcash_addrcheck
$(BUILD)/test_zcash_addrcheck: CFLAGS += -DAES_VAR
$(BUILD)/test_zcash_addrcheck: test_zcash_addrcheck.c ../src/zcash-addrcheck.c ../src/zcash-addrcheck.h \
                               ../src/zcash-account.c ../src/zcash-worker.c ../../vectors/keys_vectors.h \
                               esp_stubs.c host_stubs.c $(ZSIGN)/platform/zsign_platform_host.c \
                               $(ZSIGN)/target/release/libzsign_rust.a $(BUILD)/libzsign_c.a \
                               $(VAULT_SRC) $(VAULT_CRYPTO) | $(BUILD)
	$(CC) $(CFLAGS) -I$(CRYPTO)/ed25519-donna -I$(ZSIGN)/include -I$(ZSIGNC)/include -I$(ZSIGNC) \
	    -DLEEK_HOST_TEST -o $@ \
	    $(filter %.c,$^) $(BUILD)/libzsign_c.a $(ZSIGN)/target/release/libzsign_rust.a -lpthread -ldl -lm

# SD card storage mode (roadmap 1.4): the three storage modes agree, through
# the real vault and the real derivation, with a directory as the card.
$(BUILD)/test_sd_seed: CFLAGS += -DAES_VAR
$(BUILD)/test_sd_seed: test_sd_seed.c ../src/sd-seed.c ../src/sdcard.c ../src/zkv.c \
                       ../src/zcash-account.c ../src/zcash-worker.c ../../vectors/keys_vectors.h \
                       esp_stubs.c host_stubs.c $(ZSIGN)/platform/zsign_platform_host.c \
                       $(ZSIGN)/target/release/libzsign_rust.a $(BUILD)/libzsign_c.a \
                       $(VAULT_SRC) $(VAULT_CRYPTO) | $(BUILD)
	$(CC) $(CFLAGS) -I$(CRYPTO)/ed25519-donna -I$(ZSIGN)/include -I$(ZSIGNC)/include -DLEEK_HOST_TEST -o $@ \
	    $(filter %.c,$^) $(BUILD)/libzsign_c.a $(ZSIGN)/target/release/libzsign_rust.a -lpthread -ldl -lm

# Per-account metadata through the real vault and the fake NVS's power cuts.
$(BUILD)/test_zcash_meta: CFLAGS += -DAES_VAR
$(BUILD)/test_zcash_meta: test_zcash_meta.c ../src/zcash-meta.c ../src/zcash-fp.c \
                          ../../vectors/keys_vectors.h esp_stubs.c host_stubs.c \
                          $(VAULT_SRC) $(VAULT_CRYPTO) | $(BUILD)
	$(CC) $(CFLAGS) -I$(CRYPTO)/ed25519-donna -DLEEK_HOST_TEST -o $@ $(filter %.c,$^)

# The S3CAM screen kit: the EC11 decoder, and the 128x128 SH1107 image with
# every QR redrawn full-panel and scanned back.
$(BUILD)/test_encoder: test_encoder.c ../src/encoder.c ../src/encoder.h | $(BUILD)
	$(CC) $(CFLAGS) -fsanitize=address,undefined -o $@ $(filter %.c,$^)

# The footer hints, once per input kit: four buttons (the default board here)
# and the knob + Cancel of the S3CAM.
$(BUILD)/test_hints: test_hints.c ../src/hints.h ../src/board.h | $(BUILD)
	$(CC) $(CFLAGS) -o $@ $(filter %.c,$^)

$(BUILD)/test_hints_knob: test_hints.c ../src/hints.h ../src/board.h | $(BUILD)
	$(CC) $(CFLAGS) -DLEEK_BOARD_S3CAM -o $@ $(filter %.c,$^)

$(BUILD)/test_panel128: test_panel128.c ../src/panel128.c ../src/oled-core.c ../src/font5x7.c ../src/qrcode.c \
                        host_stubs.c ../../vectors/keys_vectors.h | $(BUILD)
	$(CC) $(CFLAGS) -fsanitize=address,undefined -o $@ $(filter %.c,$^)

# The colour panel (240x240 ST7789): crisp glyphs, roles, native-scale QR.
$(BUILD)/test_panel_color: CFLAGS += -DLEEK_BOARD_S3CAM -DLEEK_DISPLAY=LEEK_DISPLAY_ST7789
# With the real QR return path, so every colour mode's frames are drawn and
# scanned back at the module size the mode is named for.
$(BUILD)/test_panel_color: test_panel_color.c ../src/panel-color.c ../src/oled-core.c ../src/font5x7.c \
                           ../src/qrcode.c host_stubs.c ../../vectors/keys_vectors.h \
                           ../src/qr-out.c ../src/ur-encoder.c ../src/ur.c ../src/ur-fountain.c \
                           ../src/cbor.c $(CRYPTO)/sha2.c $(CRYPTO)/memzero.c | $(BUILD)
	$(CC) $(CFLAGS) -fsanitize=address,undefined -o $@ $(filter %.c,$^)

# The boot splash: timing, both renderings, the version line. With --pgm DIR
# it also writes every frame as an image (make splash-frames).
$(BUILD)/test_splash: test_splash.c ../src/splash.c ../src/splash.h ../src/splash-frames.h \
                      ../src/version.h ../src/font5x7.c host_stubs.c | $(BUILD)
	$(CC) $(CFLAGS) -fsanitize=address,undefined -o $@ $(filter %.c,$^)

# The same, for the colour kit: the splash's colour layer too.
$(BUILD)/test_splash_color: CFLAGS += -DLEEK_BOARD_S3CAM -DLEEK_DISPLAY=LEEK_DISPLAY_ST7789
$(BUILD)/test_splash_color: test_splash.c ../src/splash.c ../src/splash.h ../src/splash-frames.h \
                            ../src/version.h ../src/font5x7.c host_stubs.c | $(BUILD)
	$(CC) $(CFLAGS) -fsanitize=address,undefined -o $@ $(filter %.c,$^)

splash-frames: $(BUILD)/test_splash
	mkdir -p $(BUILD)/splash && ./$(BUILD)/test_splash --pgm $(BUILD)/splash

# SD airgap signing: a PCZT on a directory "card", both real backends.
$(BUILD)/test_sd_sign: CFLAGS += -DAES_VAR
$(BUILD)/test_sd_sign: test_sd_sign.c ../src/sd-sign.c ../src/zsig-encode.c ../src/sdcard.c ../src/zcash-sign.c \
                       ../src/zcash-worker.c ../../vectors/pczt_vectors.h esp_stubs.c host_stubs.c \
                       $(ZSIGN)/platform/zsign_platform_host.c $(VAULT_SRC) $(VAULT_CRYPTO) \
                       $(ZSIGN)/target/release/libzsign_rust.a $(BUILD)/libzsign_c.a | $(BUILD)
	$(CC) $(CFLAGS) -I$(CRYPTO)/ed25519-donna -I$(ZSIGN)/include -I$(ZSIGNC)/include -DLEEK_HOST_TEST \
	    -o $@ $(sort $(filter %.c,$^)) $(BUILD)/libzsign_c.a $(ZSIGN)/target/release/libzsign_rust.a \
	    -lpthread -ldl -lm

.PHONY: FORCE
FORCE:

# Zcash C signer (zsign-c, Phase 4). Built as one archive with its own flags:
# no trezor-crypto include path, and every vendored libzcash-ironwood-c symbol
# renamed zcv_* (vendor/zc_vendor_prefix.h), so it links next to trezor-crypto
# and zsign-rust without sharing a line of code with either. The one
# exception, zc_secp.c (transparent inputs), is built further down.
ZSIGNC := ../components/zsign-c
ZCV    := $(ZSIGNC)/vendor/libzcash-ironwood-c
ZC_CFLAGS := -O2 -g -std=c11 -D_DEFAULT_SOURCE -Wall -Wextra -Wno-unused-parameter \
             -include $(ZSIGNC)/vendor/zc_vendor_prefix.h \
             -I$(ZSIGNC)/include -I$(ZSIGNC) -I$(ZCV)/include -I$(ZCV)/src -Wa,-I$(ZCV)/src
ZC_SRC := $(ZSIGNC)/pczt_reader.c $(ZSIGNC)/zsign_c.c $(ZSIGNC)/zc_crypto.c $(ZSIGNC)/zc_pallas.c \
          $(ZSIGNC)/zc_encoding.c $(ZSIGNC)/zc_sinsemilla.S $(ZSIGNC)/platform/zc_platform_host.c \
          $(ZSIGNC)/zc_xcheck.c \
          $(addprefix $(ZCV)/src/,orchard.c pallas.c redpallas.c zip244.c bignum.c blake2b.c \
            memzero.c segwit_addr.c chacha20poly1305.c sha2.c aes/aes_ct.c)
# Transparent inputs (roadmap 10.1): zc_secp.c is the one unit that calls
# trezor-crypto (BIP 32, ECDSA), so it is built WITHOUT the prefix header and
# with the firmware's flags. The trezor-crypto objects it needs go into the
# archive too, so every binary that links the C signer links as before; a
# binary that also compiles some of those sources defines the same symbols
# first, and the archive's copies are then never pulled.
TZ_SECP_SRC := $(addprefix $(CRYPTO)/,bip32.c ecdsa.c bignum.c secp256k1.c nist256p1.c curves.c \
                 ripemd160.c base58.c blake256.c blake2b.c hasher.c address.c segwit_addr.c \
                 base32.c groestl.c sha2.c sha3.c hmac.c pbkdf2.c rfc6979.c hmac_drbg.c \
                 memzero.c rand.c bip39.c bip39_english.c \
                 ed25519-donna/ed25519.c ed25519-donna/curve25519-donna-32bit.c \
                 ed25519-donna/curve25519-donna-helpers.c \
                 ed25519-donna/curve25519-donna-scalarmult-base.c \
                 ed25519-donna/ed25519-donna-32bit-tables.c \
                 ed25519-donna/ed25519-donna-impl-base.c ed25519-donna/modm-donna-32bit.c \
                 ed25519-donna/ed25519-sha3.c ed25519-donna/ed25519-keccak.c)
$(BUILD)/libzsign_c.a: $(ZC_SRC) $(ZSIGNC)/zc_secp.c $(wildcard $(ZSIGNC)/*.h $(ZSIGNC)/include/*.h) | $(BUILD)
	rm -rf $(BUILD)/zsign-c && mkdir -p $(BUILD)/zsign-c/tz
	for f in $(ZC_SRC); do $(CC) $(ZC_CFLAGS) -c $$f -o $(BUILD)/zsign-c/$$(basename $$f).o || exit 1; done
	$(CC) $(CFLAGS) -c $(ZSIGNC)/zc_secp.c -o $(BUILD)/zsign-c/zc_secp.c.o
	for f in $(TZ_SECP_SRC); do $(CC) $(CFLAGS) -I$(CRYPTO)/ed25519-donna -c $$f -o $(BUILD)/zsign-c/tz/tz_$$(basename $$f).o || exit 1; done
	ar rcs $@ $(BUILD)/zsign-c/*.o $(BUILD)/zsign-c/tz/*.o

ZC_TEST_DEPS := host_stubs.c $(CRYPTO)/bip39.c $(CRYPTO)/bip39_english.c $(CRYPTO)/sha2.c \
                $(CRYPTO)/pbkdf2.c $(CRYPTO)/hmac.c $(CRYPTO)/memzero.c $(CRYPTO)/rand.c

$(BUILD)/test_zcash_pczt_c: test_zcash_pczt_c.c ../../vectors/pczt_vectors.h ../../vectors/keys_vectors.h \
                            $(ZC_TEST_DEPS) $(BUILD)/libzsign_c.a | $(BUILD)
	$(CC) $(CFLAGS) -I$(ZSIGNC)/include -o $@ $(filter %.c,$^) $(BUILD)/libzsign_c.a

# App Storage Keys: the draft's vectors and App identifier rules (zsign-c).
TESTS += test_storage_key
all: $(BUILD)/test_storage_key
$(BUILD)/test_storage_key: test_storage_key.c $(ZC_TEST_DEPS) $(BUILD)/libzsign_c.a | $(BUILD)
	$(CC) $(CFLAGS) -I$(ZSIGNC)/include -o $@ $(filter %.c,$^) $(BUILD)/libzsign_c.a

# Both backends on every vector and on deterministic single-byte mutations.
$(BUILD)/test_zsign_diff: test_zsign_diff.c ../../vectors/pczt_vectors.h $(ZC_TEST_DEPS) \
                          $(ZSIGN)/platform/zsign_platform_host.c \
                          $(ZSIGN)/target/release/libzsign_rust.a $(BUILD)/libzsign_c.a | $(BUILD)
	$(CC) $(CFLAGS) -I$(ZSIGN)/include -I$(ZSIGNC)/include -I$(ZSIGNC) -o $@ $(filter %.c,$^) \
	    $(BUILD)/libzsign_c.a $(ZSIGN)/target/release/libzsign_rust.a -lpthread -ldl -lm

# PCZT intake and signing through the real vault, both backends and BOTH.
$(BUILD)/test_zcash_sign: CFLAGS += -DAES_VAR
$(BUILD)/test_zcash_sign: test_zcash_sign.c ../src/zcash-sign.c ../src/zcash-sign.h ../src/zcash-worker.c \
                          ../src/zcash-review.c ../src/zcash-review.h \
                          ../../vectors/pczt_vectors.h esp_stubs.c host_stubs.c \
                          $(ZSIGN)/platform/zsign_platform_host.c $(VAULT_SRC) $(VAULT_CRYPTO) \
                          $(ZSIGN)/target/release/libzsign_rust.a $(BUILD)/libzsign_c.a | $(BUILD)
	$(CC) $(CFLAGS) -I$(CRYPTO)/ed25519-donna -I$(ZSIGN)/include -I$(ZSIGNC)/include -DLEEK_HOST_TEST \
	    -o $@ $(sort $(filter %.c,$^)) $(BUILD)/libzsign_c.a $(ZSIGN)/target/release/libzsign_rust.a \
	    -lpthread -ldl -lm

# The review pages, exactly as the panel shows them.
$(BUILD)/test_zcash_review: test_zcash_review.c ../src/zcash-review.c ../src/zcash-review.h | $(BUILD)
	$(CC) $(CFLAGS) -fsanitize=address,undefined -fno-omit-frame-pointer -o $@ $(filter %.c,$^)

# The receive pages and the seed fingerprint. The QR pages are drawn into the
# real framebuffer and scanned back with zbarimg where it is installed.
$(BUILD)/test_zcash_receive: test_zcash_receive.c ../src/zcash-receive.c ../src/zcash-receive.h ../src/zcash-fp.c \
                             host_stubs.c ../src/oled-core.c ../src/font5x7.c ../src/qrcode.c ../../vectors/keys_vectors.h \
                             $(CRYPTO)/blake2b.c $(CRYPTO)/bip39.c $(CRYPTO)/bip39_english.c $(CRYPTO)/sha2.c \
                             $(CRYPTO)/pbkdf2.c $(CRYPTO)/hmac.c $(CRYPTO)/memzero.c $(CRYPTO)/rand.c | $(BUILD)
	$(CC) $(CFLAGS) -fsanitize=address,undefined -fno-omit-frame-pointer -o $@ $(filter %.c,$^)

# The .zkv SD seed file: round trips, tamper, limits, and the golden file
# zecz must reproduce byte for byte.
$(BUILD)/test_zkv: CFLAGS += -DAES_VAR -DLEEK_HOST_TEST
$(BUILD)/test_zkv: test_zkv.c ../src/zkv.c ../src/zkv.h host_stubs.c ../../vectors/keys_vectors.h \
                   $(CRYPTO)/aes/aesgcm.c $(CRYPTO)/aes/aescrypt.c $(CRYPTO)/aes/aeskey.c \
                   $(CRYPTO)/aes/aestab.c $(CRYPTO)/aes/gf128mul.c \
                   $(CRYPTO)/bip39.c $(CRYPTO)/bip39_english.c $(CRYPTO)/sha2.c \
                   $(CRYPTO)/pbkdf2.c $(CRYPTO)/hmac.c $(CRYPTO)/memzero.c $(CRYPTO)/rand.c | $(BUILD)
	$(CC) $(CFLAGS) -fsanitize=address,undefined -fno-omit-frame-pointer -o $@ $(filter %.c,$^)

TESTS += test_zcash_pczt_c test_zsign_diff test_zcash_sign test_zcash_review test_zcash_receive test_zkv test_sd_seed test_zcash_meta test_encoder test_panel128 test_panel_color test_splash test_splash_color test_sd_sign test_hints test_hints_knob
all: $(BUILD)/test_zcash_pczt_c $(BUILD)/test_zsign_diff $(BUILD)/test_zcash_sign $(BUILD)/test_zcash_review $(BUILD)/test_zcash_receive $(BUILD)/test_zkv $(BUILD)/test_sd_seed $(BUILD)/test_zcash_meta $(BUILD)/test_encoder $(BUILD)/test_panel128 $(BUILD)/test_panel_color $(BUILD)/test_splash $(BUILD)/test_splash_color $(BUILD)/test_sd_sign $(BUILD)/test_hints $(BUILD)/test_hints_knob

$(BUILD)/test_xfp: test_xfp.c host_stubs.c \
                   $(CRYPTO)/bip32.c $(CRYPTO)/bip39.c $(CRYPTO)/bip39_english.c \
                   $(CRYPTO)/ecdsa.c $(CRYPTO)/bignum.c $(CRYPTO)/secp256k1.c \
                   $(CRYPTO)/nist256p1.c $(CRYPTO)/curves.c $(CRYPTO)/ripemd160.c \
                   $(CRYPTO)/base58.c $(CRYPTO)/blake256.c $(CRYPTO)/blake2b.c \
                   $(CRYPTO)/hasher.c $(CRYPTO)/address.c $(CRYPTO)/segwit_addr.c \
                   $(CRYPTO)/base32.c $(CRYPTO)/groestl.c \
                   $(CRYPTO)/sha2.c $(CRYPTO)/sha3.c $(CRYPTO)/hmac.c \
                   $(CRYPTO)/pbkdf2.c $(CRYPTO)/rfc6979.c $(CRYPTO)/hmac_drbg.c \
                   $(CRYPTO)/memzero.c $(CRYPTO)/rand.c \
                   $(CRYPTO)/ed25519-donna/ed25519.c \
                   $(CRYPTO)/ed25519-donna/curve25519-donna-32bit.c \
                   $(CRYPTO)/ed25519-donna/curve25519-donna-helpers.c \
                   $(CRYPTO)/ed25519-donna/curve25519-donna-scalarmult-base.c \
                   $(CRYPTO)/ed25519-donna/ed25519-donna-32bit-tables.c \
                   $(CRYPTO)/ed25519-donna/ed25519-donna-impl-base.c \
                   $(CRYPTO)/ed25519-donna/modm-donna-32bit.c \
                   $(CRYPTO)/ed25519-donna/ed25519-sha3.c \
                   $(CRYPTO)/ed25519-donna/ed25519-keccak.c | $(BUILD)
	$(CC) $(CFLAGS) -I$(CRYPTO)/ed25519-donna -o $@ $^

# The chunking layer alone, with no transport under it. Pure C by design: this
# is the code an unpaired stranger reaches first, so it has to run on the host
# and under a sanitiser.
$(BUILD)/test_ble_chunk: test_ble_chunk.c ../src/ble-chunk.c | $(BUILD)
	$(CC) $(CFLAGS) -o $@ $^

# The OPTIGA Trust M bring-up (components/leek-se-optiga): frames, APDUs,
# parsers and the link layer against a simulated chip. Pure C below leek-se.c,
# so it runs here and under the sanitisers. See the file comment for what a
# simulated chip can and cannot prove.
SE_OPTIGA := ../components/leek-se-optiga
SE_OPTIGA_SRC := test_se_optiga.c $(SE_OPTIGA)/optiga-proto.c $(SE_OPTIGA)/optiga-link.c $(SE_OPTIGA)/optiga-cmd.c

# optiga-container.c is in the default build too, where it must compile to
# nothing (the suite also #errors if any write-path name is visible).
$(BUILD)/test_se_optiga: $(SE_OPTIGA_SRC) $(SE_OPTIGA)/optiga-container.c | $(BUILD)
	$(CC) $(CFLAGS) -I$(SE_OPTIGA)/include -fsanitize=address,undefined -fno-sanitize-recover=all \
	      -fno-omit-frame-pointer -o $@ $^ -lm

TESTS += test_se_optiga
all: $(BUILD)/test_se_optiga

# The same suite with the development-only Level 1 SE container compiled in
# (LEEK_SE_CONTAINER_WRITES=1): every check above, then the container's, with
# the simulated chip counting any command outside its one allowed write.
$(BUILD)/test_se_container: $(SE_OPTIGA_SRC) $(SE_OPTIGA)/optiga-container.c | $(BUILD)
	$(CC) $(CFLAGS) -DLEEK_SE_CONTAINER_WRITES=1 -I$(SE_OPTIGA)/include \
	      -fsanitize=address,undefined -fno-sanitize-recover=all \
	      -fno-omit-frame-pointer -o $@ $^ -lm

TESTS += test_se_container
all: $(BUILD)/test_se_container

# The seed's backup copies (docs/BACKUP.md): the copy in the SE container
# (src/se-backup.c) and the SD -> vault restore, through the real vault, the
# real .zkv format, a directory as the card and the real LKSC container format
# over a fake chip (fake_se_store.c). Built as the esp32s3cam-color-se image
# builds them: an OPTIGA fitted, the container write path compiled in.
SE_BACKUP_SRC := test_se_backup.c fake_se_store.c ../src/se-backup.c ../src/sd-seed.c ../src/sdcard.c \
                 ../src/zkv.c ../src/zcash-fp.c esp_stubs.c host_stubs.c \
                 $(SE_OPTIGA)/optiga-proto.c $(SE_OPTIGA)/optiga-link.c $(SE_OPTIGA)/optiga-cmd.c \
                 $(SE_OPTIGA)/optiga-container.c $(VAULT_SRC) $(VAULT_CRYPTO)
$(BUILD)/test_se_backup: CFLAGS += -DAES_VAR -DLEEK_SE=LEEK_SE_OPTIGA -DLEEK_SE_CONTAINER_WRITES=1
$(BUILD)/test_se_backup: $(SE_BACKUP_SRC) $(HEADERS) ../../vectors/keys_vectors.h | $(BUILD)
	$(CC) $(CFLAGS) -I$(CRYPTO)/ed25519-donna -I$(SE_OPTIGA)/include -DLEEK_HOST_TEST \
	      -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer \
	      -o $@ $(SE_BACKUP_SRC) -lm

TESTS += test_se_backup
all: $(BUILD)/test_se_backup

# SLIP-39. The core has no ESP-IDF dependency, so the host drives it directly;
# entropy.c comes along because share values must come from the entropy gate.
# shamir.c and slip39_english.c are trezor-crypto's own (the SLIP-39 authors'),
# so the wordlist and the GF(256) interpolation are not duplicated here.
$(BUILD)/test_slip39: test_slip39.c ../src/slip39-backup.c ../src/entropy.c \
                     $(CRYPTO)/shamir.c $(CRYPTO)/slip39_english.c \
                     $(CRYPTO)/sha2.c $(CRYPTO)/hmac.c $(CRYPTO)/pbkdf2.c \
                     $(CRYPTO)/memzero.c | $(BUILD)
	$(CC) $(CFLAGS) -DLEEK_HOST_TEST -o $@ $^

$(BUILD)/test_slip39_asan: test_slip39.c ../src/slip39-backup.c ../src/entropy.c \
                     $(CRYPTO)/shamir.c $(CRYPTO)/slip39_english.c \
                     $(CRYPTO)/sha2.c $(CRYPTO)/hmac.c $(CRYPTO)/pbkdf2.c \
                     $(CRYPTO)/memzero.c | $(BUILD)
	$(CC) $(CFLAGS) -DLEEK_HOST_TEST \
	      -fsanitize=address,undefined -fno-omit-frame-pointer -o $@ $^

$(BUILD)/test_cbor: test_cbor.c ../src/cbor.c | $(BUILD)
	$(CC) $(CFLAGS) -o $@ $^

$(BUILD)/test_vault_kdf: test_vault_kdf.c ../components/leek-wallet/vault-kdf.c \
                         $(CRYPTO)/sha2.c $(CRYPTO)/pbkdf2.c $(CRYPTO)/hmac.c \
                         $(CRYPTO)/memzero.c | $(BUILD)
	$(CC) $(CFLAGS) -DLEEK_HOST_TEST -o $@ $^

$(BUILD)/test_entropy: test_entropy.c ../src/entropy.c \
                       $(CRYPTO)/sha2.c $(CRYPTO)/memzero.c | $(BUILD)
	$(CC) $(CFLAGS) -DLEEK_HOST_TEST -o $@ $^

$(BUILD)/test_passphrase: test_passphrase.c host_stubs.c $(CRYPTO_SRC) | $(BUILD)
	$(CC) $(CFLAGS) -o $@ $^

# wallet_stubs.c rather than the real vault: this suite defines its own
# wallet_wipe() to watch the ordering, and linking both would be a duplicate
# symbol. The stub still keeps a real salted verifier in NVS, because pin.c has
# nothing else to check a PIN against.
$(BUILD)/test_device_wipe: test_device_wipe.c esp_stubs.c host_stubs.c wallet_stubs.c \
                          ../components/leek-wallet/vault-kdf.c \
                          ../src/device-wipe.c ../src/pin.c \
                          $(CRYPTO)/sha2.c $(CRYPTO)/pbkdf2.c $(CRYPTO)/hmac.c \
                          $(CRYPTO)/memzero.c $(CRYPTO)/rand.c | $(BUILD)
	$(CC) $(CFLAGS) -DLEEK_HOST_TEST -o $@ $^

$(BUILD)/test_button: test_button.c esp_stubs.c ../src/button.c | $(BUILD)
	$(CC) $(CFLAGS) -DLEEK_HOST_TEST -o $@ $^

# The viewfinder is arithmetic over a byte buffer and nothing else: no sensor,
# no ESP-IDF, no stubs. That is why it was split out of camera.c.
$(BUILD)/test_viewfinder: test_viewfinder.c ../src/viewfinder.c | $(BUILD)
	$(CC) $(CFLAGS) -o $@ $^

# Per-stage scan timing and the time-to-complete-UR clock: arithmetic and
# formatting only, like the viewfinder.
$(BUILD)/test_scan_timing: test_scan_timing.c ../src/scan-timing.c | $(BUILD)
	$(CC) $(CFLAGS) -o $@ $^

# The OV5640 register values of the scan profile (gain ceiling, banding,
# shutter cap, AEC weights, zoom windows): pure, no driver.
$(BUILD)/test_camera_tune: test_camera_tune.c ../src/camera-tune.c | $(BUILD)
	$(CC) $(CFLAGS) -o $@ $^

# The Scan screen's automatic exposure search, driven by scripted
# located/decoded counters: pure, no sensor.
$(BUILD)/test_scan_autoexp: test_scan_autoexp.c ../src/scan-autoexp.c | $(BUILD)
	$(CC) $(CFLAGS) -o $@ $^

# Against the real vault, not a stub. src/pin.c no longer stores a verifier of
# its own, so "does this PIN open the device" is now a question only the real
# leek-wallet.c can answer - and test_no_fast_verifier_in_nvs() inspects the
# real NVS contents, which a stub's storage layout would say nothing about.
$(BUILD)/test_pin: CFLAGS += -DAES_VAR
$(BUILD)/test_pin: test_pin.c esp_stubs.c host_stubs.c \
                   $(VAULT_SRC) ../src/pin.c $(VAULT_CRYPTO) | $(BUILD)
	$(CC) $(CFLAGS) -I$(CRYPTO)/ed25519-donna -DLEEK_HOST_TEST -o $@ $^

# The temporary seed (T69), against the real vault and the fake NVS. It has to
# be the real one: the feature's whole claim is about what does and does not
# reach storage, and a stubbed vault would only prove things about the stub.
$(BUILD)/test_temp_seed: CFLAGS += -DAES_VAR
$(BUILD)/test_temp_seed: test_temp_seed.c esp_stubs.c host_stubs.c \
                         $(VAULT_SRC) $(VAULT_CRYPTO) | $(BUILD)
	$(CC) $(CFLAGS) -I$(CRYPTO)/ed25519-donna -DLEEK_HOST_TEST -o $@ $^

# The UI layer, against a framebuffer OLED and a fake wallet (see fake_wallet.c
# for why the real one is not linked here). The Wi-Fi/BLE/USB blocks in ui.c are
# all behind CONFIG_* macros that stay undefined on the host, so they vanish.
$(BUILD)/test_ui: CFLAGS += -DAES_VAR
# The reference board has no encoder, so its build hides Settings > Knob; the
# suite asks for the item so the setting can be driven through the menu.
$(BUILD)/test_ui: CFLAGS += -DUI_HAS_KNOB_SETTING=1
# Likewise Settings > Preview, which only the colour kit has.
$(BUILD)/test_ui: CFLAGS += -DUI_HAS_PREVIEW_SETTING=1
# And Main menu > Check address, which needs a camera the host board lacks.
$(BUILD)/test_ui: CFLAGS += -DUI_HAS_ADDR_CHECK=1
# Everything the UI links against except the panel, shared by test_ui (the
# text-grid fake panel) and render_screens (the real core and colour panel).
UI_SRC := esp_stubs.c host_stubs.c fake_wallet.c \
                  fake_input.c fake_protocol.c ../src/transport.c ../src/ble.c \
                  ../src/ble-name.c ../src/ble-chunk.c \
                  ../src/ui.c ../src/splash.c ../src/font5x7.c ../src/zcash-review.c ../src/zcash-receive.c ../src/zcash-fp.c \
                  ../src/zcash-addrcheck.c \
                  ../src/zcash-meta.c fake_zcash.c \
                  ../src/pin.c ../src/mnemonic-entry.c $(CRYPTO)/blake2b.c \
                  ../src/sd-seed.c ../src/sdcard.c ../src/zkv.c ../src/sd-sign.c ../src/zsig-encode.c \
                  ../src/zcash-sign.c ../src/zcash-worker.c $(ZSIGN)/platform/zsign_platform_host.c \
                  $(CRYPTO)/aes/aesgcm.c $(CRYPTO)/aes/aescrypt.c $(CRYPTO)/aes/aeskey.c \
                  $(CRYPTO)/aes/aestab.c $(CRYPTO)/aes/gf128mul.c \
                  ../src/entropy.c ../src/session.c ../src/text-entry.c \
                  ../src/cbor.c ../src/device-wipe.c \
                  ../src/qr-out.c ../src/ur-encoder.c ../src/ur.c ../src/ur-fountain.c \
                  ../src/backlight-level.c \
                  ../src/airgap.c ../src/camera.c ../src/camera-tune.c ../src/viewfinder.c ../src/scan-timing.c ../src/ur-decoder.c \
                  $(CRYPTO)/bip39.c $(CRYPTO)/bip39_english.c \
                  $(CRYPTO)/sha2.c $(CRYPTO)/pbkdf2.c \
                  $(CRYPTO)/hmac.c $(CRYPTO)/memzero.c $(CRYPTO)/rand.c \
                  $(CRYPTO)/ed25519-donna/curve25519-donna-scalarmult-base.c \
                  $(CRYPTO)/ed25519-donna/curve25519-donna-32bit.c \
                  $(CRYPTO)/ed25519-donna/curve25519-donna-helpers.c \
                  $(CRYPTO)/ed25519-donna/ed25519-donna-32bit-tables.c \
                  $(CRYPTO)/chacha20poly1305/chacha20poly1305.c \
                  $(CRYPTO)/chacha20poly1305/chacha_merged.c \
                  $(CRYPTO)/chacha20poly1305/poly1305-donna.c \
                  $(CRYPTO)/chacha20poly1305/rfc7539.c
UI_LIBS := $(BUILD)/libzsign_c.a $(ZSIGN)/target/release/libzsign_rust.a

$(BUILD)/test_ui: test_ui.c fake_oled.c $(UI_SRC) $(UI_LIBS) | $(BUILD)
	$(CC) $(CFLAGS) -I$(CRYPTO)/ed25519-donna -I$(ZSIGNC)/include -I$(ZSIGNC) -DLEEK_HOST_TEST -o $@ \
	    $(filter %.c,$^) $(UI_LIBS) -lpthread -ldl -lm

# Screens of the real ui.c on the S3 CAM colour kit, through the real oled-core
# and panel-color, written as PNGs (and the SH1107's view of the same frame,
# for comparison) so a layout change can be looked at without a board:
#
#   make screens          # -> build/screens/*.png (needs ImageMagick)
#
# Not part of `make test`: it asserts nothing a suite does not already.
$(BUILD)/render_screens: CFLAGS += -DAES_VAR -DLEEK_BOARD_S3CAM -DLEEK_DISPLAY=LEEK_DISPLAY_ST7789
$(BUILD)/render_screens: render_screens.c ../src/oled-core.c ../src/panel-color.c ../src/panel128.c \
                         ../src/qrcode.c $(UI_SRC) $(UI_LIBS) $(HEADERS) | $(BUILD)
	$(CC) $(CFLAGS) -I$(CRYPTO)/ed25519-donna -I$(ZSIGNC)/include -I$(ZSIGNC) -DLEEK_HOST_TEST -o $@ \
	    $(filter %.c,$^) $(UI_LIBS) -lpthread -ldl -lm
# The same for the development image with the OPTIGA backup screen
# (esp32s3cam-color-se): Settings > Secure element over the fake chip.
$(BUILD)/render_screens_se: CFLAGS += -DAES_VAR -DLEEK_BOARD_S3CAM -DLEEK_DISPLAY=LEEK_DISPLAY_ST7789 \
                                      -DLEEK_SE=LEEK_SE_OPTIGA -DLEEK_SE_CONTAINER_WRITES=1 -DUI_RENDER_SE=1
$(BUILD)/render_screens_se: render_screens.c ../src/oled-core.c ../src/panel-color.c ../src/panel128.c \
                            ../src/qrcode.c ../src/se-backup.c fake_se_store.c \
                            ../components/leek-wallet/vault-kdf.c ../components/leek-wallet/vault-crypt.c \
                            $(SE_OPTIGA)/optiga-proto.c $(SE_OPTIGA)/optiga-link.c $(SE_OPTIGA)/optiga-cmd.c \
                            $(SE_OPTIGA)/optiga-container.c \
                            $(UI_SRC) $(UI_LIBS) $(HEADERS) | $(BUILD)
	$(CC) $(CFLAGS) -I$(CRYPTO)/ed25519-donna -I$(ZSIGNC)/include -I$(ZSIGNC) -I$(SE_OPTIGA)/include -DLEEK_HOST_TEST -o $@ \
	    $(filter %.c,$^) $(UI_LIBS) -lpthread -ldl -lm
screens: $(BUILD)/render_screens $(BUILD)/render_screens_se
	mkdir -p $(BUILD)/screens && ./$(BUILD)/render_screens $(BUILD)/screens
	./$(BUILD)/render_screens_se $(BUILD)/screens

# The only suite that links the real components/leek-wallet.c. It has to: the
# crash-safety of a PIN change is entirely a property of that file's write
# ordering, and a fake vault would prove nothing about it. That is why the
# mbedtls and semphr shims exist.
$(BUILD)/test_pin_change: CFLAGS += -DAES_VAR
$(BUILD)/test_pin_change: test_pin_change.c esp_stubs.c host_stubs.c \
                          $(VAULT_SRC) ../src/pin.c $(VAULT_CRYPTO) | $(BUILD)
	$(CC) $(CFLAGS) -I$(CRYPTO)/ed25519-donna -DLEEK_HOST_TEST -o $@ $^

# A vault that cannot be read is never an empty one (docs/AUDIT-SD-WRITES.md
# N1): the real vault and PIN gate, with records broken and NVS unmountable.
TESTS += test_vault_unreadable
all: $(BUILD)/test_vault_unreadable
$(BUILD)/test_vault_unreadable: CFLAGS += -DAES_VAR
$(BUILD)/test_vault_unreadable: test_vault_unreadable.c esp_stubs.c host_stubs.c \
                                $(VAULT_SRC) ../src/pin.c $(VAULT_CRYPTO) | $(BUILD)
	$(CC) $(CFLAGS) -I$(CRYPTO)/ed25519-donna -DLEEK_HOST_TEST -o $@ $^

# The v1/v2 -> v3 KDF migration, cut after every write and again on the
# retry (docs/AUDIT-SD-WRITES.md N2), on vaults built as those firmwares wrote
# them.
TESTS += test_vault_migrate
all: $(BUILD)/test_vault_migrate
$(BUILD)/test_vault_migrate: CFLAGS += -DAES_VAR
$(BUILD)/test_vault_migrate: test_vault_migrate.c esp_stubs.c host_stubs.c \
                             $(VAULT_SRC) $(VAULT_CRYPTO) | $(BUILD)
	$(CC) $(CFLAGS) -I$(CRYPTO)/ed25519-donna -DLEEK_HOST_TEST -o $@ $^

# The real src/protocol.c, against an in-memory USB-Serial-JTAG pipe. This is
# the only place the wire protocol exists on the device, so it is the reference
# the mock has to match; see test_protocol.c.
PROTOCOL_SRC := test_protocol.c esp_stubs.c host_stubs.c fake_usb.c fake_wallet.c fake_zcash.c \
                ../src/zcash-sign.c ../src/zcash-worker.c $(ZSIGN)/platform/zsign_platform_host.c \
                ../src/zcash-meta.c ../src/zcash-fp.c ../src/zcash-storage.c $(CRYPTO)/blake2b.c \
                ../src/sd-sign.c ../src/zsig-encode.c ../src/sdcard.c \
                ../src/protocol.c ../src/cbor.c ../src/session.c ../src/pin.c \
                ../src/ble-chunk.c ../src/ble.c ../src/ble-name.c ../src/transport.c ../src/entropy.c \
                ../src/airgap.c ../src/ur-decoder.c ../src/ur-encoder.c ../src/ur.c \
                ../src/ur-fountain.c ../src/qr-out.c \
                $(CRYPTO)/bip39.c $(CRYPTO)/bip39_english.c \
                $(CRYPTO)/sha2.c $(CRYPTO)/pbkdf2.c \
                $(CRYPTO)/hmac.c $(CRYPTO)/memzero.c $(CRYPTO)/rand.c \
                $(CRYPTO)/ed25519-donna/curve25519-donna-scalarmult-base.c \
                $(CRYPTO)/ed25519-donna/curve25519-donna-32bit.c \
                $(CRYPTO)/ed25519-donna/curve25519-donna-helpers.c \
                $(CRYPTO)/ed25519-donna/ed25519-donna-32bit-tables.c \
                $(CRYPTO)/chacha20poly1305/chacha20poly1305.c \
                $(CRYPTO)/chacha20poly1305/chacha_merged.c \
                $(CRYPTO)/chacha20poly1305/poly1305-donna.c \
                $(CRYPTO)/chacha20poly1305/rfc7539.c

# Headers are prerequisites too.
#
# These rules listed only .c files, so a header-only edit rebuilt nothing. That
# is quietly wrong for the test binaries and actively harmful for `conformance`:
# it re-recorded the vectors from a STALE binary, producing a fixture that
# certifies behaviour the firmware no longer has. Found 2026-09-10, when
# a calldata bound 640 -> 768 (a #define, in a header) left test_protocol seven
# hours old and the regenerated vectors still pinned the 640 refusal.
#
# Coarse on purpose: every header in src/ and sim/, so nothing is missed by
# someone adding an #include. These binaries take seconds to build; a stale one
# costs an afternoon.
HEADERS := $(wildcard ../src/*.h) $(wildcard *.h)

# The zSign* tests run the real signers, so both backends link in.
PROTOCOL_LIBS := $(BUILD)/libzsign_c.a $(ZSIGN)/target/release/libzsign_rust.a -lpthread -ldl -lm
PROTOCOL_INC  := -I$(ZSIGNC)/include

$(BUILD)/test_protocol: $(PROTOCOL_SRC) $(HEADERS) $(BUILD)/libzsign_c.a $(ZSIGN)/target/release/libzsign_rust.a | $(BUILD)
	$(CC) $(CFLAGS) $(PROTOCOL_INC) -I$(CRYPTO)/ed25519-donna -DLEEK_HOST_TEST -o $@ $(PROTOCOL_SRC) $(PROTOCOL_LIBS)

# zdev: the protocol endpoint on a PTY, for driving a companion (zecz) with
# no board. Development only; see zdev.c. Not part of `make test`.
ZDEV_SRC := zdev.c $(filter-out test_protocol.c fake_usb.c fake_zcash.c,$(PROTOCOL_SRC)) \
            ../src/zcash-account.c ../src/zcash-review.c \
            $(CRYPTO)/bip32.c $(CRYPTO)/ecdsa.c $(CRYPTO)/bignum.c $(CRYPTO)/secp256k1.c \
            $(CRYPTO)/nist256p1.c $(CRYPTO)/curves.c $(CRYPTO)/ripemd160.c $(CRYPTO)/base58.c \
            $(CRYPTO)/blake256.c $(CRYPTO)/blake2b.c $(CRYPTO)/hasher.c $(CRYPTO)/groestl.c \
            $(CRYPTO)/sha3.c $(CRYPTO)/address.c $(CRYPTO)/rfc6979.c $(CRYPTO)/hmac_drbg.c \
            $(CRYPTO)/ed25519-donna/ed25519.c $(CRYPTO)/ed25519-donna/ed25519-keccak.c \
            $(CRYPTO)/ed25519-donna/ed25519-sha3.c $(CRYPTO)/ed25519-donna/curve25519-donna-32bit.c \
            $(CRYPTO)/ed25519-donna/modm-donna-32bit.c $(CRYPTO)/ed25519-donna/ed25519-donna-basepoint-table.c \
            $(CRYPTO)/ed25519-donna/ed25519-donna-impl-base.c
$(BUILD)/zdev: $(ZDEV_SRC) $(HEADERS) $(BUILD)/libzsign_c.a $(ZSIGN)/target/release/libzsign_rust.a | $(BUILD)
	$(CC) $(CFLAGS) $(PROTOCOL_INC) -I$(CRYPTO)/ed25519-donna -DLEEK_HOST_TEST -o $@ \
	    $(sort $(ZDEV_SRC)) $(PROTOCOL_LIBS) -lutil
zdev: $(BUILD)/zdev

# Sanitised build of the protocol suite, as a separate binary.
#
# Kept off the default target on purpose: `make test` has to stay the thing
# anyone runs without thinking, and ASan changes the exit codes and the runtime
# enough that a sanitiser failure and a test failure would look alike. This is
# the parser that reads attacker-controlled bytes, so it is the one place the
# extra runtime earns its keep.
#
# Known noise: UBSan reports misaligned u32 access inside trezor-crypto's
# chacha_merged.c, because protocol.c decrypts in place at rx_buf + 5 and the
# vendor code casts the buffer to u32. It is UB by the letter of C and benign
# on both hosts we build for; it is not an ASan finding and not a leak.
#
#   make -C sim asan
$(BUILD)/test_protocol_asan: $(PROTOCOL_SRC) $(HEADERS) $(BUILD)/libzsign_c.a $(ZSIGN)/target/release/libzsign_rust.a | $(BUILD)
	$(CC) $(CFLAGS) $(PROTOCOL_INC) -I$(CRYPTO)/ed25519-donna -DLEEK_HOST_TEST \
	      -fsanitize=address,undefined -fno-omit-frame-pointer -o $@ $(PROTOCOL_SRC) $(PROTOCOL_LIBS)

# The chunk layer gets the same treatment, for the same reason.
$(BUILD)/test_ble_chunk_asan: test_ble_chunk.c ../src/ble-chunk.c | $(BUILD)
	$(CC) $(CFLAGS) -fsanitize=address,undefined -fno-omit-frame-pointer -o $@ $^

# The C signer parses untrusted PCZT bytes, so its library is instrumented
# too and driven through the differential test's single-byte mutations.
$(BUILD)/test_zsign_diff_asan: test_zsign_diff.c ../../vectors/pczt_vectors.h $(ZC_TEST_DEPS) \
                               $(ZSIGN)/platform/zsign_platform_host.c $(ZC_SRC) \
                               $(ZSIGN)/target/release/libzsign_rust.a | $(BUILD)
	rm -rf $(BUILD)/zsign-c-asan && mkdir -p $(BUILD)/zsign-c-asan
	for f in $(ZC_SRC); do $(CC) $(ZC_CFLAGS) -fsanitize=address,undefined -fno-omit-frame-pointer \
	    -c $$f -o $(BUILD)/zsign-c-asan/$$(basename $$f).o || exit 1; done
	$(CC) $(CFLAGS) -fsanitize=address,undefined -fno-omit-frame-pointer \
	    -I$(ZSIGN)/include -I$(ZSIGNC)/include -I$(ZSIGNC) -o $@ $(filter %.c,$(filter-out $(ZC_SRC),$^)) \
	    $(BUILD)/zsign-c-asan/*.o $(ZSIGN)/target/release/libzsign_rust.a -lpthread -ldl -lm

asan: $(BUILD)/test_protocol_asan $(BUILD)/test_ble_chunk_asan $(BUILD)/test_slip39_asan $(BUILD)/test_ur_encoder_asan $(BUILD)/test_qr_out_asan $(BUILD)/test_zsign_diff_asan
	./$(BUILD)/test_protocol_asan
	./$(BUILD)/test_ble_chunk_asan
	./$(BUILD)/test_slip39_asan
	./$(BUILD)/test_ur_encoder_asan
	./$(BUILD)/test_qr_out_asan
	UBSAN_OPTIONS=halt_on_error=1 ./$(BUILD)/test_zsign_diff_asan

# What the six-digit passkey costs a relay. Measurement, not assertion, so it
# is built on request and never by `make test`. See passkey_grind.c.
$(BUILD)/passkey_grind: passkey_grind.c host_stubs.c ../src/session.c \
                        $(CRYPTO)/ed25519-donna/curve25519-donna-scalarmult-base.c \
                        $(CRYPTO)/ed25519-donna/curve25519-donna-32bit.c \
                        $(CRYPTO)/ed25519-donna/curve25519-donna-helpers.c \
                        $(CRYPTO)/ed25519-donna/ed25519-donna-32bit-tables.c \
                        $(CRYPTO)/chacha20poly1305/chacha20poly1305.c \
                        $(CRYPTO)/chacha20poly1305/chacha_merged.c \
                        $(CRYPTO)/chacha20poly1305/poly1305-donna.c \
                        $(CRYPTO)/chacha20poly1305/rfc7539.c \
                        $(CRYPTO)/hmac.c $(CRYPTO)/sha2.c $(CRYPTO)/memzero.c \
                        $(CRYPTO)/rand.c | $(BUILD)
	$(CC) $(CFLAGS) -O2 -I$(CRYPTO)/ed25519-donna -o $@ $^

# The fuzzer, over the same sources the protocol suite builds.
#
# Sanitised, always: without ASan this catches hangs and broken invariants and
# nothing else, and the whole reason to feed a parser random bytes is to find
# the read that goes one past the end. FUZZ_SEED and FUZZ_ITERS are the two
# knobs; the seed is printed on every run so a hit reproduces exactly.
#
#   make -C sim fuzz
#   make -C sim fuzz FUZZ_SEED=12345 FUZZ_ITERS=200000
FUZZ_SRC  := fuzz_transport.c $(filter-out test_protocol.c,$(PROTOCOL_SRC))
FUZZ_SEED ?= 1
FUZZ_ITERS ?= 20000

$(BUILD)/fuzz_transport: $(FUZZ_SRC) $(BUILD)/libzsign_c.a $(ZSIGN)/target/release/libzsign_rust.a | $(BUILD)
	$(CC) $(CFLAGS) $(PROTOCOL_INC) -I$(CRYPTO)/ed25519-donna -DLEEK_HOST_TEST \
	      -fsanitize=address,undefined -fno-omit-frame-pointer -o $@ $(FUZZ_SRC) $(PROTOCOL_LIBS)

fuzz: $(BUILD)/fuzz_transport
	./$(BUILD)/fuzz_transport $(FUZZ_SEED) $(FUZZ_ITERS)

$(BUILD):
	mkdir -p $(BUILD)

test: all
	@fail=0; for t in $(TESTS); do \
	  echo "== $$t"; ./$(BUILD)/$$t || fail=1; \
	done; exit $$fail

# The mock leg of T26. The firmware's own answers, written down as bytes for
# the TypeScript suite to compare against.
#
# Regenerated rather than checked in and trusted: the file is a recording of
# what protocol.c does today, so it has to be re-made from today's protocol.c
# or the mock is being compared against a memory. check.sh runs this before the
# app tests for exactly that reason, and git will show any change in the
# firmware's answers as a diff in a reviewed file.
VECTORS := ../../app/packages/core/test/conformance-vectors.json

conformance: $(BUILD)/test_protocol
	./$(BUILD)/test_protocol --emit-vectors $(VECTORS)

# (The QR wire format had a mock leg too, ur-conformance, recording what
# ur.c encodes for the Companion's TypeScript UR mirror. That mirror served
# the EVM air gap and went with it; the C suites above still test ur.c.)

clean:
	rm -rf $(BUILD)

.PHONY: all test asan fuzz conformance clean zdev splash-frames screens

# Touch input for the knob-driven UI (the RP2350 touch board): taps on rows,
# swipes, the Back/OK footer, and the guard on approval screens.
TESTS += test_touch_ui
all: $(BUILD)/test_touch_ui
$(BUILD)/test_touch_ui: test_touch_ui.c ../src/touch-ui.c ../src/touch-ui.h ../src/lock-hold.h | $(BUILD)
	$(CC) $(CFLAGS) -Werror -fsanitize=address,undefined -fno-sanitize-recover=all -DLEEK_HOST_TEST -DLEEK_BOARD_RP2350T=1 -o $@ $(filter %.c,$^)

# The footer hints on the touch board: the knob's words, read as buttons.
TESTS += test_hints_touch
all: $(BUILD)/test_hints_touch
$(BUILD)/test_hints_touch: test_hints.c ../src/hints.h ../src/board.h ../src/boards/rp2350t.h | $(BUILD)
	$(CC) $(CFLAGS) -DLEEK_BOARD_RP2350T -o $@ $(filter %.c,$^)

# The touch board's own widgets, pure, under the sanitizers and -Werror: the
# shuffled PIN pad (uniformity against a fake RNG, the wipe) and the seed-word
# keyboard (prefix filtering, every BIP-39 word reachable).
TOUCH_WIDGET_FLAGS := -Werror -fsanitize=address,undefined -fno-sanitize-recover=all -DLEEK_HOST_TEST
TESTS += test_pin_pad test_seed_keys
all: $(BUILD)/test_pin_pad $(BUILD)/test_seed_keys
$(BUILD)/test_pin_pad: test_pin_pad.c ../src/pin-pad.c ../src/pin-pad.h $(CRYPTO)/memzero.c | $(BUILD)
	$(CC) $(CFLAGS) $(TOUCH_WIDGET_FLAGS) -o $@ $(filter %.c,$^)
$(BUILD)/test_seed_keys: test_seed_keys.c ../src/seed-keys.c ../src/seed-keys.h $(CRYPTO)/bip39_english.c $(CRYPTO)/memzero.c | $(BUILD)
	$(CC) $(CFLAGS) $(TOUCH_WIDGET_FLAGS) -o $@ $(filter %.c,$^)

# The touch seed flow: count, words (auto-advance), review with the checksum
# (against trezor-crypto's mnemonic_check), edit from review, hold to import.
TESTS += test_seed_flow
all: $(BUILD)/test_seed_flow
$(BUILD)/test_seed_flow: test_seed_flow.c host_stubs.c ../src/seed-flow.c ../src/seed-flow.h ../src/seed-keys.c ../src/seed-keys.h ../src/touch-ui.h $(CRYPTO_SRC) | $(BUILD)
	$(CC) $(CFLAGS) $(TOUCH_WIDGET_FLAGS) -o $@ $(filter %.c,$^)

# The same three on a narrow portrait panel (touch-panel.h): the AI
# Camera's 240x284 layouts.
SMALL_PANEL := -DLEEK_PANEL_W=240 -DLEEK_PANEL_H=284
TESTS += test_pin_pad_small test_seed_keys_small test_seed_flow_small
all: $(BUILD)/test_pin_pad_small $(BUILD)/test_seed_keys_small $(BUILD)/test_seed_flow_small
$(BUILD)/test_pin_pad_small: test_pin_pad.c ../src/pin-pad.c ../src/pin-pad.h $(CRYPTO)/memzero.c | $(BUILD)
	$(CC) $(CFLAGS) $(TOUCH_WIDGET_FLAGS) $(SMALL_PANEL) -o $@ $(filter %.c,$^)
$(BUILD)/test_seed_keys_small: test_seed_keys.c ../src/seed-keys.c ../src/seed-keys.h $(CRYPTO)/bip39_english.c $(CRYPTO)/memzero.c | $(BUILD)
	$(CC) $(CFLAGS) $(TOUCH_WIDGET_FLAGS) $(SMALL_PANEL) -o $@ $(filter %.c,$^)
$(BUILD)/test_seed_flow_small: test_seed_flow.c host_stubs.c ../src/seed-flow.c ../src/seed-flow.h ../src/seed-keys.c ../src/seed-keys.h ../src/touch-ui.h $(CRYPTO_SRC) | $(BUILD)
	$(CC) $(CFLAGS) $(TOUCH_WIDGET_FLAGS) $(SMALL_PANEL) -o $@ $(filter %.c,$^)
