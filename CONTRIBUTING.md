# Contributing

craftcore is shared by every Hardcraft device, so a change here is a change to all of them.

- **New work in Rust.** A new board, a new feature or a new library goes under [rust/](rust). The C code takes
  fixes, and what its boards need to keep working.
- **Original work only**, written by you or by your AI assistant: no vendor code, no copied documents, no code from
  other projects, also not converted. Facts in your own words, sources named as references.
- **Say what was tested and on what.** A change to the links, the update path or the bootloader names the board it ran
  on and the device firmware it ran in. A change that could not be run is marked so.
- **Keep the device interface small.** The `Platform` and `Device` traits of [rust/craftcore](rust/craftcore) are all
  a Rust device sees, [common/craft.h](common/craft.h) all a C one does. A
  device-specific need belongs in the device's repository.
- **Nothing that changes the adapter itself over the TCP socket.** Wi-Fi settings and firmware go over USB or a paired
  Bluetooth link only, until images are signed.
- Every source file starts with an SPDX licence identifier.
