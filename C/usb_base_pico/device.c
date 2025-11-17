#include "device.h"
#include "device_internal.h"
#include "device_low.h"
#include "utilities.h"

#define USB_ID_VENDOR			0x0627u								//!< USB vendor ID
#define USB_ID_PRODUCT			0x0001u								//!< USB product ID
#define USB_MAX_POWER			50u									//!< 50 * 2mA = 100mA
#define USB_SELECT_CONFIG		1u									//!< The only configuration available.
#define USB_SELECT_INTERFACE	0									//!< The only interface available.
#define DEVICE_VERSION			0x0100u								//!< This device version.

static uint16_t ep0_val = 0u;										//!< Last SETUP-related request value.
static uint8_t ep0_len = 0u;										//!< Transfer data length, if any.
static uint8_t ep0_req = UINT8_MAX;									//!< Last SETUP-related request.

static usb_recv_cb user_cb_recv = NULL;
static usb_send_cb user_cb_send = NULL;
static usb_send_data_cb user_cb_send_data = NULL;
static usb_setup_vendor_cb user_cb_vendor = NULL;

static const tusb_desc_device_t dev_desc = {
	.bLength = sizeof(tusb_desc_device_t),
	.bDescriptorType = TUSB_DESC_DEVICE,
	.bcdUSB = 0x0110,												//USB 1.1 device
	.bDeviceClass = 0,												//Specified in interface descriptor
	.bDeviceSubClass = 0,											//No subclass
	.bDeviceProtocol = 0,											//No protocol
	.bMaxPacketSize0 = 64,
	.idVendor = USB_ID_VENDOR,
	.idProduct = USB_ID_PRODUCT,
	.bcdDevice = DEVICE_VERSION,
	.iManufacturer = 1,
	.iProduct = 2,
	.iSerialNumber = 3,
	.bNumConfigurations = 1
};

static const tusb_desc_configuration_t config_desc = {
	.bLength         = sizeof(tusb_desc_configuration_t),
	.bDescriptorType = TUSB_DESC_CONFIGURATION,
	.wTotalLength    = sizeof(tusb_desc_configuration_t) + sizeof(tusb_desc_interface_t)
		+ ((USB_ENDPOINT_COUNT - 2u) * sizeof(tusb_desc_endpoint_t)),
	.bNumInterfaces  = 1,
	.bConfigurationValue = USB_SELECT_CONFIG,
	.iConfiguration = 0,		//No string
	.bmAttributes = 0xc0,		//attributes: self powered, no remote wakeup
	.bMaxPower = USB_MAX_POWER
};

static const uint8_t lang_desc[] = {
	4u,																//bLength
	TUSB_DESC_STRING,												//bDescriptorType = String Descriptor
	0x09u, 0x08u													//LANGID = English (United Kingdom)
};

static const tusb_desc_interface_t intf_desc = {
	.bLength            = sizeof(tusb_desc_interface_t),
	.bDescriptorType    = TUSB_DESC_INTERFACE,
	.bInterfaceNumber   = USB_SELECT_INTERFACE,
	.bAlternateSetting  = USB_SELECT_INTERFACE,
	.bNumEndpoints      = USB_ENDPOINT_COUNT - 2u,
	.bInterfaceClass    = 0xff,	//Vendor specific endpoint
	.bInterfaceSubClass = 0,
	.bInterfaceProtocol = 0,
	.iInterface         = 0
};

//limit string length to (64 (max packet size) - 2 (header) - 1 (avoid filling packet)) / 2 (16-bit Unicode)
static const char* desc_strs[] = {
	"x64 Factory",													//vendor
	"x64 Product",													//product
	"ABCD-1234"														//serial
};

static tusb_desc_endpoint_t eps[USB_ENDPOINT_COUNT] = {
	{
		.bLength = sizeof(tusb_desc_endpoint_t),
		.bDescriptorType = TUSB_DESC_ENDPOINT,
		.bEndpointAddress = (TUSB_DIR_IN << 7u) | 0u,
		.bmAttributes = { TUSB_XFER_CONTROL, 0u, 0u },
		.wMaxPacketSize = 64u,
		.bInterval = 0u
	},
	{
		.bLength = sizeof(tusb_desc_endpoint_t),
		.bDescriptorType = TUSB_DESC_ENDPOINT,
		.bEndpointAddress = (TUSB_DIR_OUT << 7u) | 0u,
		.bmAttributes = { TUSB_XFER_CONTROL, 0u, 0u },
		.wMaxPacketSize = 64u,
		.bInterval = 0u
	}
};

static void reset_session() {
	ep0_val = 0u;
	ep0_len = 0u;
	ep0_req = UINT8_MAX;
}

