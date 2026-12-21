# ESP-IDF Example

This example can expose a development-only TCP log stream when the SUPLA
insecure debug interface is enabled.

## TCP Log Stream

Enable the option in menuconfig:

```sh
idf.py menuconfig
```

Then select:

```text
Component config -> supla-device -> Supla debug build
Component config -> supla-device -> Enable insecure SUPLA debug interfaces
```

Build and flash the example:

```sh
idf.py build flash monitor
```

The example starts `Supla::Debug::DebugLogTcpServer` on TCP port `7778` when
`SUPLA_INSECURE_DEBUG_INTERFACE` is enabled. Connect to the device IP from the
same network:

```sh
nc <device-ip> 7778
```

Only log lines emitted after the TCP client connects are streamed. This is an
insecure development interface. Do not enable it in production firmware and do
not expose it to untrusted networks.

For SRPC framing problems, enable `CONFIG_SUPLA_INSECURE_SRPC_RAW_LOG=y`
under **Component config → supla-device → Enable insecure raw SRPC traffic
logging** and set the ESP-IDF log level to Verbose
(`CONFIG_LOG_DEFAULT_LEVEL_VERBOSE=y`). The serial log shows decrypted RX and
TX bytes as `SRPC RX Data: [00 11 22 33]` or `SRPC TX Data: [...]`.
TCP can split a frame across several lines. This debug-only option is off by
default and can expose credentials and keys, including through TCP log
streaming if enabled.
