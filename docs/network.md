# Network

CarPlay is a network protocol, also over a cable. The phone offers an Ethernet adapter inside its USB configuration, called CDC-NCM.

## The link

NCM packs several Ethernet frames into one USB transfer. `ncm.inc` does what Linux does with such an adapter: read the parameters, set the sizes, choose the alternate setting that has pipes, and read.

Two rules came from the real unit:

- The stock USB driver locked up with several reads waiting at once. There is only **one read in flight**, with two alternating buffers, so that one fills while the other is taken apart.
- An empty read is normal: it happens when the phone has nothing to say. Only a long series of empty reads that return *at once* means that the connection is dead.

## IPv6 and Bonjour

lwIP runs without an operating system layer, called from one task every 20 ms or as soon as data arrives. Both sides use link-local IPv6 addresses, so there is nothing to configure.

The module announces itself as `_airplay._tcp` over multicast DNS and looks for the phone's `_carplay-ctrl` service. It then sends that service a small HTTP request, `GET /ctrl-int/1/connect`, which asks the phone to connect to the car.

## Ports

| Port | Use |
| --- | --- |
| TCP 7000 | AirPlay control |
| TCP 7001 | Events from the car: touch and keys |
| TCP 7002 | Video |
| UDP 7010 | Time |
| UDP 7011, 7012 | Sound, sound control |
| UDP 7013 | Keep-alive |

## The network loop

One task does all of this: receive, run lwIP, send touch and microphone data. It may never wait for something slow. When the video decoder is busy, the loop keeps the picture, does not open the TCP window further, and carries on. The phone then sends less, and music and touch stay smooth.
