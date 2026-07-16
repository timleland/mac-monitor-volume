#!/bin/zsh
set -euo pipefail

driver_destination="/Library/Audio/Plug-Ins/HAL/MacMonitorVolume.driver"
agent_directory="/Library/Application Support/MacMonitorVolume"
launch_agent_destination="$HOME/Library/LaunchAgents/org.macmonitorvolume.agent.plist"

launchctl bootout "gui/$UID/org.macmonitorvolume.agent" 2>/dev/null || true
rm -f "$launch_agent_destination"
sudo rm -rf "$driver_destination" "$agent_directory"
sudo killall coreaudiod 2>/dev/null || true

echo "MacMonitorVolume was removed. The physical monitor output is available normally."
