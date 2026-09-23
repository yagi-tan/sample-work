# Commands

To send command to DS1302, use UART to send string to Pico in `$<action><operation>[write parameter]\n` format (similar to GPS NMEA sentences). Command codes are case-sensitive.  Write parameter is required only for write operation, ignored when reading. `$` will reset/start new command and `\n` will execute the command.

## Supported action

For RTC registers, action is executed per register, while RAM will use burst mode so that operation will be done to entire 31-byte RAM region all at once.

Parameter value regular expression column is listed only as reference, it's not actually used in validation.

| Code | Description               | Parameter value range                            | Parameter value regex               |
|------|---------------------------|--------------------------------------------------|-------------------------------------|
| `S`  | RTC seconds.              | `0 <= x <= 59`                                   | `[0-5]?[0-9]`                       |
| `M`  | RTC minutes.              | `0 <= x <= 59`                                   | `[0-5]?[0-9]`                       |
| `H`  | RTC hours in 24-hour mode.| `0 <= x <= 23`                                   | `[0-2]?[0-9]`                       |
| `I`  | RTC hours in 12-hour mode.| `1 <= x <= 12` for the hour itself, prefixed with| `(((a|A)|(p|P))(m|M))\s*[0-1]?[0-9]`|
|      |                           | case-insensitive `AM`/`PM`. Whitespace separator |                                     |
|      |                           | is optional.                                     |                                     |
| `d`  | RTC days in month (date). | `1 <= x <= 31`                                   | `[0-3]?[0-9]`                       |
| `m`  | RTC months.               | `1 <= x <= 12`                                   | `[0-1]?[0-9]`                       |
| `u`  | RTC days of week.         | `1 <= x <= 7`. 1 = Sunday.                       | `[1-7]`                             |
| `y`  | RTC years.                | `0 <= x <= 99`                                   | `[0-9]{1,2}`                        |
| `R`  | RAM raw data.             | Base64-encoded data. The data length itself must | `[a-zA-Z0-9+/=]{1,42}`              |
|      |                           | be <= 31 bytes.                                  |                                     |

## Supported operation

For read operation from RTC registers, Pico RTC will also get set to value read from DS1302, before Pico date/time gets printed in `<4-digit year><2-digit month><2-digit day>-<2-digit 24-hour><2-digit minute><2-digit second> <short name day of week>` format. The date/time may be invalid while Pico RTC is not fully set with RTC register values.

For read operation from RAM, data is printed in Base64 format.

| Code | Description |
|------|-------------|
| `r`  | Read.       |
| `w`  | Write.      |

## Samples

Read RTC secs = `$Sr\n`
Read RTC mins = `$Mr\n`
Read RAM = `$Rr\n`
Write `hello world` RAM = `$RwaGVsbG8gd29ybGQ=\n`