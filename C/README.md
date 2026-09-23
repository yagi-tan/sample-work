Folders with `bmp280_pio_*` names are implementations for communication between Raspberry Pi Pico and BMP280 temperature+pressure sensor chip through I2C or SPI interface. It's written for the purpose of learning embedded programming, thus here it uses Pico PIO instead of simpler I2C/SPI onboard pins/function (both ways are done, but only the former is put here).

# [bmp280_pio_i2c](./bmp280_pio_i2c)

I2C-based interface for Pico and BMP280 sensor. Refer to [original example](https://github.com/raspberrypi/pico-examples/tree/master/pio/i2c) for comparison.

# [bmp280_pio_spi](./bmp280_pio_spi)

4-wire SPI-based interface for Pico and BMP280 sensor. Refer to [original example](https://github.com/raspberrypi/pico-examples/tree/master/pio/spi) for comparison.

# [ds1302_freertos](./ds1302_freertos)

Pico and DS1302 RTC interface running on FreeRTOS. Read/write command is sent through UART, same with output.

# [logic_analyser](./logic_analyser)

Function to sample GPIO pin(s) and record their result to be sent to user later, currently via UART with USB is in progress. Refer to [original example](https://github.com/raspberrypi/pico-examples/tree/master/pio/logic_analyser/logic_analyser.c) for comparison, mostly restructure to make setup (multiple pin groups with different data rate) and transport (data format during transfer) easier.

# [midi_player_device](./midi_player_device)

PWM-based MIDI player, device part. Depends on [usb_base_pico](./usb_base_pico). It currently supports up to 4 MIDI channels, same count as state machines for single Pico PIO block so that all channels can be started at the same time (API to do that across multiple blocks is not available for RP2040). No sync between channels yet (need to add sync points within tone data), which means tone will drift apart over time when there's difference in tone count between channels. It accepts tone data from [midi_player_host](../C++/midi_player_host) via USB. It'll need passive buzzer to generate sound; see [buzzer_pcb](./midi_player_device/buzzer_pcb) folder for example schematic/PCB.

# [rpi4_poweroff](./rpi4_poweroff)

Simple program to power-off Raspberry Pi 4 by monitoring specific pin activation using [libgpiod](https://git.kernel.org/pub/scm/libs/libgpiod/libgpiod.git). Power-off is initiated by press-and-hold push button, connected to pin and 3.3V source, for more than 3 seconds.

# [usb_base_pico](./usb_base_pico)

Base code to support USB operations on Pico. Relies on [TinyUSB](https://github.com/hathach/tinyusb) for USB-related struct/enum definitions. It's written for the purpose of learning USB protocol by controlling low-level Pico registers instead of simply using TinyUSB. Code is structured so that TinyUSB can be used anyway later as another backend.

# [usb_host_low](./usb_host_low)

Linux v6.1.66 kernel module (LKM) that is supposed to interact with logic analyser above. It provides character device files as data source to be read (one for each logic analyser channel) and sysfs attributes as control interface (set number of channels, each channel configuration). Based on [USB module sample](https://git.kernel.org/pub/scm/linux/kernel/git/stable/linux.git/tree/drivers/usb/usb-skeleton.c?h=v6.1.66) for USB parts, and [LKM programming guide](https://sysprog21.github.io/lkmpg/) for sysfs and character device file usage.

# [utilities](./utilities)

Due to mistake in preparing the hardware, the UART part of UART-to-USB adapter is actually serial UART instead of TTL while the Pico UART pins expect the latter, resulting in unusable first bit for each byte. `send_*` functions are used to deal with this.