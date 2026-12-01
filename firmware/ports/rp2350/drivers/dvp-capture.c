/* OV5640 DVP capture: PWM XCLK, PIO, DMA. See dvp-capture.h. */
#include "dvp-capture.h"

#include "board.h"
#include "ov5640-regs.h"

#include "hardware/clocks.h"
#include "hardware/dma.h"
#include "hardware/gpio.h"
#include "hardware/irq.h"
#include "hardware/pio.h"
#include "hardware/pwm.h"
#include "pico/time.h"

#include "dvp-y8.pio.h"

#define DVP_PINS      11          /* D0..D7, VSYNC, HREF, PCLK */
#define DVP_DMA_IRQ   1           /* DMA_IRQ_1: the panel and others keep 0 */

_Static_assert(PIN_CAM_VSYNC == PIN_CAM_D0 + 8 && PIN_CAM_HREF == PIN_CAM_D0 + 9 &&
               PIN_CAM_PCLK == PIN_CAM_D0 + 10,
               "dvp-y8.pio wants VSYNC, HREF, PCLK right after D0..D7");

static PIO      pio;
static uint     sm, offset;
static int      dma_ch = -1;
static uint16_t frame_w, frame_h;

static volatile bool     armed, done;
static volatile uint32_t arm_us, done_us;
static volatile uint32_t vsyncs;

uint32_t dvp_xclk_start(uint32_t want_hz)
{
    const uint32_t sys = clock_get_hz(clk_sys);
    const uint32_t div = dvp_xclk_div(sys, want_hz);
    const uint slice = pwm_gpio_to_slice_num(PIN_CAM_XCLK);
    pwm_config c = pwm_get_default_config();
    pwm_config_set_clkdiv_int(&c, 1);
    pwm_config_set_wrap(&c, (uint16_t)(div - 1));
    pwm_init(slice, &c, false);
    pwm_set_gpio_level(PIN_CAM_XCLK, (uint16_t)(div / 2));
    gpio_set_function(PIN_CAM_XCLK, GPIO_FUNC_PWM);
    gpio_set_drive_strength(PIN_CAM_XCLK, GPIO_DRIVE_STRENGTH_8MA);
    gpio_set_slew_rate(PIN_CAM_XCLK, GPIO_SLEW_RATE_FAST);
    pwm_set_enabled(slice, true);
    return sys / div;
}

void dvp_xclk_stop(void)
{
    pwm_set_enabled(pwm_gpio_to_slice_num(PIN_CAM_XCLK), false);
    gpio_init(PIN_CAM_XCLK);
    gpio_set_dir(PIN_CAM_XCLK, GPIO_OUT);
    gpio_put(PIN_CAM_XCLK, 0);
}

static void dma_irq(void)
{
    if (dma_ch >= 0 && dma_irqn_get_channel_status(DVP_DMA_IRQ, (uint)dma_ch)) {
        dma_irqn_acknowledge_channel(DVP_DMA_IRQ, (uint)dma_ch);
        if (armed) {
            done_us = time_us_32();
            done = true;
        }
    }
}

static void vsync_irq(void)
{
    if (gpio_get_irq_event_mask(PIN_CAM_VSYNC) & GPIO_IRQ_EDGE_RISE) {
        gpio_acknowledge_irq(PIN_CAM_VSYNC, GPIO_IRQ_EDGE_RISE);
        vsyncs++;
    }
}

