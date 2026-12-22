# USB and iAP2

Before an iPhone sends a single picture, it wants to know that it is connected to a real car. That conversation has five layers.

```mermaid
sequenceDiagram
  participant M as Module
  participant P as iPhone
  participant C as Apple chip in the car
  M->>P: USB vendor request 0x52
  P-->>M: detaches, comes back with the CarPlay configuration
  M->>P: USBMUX: open lockdown
  M->>P: pair (once), then TLS
  M->>P: start com.apple.carkit.service
  Note over M,P: iAP2 begins
  P->>M: certificate? challenge?
  M->>C: sign this challenge
  C-->>M: signature
  M-->>P: certificate and signature
  P-->>M: authentication passed, CarPlay allowed
  M->>P: 0x4301: here is my network address
```

## 1. The USB configuration

The unit's own USB host stack does the low-level work. The stock iPod drivers claim every Apple device, so the module first shuts them down with the kernel's own functions. That lasts until the next restart. Then it sends the vendor request `C0 52 0000 0004`. The phone disconnects and returns with a configuration that has a multiplexer and a network function.

## 2. USBMUX

One pair of bulk pipes carries many connections, each with a TCP-like header. `usbmux.inc` is a tiny TCP for exactly one connection. USB does not lose packets, so it needs no retransmission.

## 3. Lockdown and pairing

Lockdown is the phone's front door, on port 62078. It speaks property lists. The first time, the phone asks "Trust This Computer?" and stores our certificates. The certificates are made on a PC by `tools/setup_key.py`, because the phone's public key has to be signed.

After that, every session uses TLS. The kernel's own OpenSSL, 0.9.8, can only do TLS 1.0. The phone accepts that on this local cable.

## 4. iAP2

The accessory protocol starts inside the service `com.apple.carkit.service`. It has its own link layer with sequence numbers and checksums, and its own messages. The module identifies itself, lists the messages it understands, and answers the authentication with the [car's own chip](mfi-chip.md).

## 5. CarPlay start

When authentication has passed and the user has allowed CarPlay, the module sends message `0x4301`. It contains the module's IPv6 address, the port of the AirPlay receiver and its public key. From here on, everything happens on the [network](network.md).

The message numbers, the order and the identification follow AllPlay's wired link.
