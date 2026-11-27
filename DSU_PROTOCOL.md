# Cemuhook DSU Protocol Reference

This document records protocol version `1001` of the Cemuhook/DSU controller
protocol.

Source: <https://v1993.github.io/cemuhook-protocol/>  
Source repository: <https://github.com/v1993/cemuhook-protocol>

The protocol is an UDP-based mechanism through which a server publishes gamepad
inputs, motion data, and controller information to Cemuhook or another DSU
client. The conventional listening port is `26760`.

## 1. Transport and packet layout

### General rules

- Transport: UDP.
- Conventional server address: `localhost`.
- Conventional server port: `26760`.
- One server should expose all available controllers rather than starting a
  separate server per controller.
- Multi-byte numbers are little-endian.
- The same 32-bit message-type values are used for requests and responses.
- Controller slots are numbered from zero and DSU normally supports at most
  four slots.
- A server should use a stable identifier during one execution. It may choose
  a random identifier at startup.

Every DSU packet consists of:

| Part | Size |
|---|---:|
| Packet header | 16 bytes |
| Message type | 4 bytes |
| Message payload | Variable |

The message type is physically at byte 16 but is included in the packet's
declared payload length. In the message-specific sections below, payload offset
zero is the first byte after the 20-byte header-and-type prefix.

## 2. Header

| Offset | Size | Type | Field |
|---:|---:|---|---|
| 0 | 4 | ASCII string | Magic: `DSUS` for a server-to-client packet, `DSUC` for a client-to-server packet. |
| 4 | 2 | Unsigned 16-bit | Protocol version. The known version is `1001`. |
| 6 | 2 | Unsigned 16-bit | Number of bytes after the 16-byte header, including the 4-byte message type. Ignore undersized packets and truncate oversized packet data to this length. |
| 8 | 4 | Unsigned 32-bit | CRC32 of the packet with this four-byte field set to zero. |
| 12 | 4 | Unsigned 32-bit | Sender identifier. This should remain constant for the lifetime of that sender. |
| 16 | 4 | Unsigned 32-bit | Message type. |

### CRC32 behavior

Calculate CRC32 over the whole packet while bytes 8 through 11 contain zero.
The resulting checksum is then written into the CRC field in little-endian
byte order.

## 3. Message types

| Value | Message |
|---|---|
| `0x100000` | Protocol version information |
| `0x100001` | Connected-controller information |
| `0x100002` | Controller input and motion data |
| `0x110001` | Controller motor information (unofficial extension) |
| `0x110002` | Set controller motor rumble (unofficial extension) |

## 4. Shared controller information

Controller-information and controller-data responses begin with this 11-byte
structure:

| Payload offset | Size | Type | Field |
|---:|---:|---|---|
| 0 | 1 | Unsigned 8-bit | Controller slot, copied from the corresponding request. |
| 1 | 1 | Unsigned 8-bit | Slot state: `0` not connected, `1` reserved, `2` connected. |
| 2 | 1 | Unsigned 8-bit | Device model: `0` not applicable, `1` no or partial gyro, `2` full gyro, `3` defined but should not be used. |
| 3 | 1 | Unsigned 8-bit | Connection: `0` not applicable, `1` USB, `2` Bluetooth. |
| 4 | 6 | Unsigned 48-bit | Controller MAC address, used to identify the same device across runs. Fill with zero when not applicable. |
| 10 | 1 | Unsigned 8-bit | Battery status. |

### Battery status values

| Value | Meaning |
|---:|---|
| `0x00` | Not applicable |
| `0x01` | Dying |
| `0x02` | Low |
| `0x03` | Medium |
| `0x04` | High |
| `0x05` | Full or almost full |
| `0xEE` | Charging |
| `0xEF` | Fully charged |

## 5. Protocol version information (`0x100000`)

This request has no payload and asks the server for its highest supported
protocol version.

### Request payload

None.

### Response payload

| Payload offset | Size | Type | Field |
|---:|---:|---|---|
| 0 | 2 | Unsigned 16-bit | Highest protocol version supported by the server. |

## 6. Connected-controller information (`0x100001`)

