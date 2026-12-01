/*
 * LeekWallet RP2350 bring-up probe, step 1.
 *
 * Prints, every 2 s over USB serial: the chip's unique ID, the flash size,
 * and a TRNG sample with a crude stuck/constant check. It reads only: no
 * flash erase or program, no OTP access, no GPIO driven.
 */
#include <stdio.h>
#include <string.h>
#include "pico/stdlib.h"
#include "pico/unique_id.h"
#include "pico/rand.h"
#include "hardware/flash.h"

static void hex(const uint8_t *b, size_t n)
{
    for (size_t i = 0; i < n; i++) printf("%02x", b[i]);
}

int main(void)
{
    stdio_init_all();
    uint32_t n = 0;
    for (;;) {
        sleep_ms(2000);
        pico_unique_board_id_t id;
        pico_get_unique_board_id(&id);
        uint8_t jedec_cmd[4] = {0x9f, 0, 0, 0}, jedec[4] = {0};
        flash_do_cmd(jedec_cmd, jedec, 4);

        uint8_t r[32];
        for (int i = 0; i < 32; i += 8) {
            uint64_t v = get_rand_64();
            memcpy(r + i, &v, 8);
        }
        int same = 1;
        for (int i = 1; i < 32; i++) same &= (r[i] == r[0]);

        printf("LEEKPROBE %lu id=", (unsigned long)n++);
        hex(id.id, PICO_UNIQUE_BOARD_ID_SIZE_BYTES);
        printf(" jedec=%02x%02x%02x flash=%u KB rand=", jedec[1], jedec[2], jedec[3],
               jedec[3] ? (1u << jedec[3]) / 1024 : 0);
        hex(r, sizeof r);
        printf(" %s\n", same ? "RAND-STUCK" : "rand-ok");
    }
}
