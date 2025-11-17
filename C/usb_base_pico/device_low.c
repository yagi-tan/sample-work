#include "device.h"
#include "device_internal.h"
#include "device_low.h"
#include "utilities.h"

#include <hardware/resets.h>
#include <hardware/structs/usb.h>

#include <inttypes.h>
#include <stdlib.h>
#include <string.h>

#define usb_hw_set ((usb_hw_t*) hw_set_alias_untyped(usb_hw))
#define usb_hw_clear ((usb_hw_t*) hw_clear_alias_untyped(usb_hw))

static int8_t dev_addr = 0;
volatile bool configured = false;

//! Transfer specific to endpoint(s).
typedef struct {
	volatile uint8_t *buf;											//!< Buffer located in DPSRAM.
	uint8_t ep_addr;												//!< Endpoint address (number/direction).
	bool is_sys;													//!< True if source is system, else user.
	bool next_pid;													//!< false -> DATA0, true -> DATA1.
} usb_low_xfer_t;

//! Transfer trackers. First entry is reserved for endpoint 0, the rest are for user endpoint(s), if any.
static usb_low_xfer_t xfers[USB_ENDPOINT_COUNT - 1u] = {
	{
		.buf = usb_dpram->ep0_buf_a,								//EP0 share buffer
		.ep_addr = 0u,
	}
};

//! Helper function to get endpoint control register for specific endpoint.
//! @param[in] num Endpoint number. Valid range 1 <= x <=15 (no control register for endpoint 0).
//! @param[in] dir Endpoint direction.
//! @return Register pointer in DPSRAM.
static io_rw_32* get_reg_ep_ctrl(uint8_t num, tusb_dir_t dir) {
	if ((num < 1u) || (num > 15u)) {
		logger(LOG_LEVEL_ERROR, "Invalid endpoint number %u for USB endpoint control register.\n", num);
		return NULL;
	}
	
	switch (dir) {
		case TUSB_DIR_IN:
			return &usb_dpram->ep_ctrl[num - 1u].in;
		case TUSB_DIR_OUT:
			return &usb_dpram->ep_ctrl[num - 1u].out;
		default:
			return NULL;
	}
}

//! Helper function to get buffer control register for specific endpoint.
//! @param[in] num Endpoint number. Valid range 0 <= x <=15.
//! @param[in] dir Endpoint direction.
//! @return Register pointer in DPSRAM.
static io_rw_32* get_reg_buf_ctrl(uint8_t num, tusb_dir_t dir) {
	if (num > 15u) {
		logger(LOG_LEVEL_ERROR, "Invalid endpoint number %u for USB buffer control register.\n", num);
		return NULL;
	}
	
	switch (dir) {
		case TUSB_DIR_IN:
			return &usb_dpram->ep_buf_ctrl[num].in;
		case TUSB_DIR_OUT:
			return &usb_dpram->ep_buf_ctrl[num].out;
		default:
			return NULL;
	}
}

//! Helper function to get xfer tracker for specific endpoint.
//! @param[in] num Endpoint number. Valid range 0 <= x <=15.
//! @param[in] dir Endpoint direction.
//! @return Pointer to endpoint configuration entry, or NULL if not found.
static usb_low_xfer_t* get_xfer(uint8_t num, tusb_dir_t dir) {
	usb_low_xfer_t *xfer = xfers;
	
	if (!num) {														//control endpoint share xfer
		return xfer;
	}
	
	num = tu_edpt_addr(num, dir);
	for (size_t i = 0u; i < (sizeof(xfers) / sizeof(*xfers)); ++i) {
		if (xfer->ep_addr == num) {
			return xfer;
		}
		++xfer;
	}
	
	logger(LOG_LEVEL_ERROR, "No USB xfer defined for endpoint %u:%u.\n", num, dir);
	
	return NULL;
}