A request contains one to four slot numbers. A separate response should be sent
for every requested slot. A server should report every controller it exposes.

### Request payload

| Payload offset | Size | Type | Field |
|---:|---:|---|---|
| 0 | 4 | Signed 32-bit | Number of slots to report. The value is less than five. |
| 4 | 1 to 4 | Unsigned 8-bit array | Requested slot numbers. The array length is specified by the preceding count, and each slot is less than four. |

### Response payload

| Payload offset | Size | Type | Field |
|---:|---:|---|---|
| 0 | 11 | Shared controller information | Controller information for the requested slot. |
| 11 | 1 | Byte | Reserved zero byte. |

The response payload is 12 bytes. For a disconnected port, the 12 payload bytes
may all be zero.

## 7. Controller input and motion data (`0x100002`)

Receiving this message means the client wants the server to send controller
data. There is no immediate one-shot acknowledgment. Instead, the server
should begin or continue streaming packets to that client's endpoint.

Because a client may disappear without notification, the server should:

- Track a subscription timestamp.
- Refresh the timestamp when a request is received.
- Stop streaming after a timeout, commonly about five seconds.
- Ignore subscriptions for controllers that are not connected.

### Request payload

| Payload offset | Size | Type | Field |
|---:|---:|---|---|
| 0 | 1 | Unsigned 8-bit bitmask | Registration mode: bit 0 selects a slot, bit 1 selects a MAC address, and `0` subscribes to all controllers. |
| 1 | 1 | Unsigned 8-bit | Slot to subscribe to when slot-based registration is selected. |
| 2 | 6 | Unsigned 48-bit | MAC address to subscribe to when MAC-based registration is selected. |

### Response size

The controller-data response has an 80-byte payload. Its total packet size is
100 bytes: 16-byte header, 4-byte message type, and 80-byte payload.

### Response payload

| Payload offset | Size | Type | Field |
|---:|---:|---|---|
| 0 | 11 | Shared controller information | Controller identity and status. |
| 11 | 1 | Unsigned 8-bit | Controller connected: `1` yes, `0` no. |
| 12 | 4 | Unsigned 32-bit | Per-client packet counter. |
| 16 | 1 | Bitmask | D-pad left, d-pad down, d-pad right, d-pad up, Options, R3, L3, Share. |
| 17 | 1 | Bitmask | Y, B, A, X, R1, L1, R2, L2. |
| 18 | 1 | Unsigned 8-bit | Home button, `0` or `1`. |
| 19 | 1 | Unsigned 8-bit | Touch-button state, `0` or `1`. |
| 20 | 1 | Unsigned 8-bit | Left-stick X, positive to the right. |
| 21 | 1 | Unsigned 8-bit | Left-stick Y, positive upward. |
| 22 | 1 | Unsigned 8-bit | Right-stick X, positive to the right. |
| 23 | 1 | Unsigned 8-bit | Right-stick Y, positive upward. |
| 24 | 1 | Unsigned 8-bit | Analog d-pad left. |
| 25 | 1 | Unsigned 8-bit | Analog d-pad down. |
| 26 | 1 | Unsigned 8-bit | Analog d-pad right. |
| 27 | 1 | Unsigned 8-bit | Analog d-pad up. |
| 28 | 1 | Unsigned 8-bit | Analog Y. |
| 29 | 1 | Unsigned 8-bit | Analog B. |
| 30 | 1 | Unsigned 8-bit | Analog A. |
| 31 | 1 | Unsigned 8-bit | Analog X. |
| 32 | 1 | Unsigned 8-bit | Analog R1. |
| 33 | 1 | Unsigned 8-bit | Analog L1. |
| 34 | 1 | Unsigned 8-bit | Analog R2. |
| 35 | 1 | Unsigned 8-bit | Analog L2. |
| 36 | 6 | Touch structure | First touch. |
| 42 | 6 | Touch structure | Second touch. |
| 48 | 8 | Unsigned 64-bit | Motion timestamp in microseconds. Update it when accelerometer data changes, not for gyroscope-only changes. |
| 56 | 4 | IEEE-754 float | Accelerometer X, in g. |
| 60 | 4 | IEEE-754 float | Accelerometer Y, in g. |
| 64 | 4 | IEEE-754 float | Accelerometer Z, in g. |
| 68 | 4 | IEEE-754 float | Gyroscope pitch, in degrees per second. |
| 72 | 4 | IEEE-754 float | Gyroscope yaw, in degrees per second. |
| 76 | 4 | IEEE-754 float | Gyroscope roll, in degrees per second. |

