# SupLAN ESP-NOW button for two ESP32-C6 boards

The same firmware runs on both boards. A is a single-click Source. B is the
always-on Destination and logs the local action it executed. The example uses
the SDK SupLAN runtime, LOCAL association, ACTION ACL and protected Action
Trigger. It runs on ESP-NOW channel 6 with a 250-byte datagram limit.

On ESP32-C6-DevKitC-1 v1.2, the firmware uses the addressable RGB LED on GPIO8.
After role setup, B is green and A is red while awake. A switches the RGB LED
off before deep sleep. A board without a configured role keeps the LED off.
The button input on A can use GPIO3.

The example ends at the local receiver. It does not register a SUPLA proxy
subdevice or use Cloud, a Wi-Fi access point or an IP connection.

## Build and flash

Use ESP-IDF 6.0.2 with the esp32c6 toolchain. This profile uses 4 MB flash.
The default console is native USB Serial/JTAG. For a USB-to-UART bridge
such as CP2102N, use the UART0 console option below. Check the exact board
pinout and flash capacity before flashing.

From the repository root, after activating ESP-IDF:

```bash
project=extras/examples/suplan_espnow_button
work=$(mktemp -d /tmp/codex/suplan-espnow.XXXXXX)
idf.py -C "$project" -B "$work/build" -D "SDKCONFIG=$work/sdkconfig" build
ls -l /dev/serial/by-id/
```

For UART0 use a fresh build directory and config:

```bash
work=$(mktemp -d /tmp/codex/suplan-espnow-uart.XXXXXX)
idf.py -C "$project" -B "$work/build" -D "SDKCONFIG=$work/sdkconfig" \
  -D SUPLAN_ESPNOW_UART_CONSOLE=ON build
```

Label the boards A and B. Identify the ports by plugging in one board at a time
if needed. Use each adapter's complete `/dev/serial/by-id/` path for flash
and monitor. It follows the adapter's serial number across changes to
`ttyUSBx` numbering. When using the UART0 build, keep
`-D SUPLAN_ESPNOW_UART_CONSOLE=ON` on the flash and monitor commands.

```bash
port_a=/dev/serial/by-id/REPLACE_WITH_BOARD_A
port_b=/dev/serial/by-id/REPLACE_WITH_BOARD_B
idf.py -C "$project" -B "$work/build" -D "SDKCONFIG=$work/sdkconfig" -p "$port_a" flash
idf.py -C "$project" -B "$work/build" -D "SDKCONFIG=$work/sdkconfig" -p "$port_b" flash
```

Run the monitor for each port in a separate terminal. Use the same project and
build paths in both terminals. ESP-IDF monitor exits with Ctrl+].

```bash
idf.py -C "$project" -B "$work/build" -D "SDKCONFIG=$work/sdkconfig" -p "$port_a" monitor
idf.py -C "$project" -B "$work/build" -D "SDKCONFIG=$work/sdkconfig" -p "$port_b" monitor
```

## Radio and SupLAN smoke

Generate a fresh 32-byte test secret with `python3 -c 'import secrets;
print(secrets.token_hex(32))'`. Enter the same value over USB on both boards.
Keep the value out of shared logs. Commands terminate with Enter. The firmware
reports the role and pin without printing the secret.

- A: `setup a GPIO SECRET_HEX`. Substitute a free non-strapping RTC-capable
  pin exposed on your board. The supported ESP32-C6 RTC GPIO range is 0–7.
- B: `setup b 0 SECRET_HEX`. The receiver ignores the pin value.
- Send `probe` on A. Expect `RADIO_PROBE` on B and `RADIO_REPLY` on A.
  The reply is a unicast ESP-NOW packet.

## Pair over ESP-NOW

1. Enter `pair` on B and then on A within 20 seconds. Each board should report
   `LOCAL_READY` with the same authority ID and resource ID 65536.
2. Enter `click` on A. A should report `ACTION_ACK result=3` and B should
   report one `ACTION_APPLIED single_click`. An ESP-NOW send return value is
   insufficient evidence of application delivery.
3. For the wrong-secret case, reset the pairing on both boards, set different
   secrets, then open both windows. Neither should report `LOCAL_READY`.
   A stored or pending relation blocks setup changes. Use `reset-pairing` to
   clear that record before changing a secret. When testing with the B window
   closed, A's window should time out with neither board ready.

`status` shows whether the record is empty (0), pending (1) or ready (2),
and reports the current boot's action and retry counters. `reset-pairing`
deletes only this example's relation and Source root, retains the USB setup
and reboots. If the Source has a pending commit after a reset, enter `pair`
again. Reopen B's pairing window if it has not committed the relation yet.
B also handles the same commit after it has already saved the relation.

## Deep sleep and reboot

