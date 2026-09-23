#ifndef DS1302_H
#define DS1302_H

#include <stdint.h>

//! Flags for \ref ds1302_command().
typedef enum ds1302_cmd_flags : uint8_t {
	DS1302_CMD_FLAG_START,											//!< Start new command.
	DS1302_CMD_FLAG_NEXT,											//!< There's still next command.
	DS1302_CMD_FLAG_END												//!< End of command; execute it.
} ds1302_cmd_flags_t;

void ds1302_pio0_irq0_handler();

bool ds1302_command(char input, ds1302_cmd_flags_t flag, uint64_t *token);
bool ds1302_command_exec(uint64_t token);
bool ds1302_init(int8_t pin_base);

#endif
