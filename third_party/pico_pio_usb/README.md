# Pico-PIO-USB

sekigon-gonnoc's Pico-PIO-USB 0.7.3 (<https://github.com/sekigon-gonnoc/Pico-PIO-USB>, commit
`b186e36`, license in `LICENSE.txt`), under TinyUSB's own driver for it. It runs the USB gamepads on
the PIO-USB port (`MITE_PIO_USB`, see `docs/llm/peripherals.md`).

Only the host's files are kept: the ones in `src/` except `pio_usb_device.c` and the generated
`.pio.h` headers. Changes, marked `NESmite` in the source where they add code:

* **RAM:** one root port, 16 endpoints (was 32) and one `pio_usb_device` entry
  (`pio_usb_configuration.h`). The endpoints share one buffer for the packet being sent, encoded by
  `pio_usb_ll_prepare_tx_data()` just before it goes out, rather than each holding its own from the
  time it's queued. `pio_usb_get_in_data()` and `pio_usb_set_out_data()`, which used those buffers,
  are gone (TinyUSB doesn't call them).
* **Optimization:** `pio_usb_host.c` lost its `#pragma GCC optimize("-O3")`, which fully unrolled
  loops over the endpoints. `pio_usb.c` keeps its own, as the receive loop must send the handshake
  within a few bit times of the packet's end, but `pio_usb_ll_encode_tx_data()` has
  `#pragma GCC unroll 1` and `noclone`, as `-O3` fully unrolled it and made a copy of it per
  constant argument.
* **No floating point**, which the RP2040 firmware doesn't link: the PIO clock dividers come from
  `pio_usb_clkdiv8()` (`sdk_compat.h`), in `pio_usb_host.c`, `usb_tx.pio` and `usb_rx.pio`.
* **No alarm pool**, which pulled in `malloc` and newlib's stdio: the caller runs
  `pio_usb_host_frame()` every 1 ms. `pio_usb_host_stop()` and `pio_usb_host_restart()` went with
  it.
* **`pio_usb_host_set_poll_interval()`**, new: polls a device's interrupt IN endpoints at a set
  interval rather than their `bInterval`. It's declared in `pio_usb.h`, as `pio_usb_ll.h` doesn't
  compile as C++.
* **Receive overflow:** a packet that never ended (noise on the line) made
  `pio_usb_bus_receive_packet_and_handshake()`'s `int16_t` index wrap around and write the 32 KiB
  before its buffer. It now gives up once the buffer is full, sized for the largest packet (was 128
  bytes), as the frame IRQ waits meanwhile. A device sending longer packets, against the standard,
  now fails rather than having them cut short.
* **DMA channel:** `pio_usb_bus_init()` no longer claims `tx_ch`, which the caller claims and keeps.
  Releasing it for the library to claim left a gap in which the other core, starting composite
  video, took it, and the library's claim panicked.
* **Races with the frame IRQ:** `pio_usb_host_send_setup()` and `pio_usb_host_endpoint_transfer()`
  check `has_transfer` before editing the endpoint, `pio_usb_host_endpoint_close()` clears it, and
  `pio_usb_ll_transfer_start()` sets it last, after a compiler barrier.
