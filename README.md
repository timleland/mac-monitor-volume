# Mac Monitor Volume

Use the normal macOS volume slider, mute control, and keyboard volume keys with
compatible external monitor speakers.

[Read the full setup guide on timleland.com](https://timleland.com/use-macos-volume-slider-with-external-monitor-speakers/)

## Install

1. Enable **DDC/CI** in your monitor's settings.
2. Open Terminal and run:

   ```sh
   /bin/zsh -c "$(curl -fsSL https://raw.githubusercontent.com/timleland/mac-monitor-volume/master/scripts/setup.sh)"
   ```

3. Choose **Install or update**.
4. Open **Control Center → Sound** and select the output ending in
   **(Controlled)**.

The controlled output disappears when you disconnect the monitor and returns
automatically when you reconnect it.

Mac Monitor Volume currently requires an Apple Silicon Mac, macOS 13 or later,
and monitor speakers connected over HDMI, DisplayPort, or Thunderbolt. A direct
connection works best because some docks and adapters block DDC/CI.

If Terminal says developer tools are missing, run `xcode-select --install` and
then run the setup command again.

> [!WARNING]
> This is preview software. Setup asks for an administrator password, installs
> a Core Audio driver and background helper, and briefly restarts audio.

## Diagnose or uninstall

Run the same setup command and choose **Diagnose** or **Uninstall**.

## Why this instead of MonitorControl?

My [older guide](https://timleland.com/how-to-control-macbook-volume-when-connected-to-external-display/)
recommended MonitorControl. It is still a good choice if you also want display
brightness controls. Mac Monitor Volume is for people who only want their
monitor speakers to work with the volume controls already built into macOS.

## Contributing

See [CONTRIBUTING.md](CONTRIBUTING.md), [CHANGELOG.md](CHANGELOG.md), and
[THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).