Wire A's selected pin to a normally open switch to GND. The firmware enables
the internal pull-up and keeps it active in deep sleep through the EXT1 pin
hold. Once paired, send `sleep` on A. On later power-on boots, A offers a
five-second service window and then arms sleep automatically. Send `stay-awake`
during that window to continue using the USB console. B stays awake.

- Power-cycle both boards. Wait for A to enter sleep, then press and release
  the switch. Confirm B reports the action and the **same** authority/resource.
- Record 30 press/release cycles. The receiver should report 30 actions. Hold
  a press beyond the send window and verify it produces one action and that a
  later release and new press work.
- Switch B off, press A, and wait longer than the action send window. A should
  return to sleep. Turn B on and check the next click succeeds with no delayed
  action from the missed click.

A reports milliseconds from enqueue to SupLAN ACK. Two separate UART clocks
cannot measure end-to-end time from GPIO edge to receiver reaction. Native
USB may disconnect while A sleeps. B's log is the measurement point for action
delivery. Current draw of a USB-powered dev board includes the board's
regulator, LEDs and other peripherals.

## Optional packet loss tests

Build B with `-D SUPLAN_ESPNOW_FAULT_INJECTION=ON` in a fresh build directory.
The following commands only exist in that build.

- Run `reset-pairing` on both boards, then enter `drop-pair-ack` on B.
  Open both pairing windows. B drops its first confirmation after saving the
  relation, and the Source should finish pairing after retrying the commit.
- Enter `drop-action-ack` on B before a click or GPIO wake. Verify B logs one
  `ACTION_APPLIED` and A receives an ACK after retransmission.

## Measure startup with reduced logging

Use a fresh build/config and add `-D SUPLAN_ESPNOW_QUIET_BOOT=ON` to the build
and flash commands for A. This silences the second-stage bootloader, leaves
warnings enabled and enables INFO for the example's `button` tag. The ROM
`rst:0x5 (SLEEP_WAKEUP)` line remains the reference for the UART timing.
`APP_START` marks entry into the application, `ACTION_QUEUED` marks the start of
delivery, and `ACTION_APPLIED` on B marks execution. Use timestamps from the
same host to compare A and B. Keep the same baud and log collector across
runs. Exact GPIO-edge latency requires a physical measurement.

Add `-D SUPLAN_ESPNOW_QIO=ON` in a separate build to test quad flash on a
compatible board. ESP-IDF still flash-programs the bootloader with a DIO
header. The second-stage bootloader switches to quad mode. Add
`-D SUPLAN_ESPNOW_FAST_WAKE=ON` in a separate lab build to measure the
effect of skipping image verification on deep sleep wake. This last option
trades wake latency for firmware integrity checks and should stay off
for normal builds. Keep the ROM wake marker and the same measurement
sequence across the variants.

## Hardware results

Two ESP32-C6-DevKitC-1 v1.2 boards, ESP-IDF 6.0.2, UART at 115200.
Latency is measured from the ROM sleep-wakeup line on A to the
`ACTION_APPLIED` line on B, using timestamps from the same host.

| Source build | Delivered clicks | Median | Range |
| --- | ---: | ---: | ---: |
| DIO with boot logs | 37 | 592 ms | 576–602 ms |
| DIO with quiet boot | 11 | 340 ms | 318–345 ms |
| Quiet boot and QIO | 23 | 335 ms | 312–344 ms |
| Quiet boot, QIO and laboratory fast wake, with wake-cause fallback | 55 | 165 ms | 143–169 ms |

Every delivered click after deep sleep performed LOCATE and set up a new
session. The last series ran without retransmissions or timeouts. Two long
presses each delivered one action, and releasing the button rearmed sleep.
The preceding fast-wake build missed one action because the ROM reported a
deep sleep wake and the application did not see EXT1. This example now falls
back to the retained button-armed flag on a deep sleep reset if the SDK
reports an undefined wake cause. The fallback did not trigger in the final
hardware series. Reset recovery from NVS and one-shot loss of both the pairing
confirmation and the action ACK were verified separately on hardware.

## Pairing implementation boundary

Pairing is local to this test example, with its own `SP` versioned datagrams
outside the normal SupLAN parser. It has four messages: Request, Challenge,
Commit and Stored. Both station MACs and fresh nonces bind the exchange.
The responder nonce identifies this pairing. The first eight bytes of the
Source nonce identify the LOCAL authority in this one-peer example.

HMAC authenticates the request, challenge and confirmation. The commit
encrypts the SDK-derived peer key with AES-CCM under a separate key derived
from the random installation secret and the complete transcript. The
Source root stays on A. Both boards derive a separate `K_pair` for future
ownership operations. This example retains its test credentials in ordinary
NVS and supports one paired peer, one grant and no ownership transfer.
The normal SupLAN session and Action Trigger wire are unchanged.

The byte-level provisioning tests are part of `suplandirectionaltests` in
`extras/test`. Radio, USB console and GPIO/deep-sleep acceptance require the
two boards.