### Button bit order

Each button bitmask is listed in descending significance order. For example,
byte offset 16 maps its bits to the listed controls as follows:

| Bit value | Offset 16 | Offset 17 |
|---:|---|---|
| `0x80` | D-pad left | Y |
| `0x40` | D-pad down | B |
| `0x20` | D-pad right | A |
| `0x10` | D-pad up | X |
| `0x08` | Options | R1 |
| `0x04` | R3 | L1 |
| `0x02` | L3 | R2 |
| `0x01` | Share | L2 |

### Analog ranges and units

- Stick axes use the full unsigned 8-bit range, `0` through `255`.
- Neutral stick position is `128`.
- Left and right stick X increase to the right.
- Left and right stick Y increase upward.
- Analog buttons use `0` through `255`.
- A digital button represented as an analog value should use `0` when released
  and `255` when pressed.
- Acceleration is expressed in g, where `1 g` is approximately `9.8 m/s²`.
- Gyroscope velocity is expressed in degrees per second.
- Touch coordinates use the unsigned 16-bit range `0` through `65535`.
- X increases rightward and Y increases downward.
- Inactive touches should use active state `0`; their identifier and coordinates
  should be zero.

## 8. Touch data structure

The controller-data response contains two touch records at payload offsets
`36` and `42`. Each record uses this six-byte layout:

| Offset within touch | Size | Type | Field |
|---:|---:|---|---|
| 0 | 1 | Unsigned 8-bit | Touch active: `1` active, `0` inactive. |
| 1 | 1 | Unsigned 8-bit | Touch identifier. Keep it unchanged for one continuous contact. |
| 2 | 2 | Unsigned 16-bit, little-endian | Touch X coordinate from `0` at the left edge to `65535` at the right edge. |
| 4 | 2 | Unsigned 16-bit, little-endian | Touch Y coordinate from `0` at the top edge to `65535` at the bottom edge. |

The implementation supports up to two simultaneous contacts. The touch-button
state at payload offset `19` is `1` when at least one touch record is active
and `0` otherwise. When a finger or contact leaves, the corresponding record
becomes inactive. The record order is implementation-defined, while the touch
identifier must remain unchanged for one continuous contact.

## 9. Controller motor information (`0x110001`, unofficial)

This extension queries the number of rumble motors on selected controllers.

### Request payload

| Payload offset | Size | Type | Field |
|---:|---:|---|---|
| 0 | 8 | Controller selector | Same selection structure as the controller-data request. |

### Response payload

| Payload offset | Size | Type | Field |
|---:|---:|---|---|
| 0 | 11 | Shared controller information | Controller identity and status. |
| 11 | 1 | Unsigned 8-bit | Motor count. Common values are `0` for no rumble, `1` for one motor, and `2` for left/right motors. |

## 10. Set controller motor rumble (`0x110002`, unofficial)

This extension has a request only. It sets the intensity of one identified
controller motor.

### Request payload

| Payload offset | Size | Type | Field |
|---:|---:|---|---|
| 0 | 8 | Controller selector | Same selection structure as the controller-data request. |
| 8 | 1 | Unsigned 8-bit | Motor identifier, from `0` through `motor count - 1`. |
| 9 | 1 | Unsigned 8-bit | Vibration intensity from `0` to `255`. `0` means stopped. |

### Reliability and timeout guidance

UDP delivery is not guaranteed, so a client should resend the complete desired
rumble state, including zero intensity, approximately two to ten times per
second.

A server should reset motor intensity to zero when no rumble update has arrived
for a prolonged interval. The controller subscription timeout is a suitable
fallback, with about five seconds suggested, so a client that disconnects
unexpectedly cannot leave a controller vibrating indefinitely.