bool usb_low_init(const tusb_desc_endpoint_t *user_eps, uint8_t count) {
	//Reset usb controller
	reset_unreset_block_num_wait_blocking(RESET_USBCTRL);
	
	//Clear any previous state in dpram just in case
	memset(usb_dpram, 0, sizeof(*usb_dpram));
	
	//Mux the controller to the onboard usb phy
	usb_hw->muxing = USB_USB_MUXING_TO_PHY_BITS | USB_USB_MUXING_SOFTCON_BITS;
	
	//Force VBUS detect so the device thinks it is plugged into a host
	usb_hw->pwr = USB_USB_PWR_VBUS_DETECT_BITS | USB_USB_PWR_VBUS_DETECT_OVERRIDE_EN_BITS;
	
	//Enable the USB controller in device mode.
	usb_hw->main_ctrl = USB_MAIN_CTRL_CONTROLLER_EN_BITS;
	
	//Enable an interrupt per EP0 transaction
	//Present full speed device by enabling pull up on DP
	usb_hw->sie_ctrl = USB_SIE_CTRL_EP0_INT_1BUF_BITS | USB_SIE_CTRL_PULLUP_EN_BITS;
	
	//interrupt when single buffer transfer is done, bus is reset, and setup packet is received
	usb_hw->inte = USB_INTS_BUFF_STATUS_BITS | USB_INTS_BUS_RESET_BITS | USB_INTS_SETUP_REQ_BITS;
	
	//add additional endpoints
	//**********************************************************************************
	if ((count + 1u) > (sizeof(xfers) / sizeof(*xfers))) {
		logger(LOG_LEVEL_CRITICAL, "Not enough slot to add %u user USB endpoint(s).\n", count);
		return false;
	}
	
	usb_low_xfer_t *slot = xfers + 1u;								//skip endpoint 0 slot
	uint16_t offset = 0u;
	
	for (uint8_t i = 0u; i < count; ++i) {
		if (user_eps->bmAttributes.xfer == TUSB_XFER_ISOCHRONOUS) {
			if (user_eps->wMaxPacketSize > USB_MAX_ISO_PACKET_SIZE) {
				logger(LOG_LEVEL_ERROR, "Endpoint %u max packet size '%u' over backend limit.\n", i,
					user_eps->wMaxPacketSize);
				return false;
			}
		}
		else if (user_eps->wMaxPacketSize > USB_MAX_PACKET_SIZE) {
			logger(LOG_LEVEL_ERROR, "Endpoint %u max packet size '%u' over backend limit.\n", i,
				user_eps->wMaxPacketSize );
			return false;
		}
		
		if ((offset + user_eps->wMaxPacketSize) > sizeof(usb_dpram->epx_data)) {
			logger(LOG_LEVEL_CRITICAL, "Endpoint %u memory range not fit DPSRAM scratch buffer.\n", i);
			return false;
		}
		
		slot->buf = usb_dpram->epx_data + offset;
		slot->ep_addr = user_eps->bEndpointAddress;
		
		*get_reg_ep_ctrl(tu_edpt_number(slot->ep_addr), tu_edpt_dir(slot->ep_addr)) =
			EP_CTRL_ENABLE_BITS | EP_CTRL_INTERRUPT_PER_BUFFER
			| (user_eps->bmAttributes.xfer << EP_CTRL_BUFFER_TYPE_LSB)
			| (((uintptr_t) slot->buf) ^ ((uintptr_t) usb_dpram));
		
		const div_t adj = div(user_eps->wMaxPacketSize, 64u);
		offset += ((adj.quot + !!adj.rem) * 64u); 					//ensure value is at 64-byte boundary
		
		++user_eps;
		++slot;
	}
	//**********************************************************************************
	
	//! @todo No need to wait for USB to be configured before returning, especially if device is not connected
	//!		  to host in the first place.
	//while (!configured) {											//wait for SET_CONFIGURATION command
	//	tight_loop_contents();
	//}
	
	return true;
}

//! Handles SET_ADDRESS standard request.
//! @param[in] addr New device address. Valid new device address is 1-127, 0 is for reset, and -1 for
//!					accepting address change (after request ACK).
//! @return False if \b addr outside known range x < -1.
bool usb_low_set_dev_addr(int8_t addr) {
	if (addr == -1) {
		logger(LOG_LEVEL_INFO, "USB device address %" PRIu32 "->%d\n", usb_hw->dev_addr_ctrl & 0x7F,
			dev_addr);
		usb_hw->dev_addr_ctrl = dev_addr;
	}
	else if (addr == 0) {
		logger(LOG_LEVEL_WARN, "USB device address reset to 0.\n");
		dev_addr = 0;
		usb_hw->dev_addr_ctrl = 0;
	}
	else if (addr > 0) {
		dev_addr = addr;
	}
	else {
		logger(LOG_LEVEL_ERROR, "Invalid USB device address '%d' to set.\n", addr);
		return false;
	}
	
	return true;
}

void usb_low_set_state_configured(bool state) {
	logger(LOG_LEVEL_INFO, "USB configured state: %u->%u\n", configured, state);
	
	if (!configured && state) {										//shift to configured state
		for (size_t i = 0u; i < (sizeof(xfers) / sizeof(*xfers)); ++i) {
			xfers[i].next_pid = false;								//reset data PID to DATA0
		}
	}
	
	configured = state;
}