static void sys_cb_recv(uint8_t num, const uint8_t*, uint16_t len) {
	assert(!num);
	
	if (len) {														//received proper data; ignored though
		ep0_len = 0u;												//maintain request but change length
		usb_low_send(0u, true, true);								//send ACK to host
	}
	else {															//last receive is ACK
		logger(LOG_LEVEL_INFO, "CTRL STD OUT bRequest:%0X wValue:%04X complete.\n", ep0_req, ep0_val);
		reset_session();
	}
}

static void sys_cb_send(uint8_t num) {
	assert(!num);
	
	if (ep0_len) {													//last send is data transfer
		ep0_len = 0u;												//maintain request but change length
		usb_low_recv(0u, true, true);								//receive ACK from host
	}
	else {															//last send is ACK
		if (ep0_req == TUSB_REQ_SET_ADDRESS) {						//got ACK for SET_ADDRESS request
			usb_low_set_dev_addr(-1);								//accept device address change
		}
		
		logger(LOG_LEVEL_INFO, "CTRL STD IN bRequest:%0X wValue:%04X complete.\n", ep0_req, ep0_val);
		reset_session();
	}
}

static bool sys_cb_send_data(uint8_t num, uint8_t *buf, uint16_t *len) {
	assert(!num);
	
	if (!ep0_len) {													//zero-length packet for ACK
		*len = 0u;
		return true;
	}
	
	bool result = true;
	
	switch (ep0_req) {
	case TUSB_REQ_GET_DESCRIPTOR:
		switch (ep0_val >> 8u) {
		case TUSB_DESC_DEVICE:
			ep0_len = TU_MIN(ep0_len, sizeof(tusb_desc_device_t));
			ep0_len = TU_MIN(ep0_len, *len);
			memcpy(buf, &dev_desc, ep0_len);
			*len = ep0_len;
			break;
		case TUSB_DESC_CONFIGURATION:
			ep0_len = TU_MIN(ep0_len, *len);
			
			if (__builtin_expect(ep0_len >= sizeof(tusb_desc_configuration_t), true)) {
				memcpy(buf, &config_desc, sizeof(tusb_desc_configuration_t));
				*len = sizeof(tusb_desc_configuration_t);
			}
			else {
				logger(LOG_LEVEL_ERROR, "Buffer size not enough to fit basic USB config desc.\n");
				result = false;
				break;
			}
			
			if (ep0_len >= config_desc.wTotalLength) {
				buf += sizeof(tusb_desc_configuration_t);
				
				memcpy(buf, &intf_desc, sizeof(tusb_desc_interface_t));
				buf += sizeof(tusb_desc_interface_t);
				
				const tusb_desc_endpoint_t *ep = eps + 2u;			//skip endpoint 0s
				for (uint8_t i = 2u; i < USB_ENDPOINT_COUNT; ++i) {
					memcpy(buf, ep, sizeof(tusb_desc_endpoint_t));
					buf += sizeof(tusb_desc_endpoint_t);
					++ep;
				}
				
				*len = config_desc.wTotalLength;
			}
			
			break;
		case TUSB_DESC_STRING: {
			uint8_t str_idx = ep0_val & 0xffu;
			
			if (str_idx) {
				--str_idx;
				
				if (__builtin_expect(str_idx < sizeof(desc_strs), true)) {
					ep0_len = TU_MIN(ep0_len, *len);
					
					if (__builtin_expect(ep0_len >= sizeof(tusb_desc_string_t), true)) {
						const char *str = desc_strs[str_idx];
						const uint8_t str_len = strlen(str);
						
						//convert to 16-bit Unicode string
						ep0_len = TU_MIN(ep0_len, sizeof(tusb_desc_string_t) + str_len * 2u);
						buf[0u] = ep0_len;
						buf[1u] = TUSB_DESC_STRING;
						
						buf += sizeof(tusb_desc_string_t);
						for (uint8_t idx = sizeof(tusb_desc_string_t); idx < ep0_len; ++idx) {
							if (idx % 2u) {
								*buf++ = 0u;
							}
							else {
								*buf++ = *str++;
							}
						}
						*len = ep0_len;
					}
					else {
						logger(LOG_LEVEL_ERROR, "Buffer size not enough to fit basic USB string desc.\n");
						result = false;
					}
				}
				else {
					logger(LOG_LEVEL_ERROR, "Invalid USB string descriptor index '%u'.\n", str_idx);
					result = false;
				}
			}
			else {
				ep0_len = TU_MIN(ep0_len, *len);
				
				if (__builtin_expect(ep0_len >= sizeof(lang_desc), true)) {
					memcpy(buf, &lang_desc, sizeof(lang_desc));
					*len = sizeof(lang_desc);
				}
				else {
					logger(LOG_LEVEL_ERROR, "Buffer size not enough to fit USB lang desc.\n");
					result = false;
				}
			}
			
			break;
		}
		default:
			logger(LOG_LEVEL_ERROR, "Found unhandled sys send GET_DESCRIPTOR request val:%04x.\n", ep0_val);
			result = false;
		}
		
		break;
	default:
		logger(LOG_LEVEL_ERROR, "Found unhandled sys send request req:%04X val:%04X.\n", ep0_req, ep0_val);
		result = false;
	}
	
	return result;
}

