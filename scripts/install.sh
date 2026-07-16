#!/bin/zsh
set -euo pipefail

project_dir="${0:A:h:h}"
driver_source="$project_dir/build/MacMonitorVolume.driver"
agent_source="$project_dir/build/MacMonitorVolumeAgent"
driver_destination="/Library/Audio/Plug-Ins/HAL/MacMonitorVolume.driver"
agent_directory="/Library/Application Support/MacMonitorVolume"
launch_agent_source="$project_dir/Agent/org.macmonitorvolume.agent.plist"
launch_agent_destination="$HOME/Library/LaunchAgents/org.macmonitorvolume.agent.plist"

make -C "$project_dir" all
sudo -v

# Stop an existing agent before replacing its executable.
launchctl bootout "gui/$UID/org.macmonitorvolume.agent" 2>/dev/null || true

sudo mkdir -p "/Library/Audio/Plug-Ins/HAL" "$agent_directory"
sudo rm -rf "$driver_destination"
sudo ditto "$driver_source" "$driver_destination"
sudo install -m 755 "$agent_source" "$agent_directory/MacMonitorVolumeAgent"
sudo chown -R root:wheel "$driver_destination" "$agent_directory"

mkdir -p "$HOME/Library/LaunchAgents"
install -m 644 "$launch_agent_source" "$launch_agent_destination"

# Restart only the per-user Core Audio daemon so it discovers the new HAL bundle.
sudo killall coreaudiod 2>/dev/null || true
sleep 2

if ! "$agent_directory/MacMonitorVolumeAgent" --probe-audio-bridge; then
  echo "The Core Audio bridge did not load. The background helper was not started."
  exit 1
fi

: > /tmp/MacMonitorVolume.log
launchctl bootstrap "gui/$UID" "$launch_agent_destination"
launchctl kickstart -k "gui/$UID/org.macmonitorvolume.agent"
sleep 1

if ! launchctl print "gui/$UID/org.macmonitorvolume.agent" 2>/dev/null | grep -q "state = running"; then
  echo "The background helper exited during startup."
  tail -20 /tmp/MacMonitorVolume.log 2>/dev/null || true
  exit 1
fi

echo "Playing a short sound to verify the complete monitor-audio route..."
/usr/bin/afplay /System/Library/Sounds/Glass.aiff
sleep 1
if ! grep -q "Audio path confirmed" /tmp/MacMonitorVolume.log 2>/dev/null; then
  echo "The helper started, but non-silent audio did not reach the monitor output."
  launchctl bootout "gui/$UID/org.macmonitorvolume.agent" 2>/dev/null || true
  tail -20 /tmp/MacMonitorVolume.log 2>/dev/null || true
  exit 1
fi
echo "Audio route verified with a non-silent test sound."

echo "Installed MacMonitorVolume 0.4.3."
echo "Select the monitor output ending in ‘(Controlled)’ in Control Center if needed."
echo "Logs: /tmp/MacMonitorVolume.log"
