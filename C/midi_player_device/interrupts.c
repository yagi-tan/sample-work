#include "interrupts.h"
#include "own_pwm.h"
#include "own_usb.h"

#include <hardware/dma.h>
#include <hardware/irq.h>

//! \b DMA_IRQ_0 global handler.
static void dma_irq0() {
	own_pwm_dma_irq0_handler(&dma_hw->ints0);
}

//! \b USBCTRL_IRQ global handler.
static void usbctrl_irq() {
	own_usb_usbctrl_irq_handler();
}

//! Setups interrupts used in entire system.
//! @return Always true.
bool setup_interrupts() {
	irq_set_exclusive_handler(DMA_IRQ_0, dma_irq0);
	irq_set_enabled(DMA_IRQ_0, true);
	irq_set_exclusive_handler(USBCTRL_IRQ, usbctrl_irq);
	irq_set_enabled(USBCTRL_IRQ, true);
	
	return true;
}
