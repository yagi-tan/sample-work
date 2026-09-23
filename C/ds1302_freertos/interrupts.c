#include "interrupts.h"
#include "ds1302.h"

#include <hardware/irq.h>
#include <hardware/pio.h>

//! \b PIO0_IRQ_0 global handler.
static void pio0_irq0() {
	ds1302_pio0_irq0_handler();
}

//! Setups interrupts used in entire system.
//! @return Always true.
bool setup_interrupts() {
	bool result = true;

	irq_set_exclusive_handler(PIO0_IRQ_0, pio0_irq0);
	irq_set_enabled(PIO0_IRQ_0, true);

	//1 timer alarm is used for UART input handling (detect input completion)

	return result;
}