bool usb_low_recv(uint8_t num, bool is_sys, bool is_init) {
	logger(LOG_LEVEL_DEBUG, "Receive data via ep%u\n", num);
	
	const tusb_desc_endpoint_t *ep = usb_get_ep(num, TUSB_DIR_OUT);
	usb_low_xfer_t *xfer = get_xfer(num, TUSB_DIR_OUT);
	
	if (is_init) {
		xfer->is_sys = is_sys;
		
		//control xfer new stage always starts with DATA1
		if (ep->bmAttributes.xfer == TUSB_XFER_CONTROL) {
			xfer->next_pid = true;
		}
	}
	
	*get_reg_buf_ctrl(num, TUSB_DIR_OUT) = (xfer->next_pid ? USB_BUF_CTRL_DATA1_PID : USB_BUF_CTRL_DATA0_PID)
		| USB_BUF_CTRL_AVAIL | ep->wMaxPacketSize;
	xfer->next_pid ^= 1u;											//flip PID
	
	return true;
}

//! Starts an IN transfer on a given endpoint.
//! @param ep, the endpoint configuration.
//! @param buf, the data buffer to send. Only applicable if the endpoint is TX
//! @param len, the length of the data in buf (this example limits max len to one packet - 64 bytes)
//! @return False if no error occurred during callback.
bool usb_low_send(uint8_t num, bool is_sys, bool is_init) {
	logger(LOG_LEVEL_DEBUG, "Send data via ep%u\n", num);
	
	const tusb_desc_endpoint_t *ep = usb_get_ep(num, TUSB_DIR_IN);
	usb_low_xfer_t *xfer = get_xfer(num, TUSB_DIR_IN);
	uint16_t len = ep->wMaxPacketSize;
	bool result = true;
	
	if (is_init) {
		xfer->is_sys = is_sys;
		
		//control xfer new stage always starts with DATA1
		if (ep->bmAttributes.xfer == TUSB_XFER_CONTROL) {
			xfer->next_pid = true;
		}
	}
	
	if (usb_call_cb_send_data(num, (uint8_t*) xfer->buf, &len, xfer->is_sys)) {
		*get_reg_buf_ctrl(num, TUSB_DIR_IN) = USB_BUF_CTRL_FULL
			| (xfer->next_pid ? USB_BUF_CTRL_DATA1_PID : USB_BUF_CTRL_DATA0_PID) | USB_BUF_CTRL_AVAIL | len;
		xfer->next_pid ^= 1u;										//flip PID
	}
	else {
		result = false;
	}
	
	return result;
}

void usb_low_irq_handler() {
	uint32_t ints = usb_hw->ints;
	
	if (ints & USB_INTS_SETUP_REQ_BITS) {							//setup packet received
		ints ^= USB_INTS_SETUP_REQ_BITS;
		
		usb_ctrl_handler((const tusb_control_request_t*) usb_dpram->setup_packet);
		usb_hw_clear->sie_status = USB_SIE_STATUS_SETUP_REC_BITS;
	}
	
	if (ints & USB_INTS_BUFF_STATUS_BITS) {							//buffer xfer has been completed
		ints ^= USB_INTS_BUFF_STATUS_BITS;
		
		uint32_t bit = 1u, rem_bufs = usb_hw->buf_status;
		
		for (uint8_t i = 0u; rem_bufs && (i < (USB_NUM_ENDPOINTS * 2u)); ++i) {
			if (rem_bufs & bit) {
				usb_hw_clear->buf_status = bit;						//clear this in advance
				
				//IN transfer for even i, OUT transfer for odd i
				const tusb_dir_t dir = (i & 1u) ? TUSB_DIR_OUT : TUSB_DIR_IN;
				const uint8_t num = i >> 1u;
				usb_low_xfer_t *xfer = get_xfer(num, dir);
				
				logger(LOG_LEVEL_DEBUG, "Buffer xfer done for ep%u-%u.\n", num, dir);
				
				if (__builtin_expect(!!xfer, true)) {
					const uint16_t len = *get_reg_buf_ctrl(num, dir) & USB_BUF_CTRL_LEN_MASK;
					
					if (dir == TUSB_DIR_IN) {
						usb_call_cb_send(num, xfer->is_sys);
					}
					else {
						usb_call_cb_recv(num, (uint8_t*) xfer->buf, len, xfer->is_sys);
					}
				}
				else {
					logger(LOG_LEVEL_WARN, "Got buffer xfer done for unknown ep%u-%u.\n", num, dir);
				}
				
				rem_bufs ^= bit;
			}
			bit <<= 1u;
		}
	}
	
	if (ints & USB_INTS_BUS_RESET_BITS) {							//bus is reset
		ints ^= USB_INTS_BUS_RESET_BITS;
		usb_hw_clear->sie_status = USB_SIE_STATUS_BUS_RESET_BITS;
		
		logger(LOG_LEVEL_WARN, "USB bus reset\n");
		
		usb_low_set_dev_addr(0);
		usb_low_set_state_configured(false);
	}
	
	if (ints) {
		logger(LOG_LEVEL_WARN, "Unhandled IRQ 0x%" PRIX32 "\n", ints);
	}
}