//! Starts OUT transfer on a given endpoint.
static inline bool usb_recv_int(uint8_t num, bool is_sys, bool is_init) {
	return usb_low_recv(num, is_sys, is_init);
}

//! Starts IN transfer on a given endpoint. To be used internally.
static inline bool usb_send_int(uint8_t num, bool is_sys, bool is_init) {
	return usb_low_send(num, is_sys, is_init);
}

//! Helper function to send ACK for default control endpoint.
//! @param[in] req SETUP standard control request as source.
static bool usb_send_ack(uint8_t req) {
	ep0_val = 0u;
	ep0_len = 0u;
	ep0_req = req;
	return usb_send_int(0u, true, true);
}

//! Helper function to get endpoint descriptor.
//! @param[in] num Endpoint number. Valid range 0 <= x <=15.
//! @param[in] dir Endpoint direction.
//! @return Pointer to endpoint descriptor entry, or NULL if not found.
const tusb_desc_endpoint_t* usb_get_ep(uint8_t num, tusb_dir_t dir) {
	const tusb_desc_endpoint_t *ep = eps;
	
	num = tu_edpt_addr(num, dir);
	for (uint8_t i = 0; i < (sizeof(eps) / sizeof(*eps)); i++) {
		if (ep->bEndpointAddress == num) {
			return ep;
		}
		++ep;
	}
	
	logger(LOG_LEVEL_ERROR, "USB endpoint %u:%u not defined.\n", num, dir);
	
	return NULL;
}

//! Initialises USB subsystem.
//! @param[in] user_eps User-defined additional endpoint(s). May be freed after function call.
//! @param[in] count \b user_eps list entry count.
//! @param[in] cb_in IN memory transfer callback function.
//! @param[in] cb_out OUT memory transfer callback function.
//! @param[in] cb_fin Callback function called when memory transfer finishes.
//! @param[in] cb_vendor Handler for vendor (user-defined) section in SETUP packet.
//! @return False if \b count over available slot, or \b user_eps contains control endpoint(s) or use endpoint
//!			0.
bool usb_init(const tusb_desc_endpoint_t *user_eps, uint8_t count, usb_recv_cb cb_recv, usb_send_cb cb_send,
usb_send_data_cb cb_send_data, usb_setup_vendor_cb cb_vendor) {
	//add additional endpoints
	//**********************************************************************************
	for (uint8_t i = 0u; i < count; ++i) {
		const tusb_desc_endpoint_t *ep = user_eps + i;
		
		if (ep->bmAttributes.xfer == TUSB_XFER_CONTROL) {
			logger(LOG_LEVEL_ERROR, "No user-defined control endpoint allowed.\n");
			return false;
		}
		if (!tu_edpt_number(ep->bEndpointAddress)) {
			logger(LOG_LEVEL_ERROR, "User-defined endpoint cannot use endpoint 0.\n");
			return false;
		}
		
		for (uint8_t chk = i + 1u; chk < count; ++chk) {
			if (user_eps[chk].bEndpointAddress == ep->bEndpointAddress) {
				logger(LOG_LEVEL_ERROR, "Current user-defined endpoint %u=%02X overlap with %u=%02X.\n",
					i, ep->bEndpointAddress, chk, user_eps[chk].bEndpointAddress);
				return false;
			}
		}
	}
	
	if ((count + 2u) > (sizeof(eps) / sizeof(*eps))) {
		logger(LOG_LEVEL_CRITICAL, "Not enough slot to add %u user USB endpoint(s).\n", count);
		return false;
	}
	
	memcpy(eps + 2u, user_eps, count * sizeof(tusb_desc_endpoint_t));	//skip endpoint 0 slots
	//**********************************************************************************
	
	user_cb_recv = cb_recv;
	user_cb_send = cb_send;
	user_cb_send_data = cb_send_data;
	user_cb_vendor = cb_vendor;
	
	return usb_low_init(user_eps, count);
}

