# Changelog

All notable changes to Mac Monitor Volume are documented here.

The project uses semantic versioning while the public interfaces stabilize.

## 0.4.3 - 2026-07-16

- Publish an output-only virtual Core Audio device without microphone access.
- Forward audio through a registered Core Audio custom property.
- Detect HDMI, DisplayPort, and Thunderbolt monitor outputs without vendor or
  model matching.
- Name the virtual output after the detected display with a `(Controlled)`
  suffix.
- Scale volume using the monitor's reported MCCS maximum.
- Fall back to volume-zero muting when a monitor does not implement standard
  MCCS mute values.
- Verify installation with a non-silent end-to-end audio-routing test.
- Add interactive install, diagnostics, and uninstall workflows.

## Earlier prototypes

Versions before 0.4.3 were development experiments used to validate Core Audio
routing and DDC/CI control. They are not recommended for installation.
