# Mac Monitor Volume

Use the normal macOS volume slider, mute control, and keyboard volume keys with
compatible external monitor speakers.

macOS usually treats HDMI and DisplayPort audio as fixed-volume output. Mac
Monitor Volume adds a new audio output named after your monitor with
`(Controlled)` at the end.

Read the [step-by-step guide on timleland.com](https://timleland.com/use-macos-volume-slider-with-external-monitor-speakers/)
or follow the instructions below.

An [older guide](https://timleland.com/how-to-control-macbook-volume-when-connected-to-external-display/)
recommended MonitorControl, which is a mature choice if you also want features
such as display brightness control. Mac Monitor Volume is a better fit if you
only want your monitor speakers to work with the volume controls already built
into macOS, without a separate menu bar app.

> [!WARNING]
> This is preview software. Setup installs a Core Audio driver and background
> helper, asks for an administrator password, and briefly restarts audio.

## Before you install

You need:

- An Apple Silicon Mac running macOS 13 or later
- A monitor with built-in speakers connected over HDMI, DisplayPort, or
  Thunderbolt
- DDC/CI enabled in the monitor's on-screen settings
- Xcode or Apple's Xcode Command Line Tools

A direct monitor connection works best. Some docks, adapters, and KVMs carry
audio but block monitor volume commands.

## Install

Open Terminal and run:

```sh
git clone https://github.com/timleland/mac-monitor-volume.git
cd mac-monitor-volume
./scripts/setup.sh
```

Choose **Install or update** and follow the prompts. Setup will build and
install everything it needs.

When setup finishes, open **Control Center → Sound** and select the output with
**(Controlled)** after your monitor's name.

If Terminal says developer tools are missing, run this command, finish the
installation, and then run `./scripts/setup.sh` again:

```sh
xcode-select --install
```

## Diagnose or uninstall

Open the cloned project folder in Terminal and run:

```sh
./scripts/setup.sh
```

Choose **Diagnose** to test your setup or **Uninstall** to remove Mac Monitor
Volume. Diagnostics are also written to `/tmp/MacMonitorVolume.log`.

## Compatibility notes

- Your monitor must support DDC/CI speaker volume control.
- The current version supports two-channel, 48 kHz monitor audio.
- Multiple connected monitors may not be matched correctly yet.
- macOS updates may affect the private display-control interface used by this
  project.

## Contributing

Development details are in [CONTRIBUTING.md](CONTRIBUTING.md). See
[CHANGELOG.md](CHANGELOG.md) for release history and
[THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md) for licensing details.