//! USB subsystem IRQ handler.
void usb_irq_handler() {
	usb_low_irq_handler();
}

//! Starts OUT transfer on a given endpoint.
bool usb_recv(uint8_t num, bool is_init) {
	return usb_recv_int(num, false, is_init);
}

//! Starts IN transfer on a given endpoint.
bool usb_send(uint8_t num, bool is_init) {
	return usb_send_int(num, false, is_init);
}

void usb_call_cb_send(uint8_t num, bool is_sys) {
	if (is_sys) {
		sys_cb_send(num);
	}
	else if (user_cb_send) {
		user_cb_send(num);
	}
	else {
		logger(LOG_LEVEL_ERROR, "No user-defined function for IN memory xfer completion.\n");
	}
}

//! Calls user-defined callback.function for receiving USB data.
//! @return True if function is set and no error has occurred.
void usb_call_cb_recv(uint8_t num, const uint8_t *buf, uint16_t len, bool is_sys) {
	if (is_sys) {
		sys_cb_recv(num, buf, len);
	}
	else if (user_cb_recv) {
		user_cb_recv(num, buf, len);
	}
	else {
		logger(LOG_LEVEL_ERROR, "No user-defined function for USB data receive.\n");
	}
}

//! Calls user-defined callback.function for sending USB data.
//! @return True if function is set and no error has occurred.
bool usb_call_cb_send_data(uint8_t num, uint8_t* buf, uint16_t* len, bool is_sys) {
	if (is_sys) {
		return sys_cb_send_data(num, buf, len);
	}
	else if (user_cb_send) {
		return user_cb_send_data(num, buf, len);
	}
	else {
		logger(LOG_LEVEL_ERROR, "No user-defined function for USB data send.\n");
	}
	
	return false;
}

static bool usb_ctrl_std_in_handler(const tusb_control_request_t *req) {
	switch (req->bRequest) {
	case TUSB_REQ_GET_DESCRIPTOR: {
		switch (req->wValue >> 8u) {
		case TUSB_DESC_DEVICE:
		case TUSB_DESC_CONFIGURATION:
		case TUSB_DESC_STRING:
			ep0_val = req->wValue;
			ep0_len = req->wLength;
			ep0_req = req->bRequest;
			usb_send_int(0u, true, true);
			break;
		default:
			logger(LOG_LEVEL_WARN, "CTRL STD IN GetDescriptor ignored wValue:%04X wIndex:%04X wLength:%u\n",
				req->wValue, req->wIndex, req->wLength);
			return false;
		}
		break;
	}
	default:
		logger(LOG_LEVEL_WARN, "CTRL STD IN ignored bRequest:%0X wValue:%04X wIndex:%4X wLength:%u\n",
			req->bRequest, req->wValue, req->wIndex, req->wLength);
		return false;
	}
	
	return true;
}

static bool usb_ctrl_std_out_handler(const tusb_control_request_t *req) {
	bool result = true;
	
	switch (req->bRequest) {
	case TUSB_REQ_SET_ADDRESS:
		usb_low_set_dev_addr(req->wValue & 0xff);
		usb_send_ack(req->bRequest);
		break;
	case TUSB_REQ_SET_CONFIGURATION:
		usb_low_set_state_configured(true);
		usb_send_ack(req->bRequest);
		break;
	case TUSB_REQ_SET_INTERFACE:									//device only has 1 interface
		usb_send_ack(req->bRequest);
		break;
	default:
		logger(LOG_LEVEL_WARN, "CTRL STD OUT ignored bRequest:%0X wValue:%X wIndex:%X wLength:%u\n",
			req->bRequest, req->wValue, req->wIndex, req->wLength);
		result = false;
	}
	
	return result;
}

bool usb_ctrl_handler(const tusb_control_request_t *req) {
	switch (req->bmRequestType_bit.type) {
	case TUSB_REQ_TYPE_STANDARD:
		return (req->bmRequestType_bit.direction == TUSB_DIR_IN) ? usb_ctrl_std_in_handler(req)
			: usb_ctrl_std_out_handler(req);
	case TUSB_REQ_TYPE_VENDOR:
		if (user_cb_vendor) {
			return user_cb_vendor(req);
		}
		
		logger(LOG_LEVEL_WARN, "USB got SETUP packet for vendor but no user-defined callback.\n");
		break;
	default:
		logger(LOG_LEVEL_WARN, "CTRL ignored bRequestType:%0X bRequest:%0X wValue:%X wIndex:%X wLength:%u.",
			req->bmRequestType, req->bRequest, req->wValue, req->wIndex, req->wLength);
	}
	
	return false;
}
