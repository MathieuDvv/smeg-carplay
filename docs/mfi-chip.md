# The authentication chip

An accessory proves that it is allowed to talk to an iPhone with a chip from Apple. The SMEG+ was built with iPod support, so it has one. This module uses that genuine chip to sign. It contains no copied certificate and no key, and it does not try to get around the check.

## Where it is

The chip is a 2.0C authentication coprocessor on the bus `/i2c1`, at 7-bit address `0x10`. The module sets the bus to 43 kHz, like the original application.

| Register | Use |
| --- | --- |
| `0x00`–`0x05` | Version, protocol |
| `0x10` | Control and status |
| `0x11`, `0x12` | Length of the signature, signature |
| `0x20`, `0x21` | Length of the challenge, challenge |
| `0x30`, `0x31`… | Length of the certificate, certificate in pages of 128 bytes |

## Signing

1. Write the length and the 20-byte challenge.
2. Write 1 to the control register.
3. Read the status until it reports a finished signature.
4. Read the length, then the signature.

The certificate is read once at the start, because reading it takes a few seconds.

## Things that cost us days

- **Wait 100 ticks (0.2 s) after every write.** Without the pause the chip does not answer.
- **An acknowledge is not an answer.** An idle bus reads as `0xFF`, and the transfer still counts as successful.
- **Use two transfers**: write the register number, then do a plain read. A combined read does not select a register.
- **Never read exactly two bytes.** The bus controller hangs. The module reads four and uses two.
- **Stay in the documented registers.** Exploring beyond them restarted the whole head unit.
- **The stock driver retries forever** when nobody answers. Every transfer therefore runs in a worker task with a time limit. If one does not come back, the module marks the bus as stuck and leaves it alone. Switching the car fully off clears it.
- **The chip needs no reset** when the original application has been running. The reset goes through the front-panel processor, and the module does not send it.
