# Mac Monitor Volume

Mac Monitor Volume is an experimental macOS audio proxy for external displays
with DDC/CI-controllable speakers. It makes the normal macOS volume slider,
mute control, and keyboard volume keys available while audio plays through the
monitor.

macOS normally treats HDMI and DisplayPort audio as fixed-volume digital
outputs. This project publishes a controllable virtual output, forwards its
audio to the physical display, and translates macOS volume changes into MCCS
DDC/CI speaker-volume commands.

> [!WARNING]
> This is preview software. It installs a user-space Core Audio HAL driver,
> restarts Core Audio during installation, and uses a private Apple API for DDC
> transport. Review the source and current limitations before installing it.

## How it works

The project has two runtime components:

1. `MacMonitorVolume.driver` publishes an output-only, two-channel virtual Core
   Audio device with native volume and mute controls. It buffers the mixed
   output inside the driver.
2. `MacMonitorVolumeAgent` detects a physical HDMI, DisplayPort, or Thunderbolt
   monitor output, forwards buffered audio to it, and maps native volume changes
   to the monitor's DDC/CI speaker-volume control.

The controlled output inherits the detected display name, such as
`Monitor Name (Controlled)`. Detection does not match on vendor or model names.
The agent does not open an audio input device, so microphone permission is not
required.

## Compatibility

- Apple Silicon Mac
- macOS 13 or later
- Two-channel, 48 kHz HDMI, DisplayPort, or Thunderbolt monitor audio
- A display that implements MCCS speaker volume (`VCP 0x62`)
- DDC/CI enabled in the monitor's on-screen settings

Direct display connections are the most reliable. Some docks, adapters, and
KVMs pass audio but block DDC/CI commands. USB and Bluetooth speakers generally
already expose native macOS volume controls and do not need this project.

## Build

Install Xcode or the Xcode Command Line Tools, then from a source checkout run:

```sh
cd mac-monitor-volume
make
```

Useful non-destructive checks:

```sh
make probe        # Read the monitor's current DDC/CI volume
make probe-write  # Write the same value back as a transport test
```

`make probe-write` does not intentionally change the current volume.

## Install

Close or pause latency-sensitive audio, then run:

```sh
./scripts/setup.sh
```

Choose **Install or update**. The script explains each system change before it
asks for administrator authorization. It builds the source, installs the HAL
bundle and helper, restarts Core Audio, and plays one short macOS sound. It only
reports success after non-silent audio is submitted to the detected physical
monitor output.

If needed, select the output ending in `(Controlled)` from Control Center →
Sound.

## Diagnose or uninstall

Run the same interactive script and choose **Diagnose** or **Uninstall**:

```sh
./scripts/setup.sh
```

You can also uninstall directly:

```sh
./scripts/uninstall.sh
```

The helper restores the physical monitor output when it exits. Uninstall then
removes only Mac Monitor Volume's launch agent, helper, and HAL bundle before
restarting Core Audio.

Runtime diagnostics are written to `/tmp/MacMonitorVolume.log`.

## Current limitations

- The source build is ad-hoc signed and is not a notarized release package.
- The router adds roughly 40–60 ms of buffering latency.
- The virtual device and physical HDMI/DisplayPort device use separate clocks.
  Long sessions can occasionally require a dropped or silent block to
  re-synchronize.
- With multiple compatible displays, audio-device selection and DDC-service
  selection are not yet paired by EDID. The first compatible external DDC
  service may not belong to the selected audio output.
- The DDC transport uses Apple's private `IOAVService` interface and may require
  maintenance after macOS updates.

## Contributing and licensing

See [CONTRIBUTING.md](CONTRIBUTING.md) for development guidance and
[CHANGELOG.md](CHANGELOG.md) for release history.

Original project code is available under the MIT License. The HAL driver is
derived from an Apple sample with its own included license, and the DDC
transport is adapted from MonitorControl. See [LICENSE](LICENSE),
[THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md), and
[Driver/APPLE_SAMPLE_LICENSE.txt](Driver/APPLE_SAMPLE_LICENSE.txt).
