# Release checklist

Complete and review each item before publishing a release.

## Source

- [ ] Update the version in `Driver/Info.plist`, `scripts/setup.sh`,
      `scripts/install.sh`, and `CHANGELOG.md`.
- [ ] Run `make clean all` with no compiler, plist, or signing errors.
- [ ] Run `zsh -n scripts/setup.sh scripts/install.sh scripts/uninstall.sh`.
- [ ] Confirm the repository contains no generated `build/` directory,
      credentials, signing certificates, or notarization profiles.
- [ ] Review third-party notices and licenses for any newly incorporated code.

## Hardware testing

- [ ] Test a clean install, upgrade, diagnosis, and uninstall.
- [ ] Confirm the installer reports a successful non-silent audio-route test.
- [ ] Confirm the native slider, keyboard volume keys, and mute behavior.
- [ ] Test at least one direct HDMI display.
- [ ] Test at least one direct USB-C/DisplayPort display.
- [ ] Test a monitor without standard MCCS mute support.
- [ ] Test failure messages with DDC/CI disabled and through a DDC-blocking dock.
- [ ] Verify that uninstall restores the physical monitor output.

## Signed package

- [ ] Replace ad-hoc signatures with Developer ID Application signatures.
- [ ] Build a Developer ID Installer-signed package containing the HAL driver,
      helper, launch-agent configuration, and uninstall support.
- [ ] Enable hardened runtime where compatible with the HAL and DDC transport.
- [ ] Submit the package for Apple notarization and staple the ticket.
- [ ] Verify the package with `spctl -a -vv -t install` on a clean Mac.
- [ ] Produce and verify a SHA-256 checksum.

## Publication

- [ ] Create release notes from `CHANGELOG.md`.
- [ ] Attach the signed package and checksum to the release.
- [ ] Verify any hosted installer URLs before documenting them.
- [ ] Set the hosted script's `MAC_MONITOR_VOLUME_RELEASE_URL` environment or
      replace the empty source default with the final release-download URL.
- [ ] Re-test installation through the exact public command.
- [ ] Review the latency, multiple-display, and private-API limitations before
      labeling the release stable.