bool dvp_capture_init(uint16_t width, uint16_t height)
{
    if (dma_ch >= 0 || (width & 3u) != 0) {
        return false;
    }
    if (!pio_claim_free_sm_and_add_program_for_gpio_range(&leek_dvp_y8_program, &pio, &sm,
                                                          &offset, PIN_CAM_D0, DVP_PINS, true)) {
        return false;
    }
    dma_ch = dma_claim_unused_channel(false);
    if (dma_ch < 0) {
        pio_remove_program_and_unclaim_sm(&leek_dvp_y8_program, pio, sm, offset);
        return false;
    }
    frame_w = width;
    frame_h = height;

    for (uint i = 0; i < DVP_PINS; i++) {
        const uint pin = PIN_CAM_D0 + i;
        pio_gpio_init(pio, pin);
        /* No pulls: RP2350-E9 can latch an input with its pull-down on. */
        gpio_disable_pulls(pin);
    }
    pio_sm_set_consecutive_pindirs(pio, sm, PIN_CAM_D0, DVP_PINS, false);

    pio_sm_config c = leek_dvp_y8_program_get_default_config(offset);
    sm_config_set_in_pins(&c, PIN_CAM_D0);
    sm_config_set_in_shift(&c, true, true, 32);
    sm_config_set_clkdiv_int_frac8(&c, 1, 0);
    pio_sm_init(pio, sm, offset + leek_dvp_y8_offset_start, &c);

    armed = done = false;
    vsyncs = 0;
    irq_add_shared_handler(dma_get_irq_num(DVP_DMA_IRQ), dma_irq,
                           PICO_SHARED_IRQ_HANDLER_DEFAULT_ORDER_PRIORITY);
    dma_irqn_set_channel_enabled(DVP_DMA_IRQ, (uint)dma_ch, true);
    irq_set_enabled(dma_get_irq_num(DVP_DMA_IRQ), true);

    gpio_add_raw_irq_handler(PIN_CAM_VSYNC, vsync_irq);
    gpio_set_irq_enabled(PIN_CAM_VSYNC, GPIO_IRQ_EDGE_RISE, true);
    irq_set_enabled(IO_IRQ_BANK0, true);
    return true;
}

void dvp_capture_abort(void)
{
    if (dma_ch < 0) {
        return;
    }
    armed = false;
    pio_sm_set_enabled(pio, sm, false);
    /* Mask the channel's interrupt around the abort, so an abort is not
       reported as a completion. */
    dma_irqn_set_channel_enabled(DVP_DMA_IRQ, (uint)dma_ch, false);
    dma_channel_abort((uint)dma_ch);
    dma_irqn_acknowledge_channel(DVP_DMA_IRQ, (uint)dma_ch);
    dma_irqn_set_channel_enabled(DVP_DMA_IRQ, (uint)dma_ch, true);
    done = false;
}

void dvp_capture_deinit(void)
{
    if (dma_ch < 0) {
        return;
    }
    dvp_capture_abort();
    gpio_set_irq_enabled(PIN_CAM_VSYNC, GPIO_IRQ_EDGE_RISE, false);
    gpio_remove_raw_irq_handler(PIN_CAM_VSYNC, vsync_irq);
    dma_irqn_set_channel_enabled(DVP_DMA_IRQ, (uint)dma_ch, false);
    irq_remove_handler(dma_get_irq_num(DVP_DMA_IRQ), dma_irq);
    dma_channel_unclaim((uint)dma_ch);
    dma_ch = -1;
    pio_remove_program_and_unclaim_sm(&leek_dvp_y8_program, pio, sm, offset);
    for (uint i = 0; i < DVP_PINS; i++) {
        gpio_init(PIN_CAM_D0 + i);   /* plain inputs again */
        gpio_disable_pulls(PIN_CAM_D0 + i);
    }
}

void dvp_capture_arm(uint8_t *dst)
{
    if (dma_ch < 0 || dst == NULL) {
        return;
    }
    dvp_capture_abort();
    pio_sm_clear_fifos(pio, sm);
    pio_sm_restart(pio, sm);
    pio_sm_exec(pio, sm, pio_encode_jmp(offset + leek_dvp_y8_offset_start));

    dma_channel_config c = dma_channel_get_default_config((uint)dma_ch);
    channel_config_set_transfer_data_size(&c, DMA_SIZE_32);
    channel_config_set_read_increment(&c, false);
    channel_config_set_write_increment(&c, true);
    channel_config_set_dreq(&c, pio_get_dreq(pio, sm, false));
    done = false;
    arm_us = time_us_32();
    armed = true;
    dma_channel_configure((uint)dma_ch, &c, dst, &pio->rxf[sm],
                          (uint32_t)frame_w * frame_h / 4u, true);
    pio_sm_put(pio, sm, (uint32_t)frame_w - 1u);
    pio_sm_set_enabled(pio, sm, true);
}

bool dvp_capture_done(uint32_t *us)
{
    if (!armed || !done) {
        return false;
    }
    armed = false;
    pio_sm_set_enabled(pio, sm, false);
    if (us != NULL) {
        *us = done_us - arm_us;
    }
    return true;
}

uint32_t dvp_capture_age_us(void)
{
    return armed ? time_us_32() - arm_us : 0;
}

uint32_t dvp_vsync_count(void)
{
    return vsyncs;
}
