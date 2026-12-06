# Kaiku

Kaiku is the firmware and web UI maintained in `oh2fxd/kaiku`. The binaries
published by this repository target LilyGo T-TWR Plus 2.1 hardware. Other
board configurations are available in Kconfig.

- Call the released image the Kaiku build. Give the hardware target when
  compatibility matters. Verify the release target by default. Report any
  requested Arctic Tracker compile checks by target.
- Build with ESP-IDF 5.5.x and CMake 3.30 or later. Use the pinned XPowersLib
  checkout in README.md. Verify firmware and web UI with `idf.py build`.
- Treat USB flash, boot, LAN sign-in, and an end-to-end OTA update as separate
  checks. Report which checks were performed on each device.
- When authorized to publish an OTA release, build the LilyGo T-TWR Plus 2.1
  target and upload its matching `Kaiku.bin` and `webapp.bin` to a new
  versioned GitHub release. Compare both downloads with the build before
  advancing `fw/current.json` on `master`. Keep historical release assets.
- Keep API keys, passwords, and access tokens out of code, release notes,
  and command output.
