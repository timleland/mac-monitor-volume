# Contributing

Contributions that improve compatibility, reliability, documentation, or test
coverage are welcome.

## Development requirements

- Apple Silicon Mac running macOS 13 or later
- Xcode or the Xcode Command Line Tools
- An HDMI, DisplayPort, or Thunderbolt display with DDC/CI speaker-volume support

Build and validate the project with:

```sh
make clean all
make probe
zsh -n scripts/setup.sh scripts/install.sh scripts/uninstall.sh
```

`make probe` is read-only. `make probe-write` writes the monitor's existing
volume value back unchanged and should only be used when testing DDC transport.

## Pull-request guidance

- Keep monitor detection independent of vendor and model names.
- Preserve the output-only design; the helper must not request microphone
  access.
- Keep privileged filesystem operations limited to the documented
  MacMonitorVolume paths.
- Document behavior changes and new compatibility constraints.
- Test install, upgrade, diagnostics, and uninstall when changing scripts or
  runtime paths.
- Describe the Mac, macOS version, connection type, and display model used for
  hardware testing.

## Private API warning

The Apple Silicon DDC path uses Apple's private `IOAVService` interface. Changes
to that code should be tested against multiple macOS versions and display
connections. Avoid expanding private API use beyond the DDC transport unless a
public alternative is unavailable and the tradeoff is documented.
