#!/bin/zsh
set -euo pipefail

# Public interactive entry point. When run from a source checkout it builds the
# local project. A hosted copy downloads the signed release package from the
# URL configured through MAC_MONITOR_VOLUME_RELEASE_URL.

readonly PRODUCT_NAME="Mac Monitor Volume"
readonly PRODUCT_ID="MacMonitorVolume"
readonly SCRIPT_PATH="${0:A}"
readonly RELEASE_BASE_URL="${MAC_MONITOR_VOLUME_RELEASE_URL:-}"
readonly SOURCE_ARCHIVE_URL="${MAC_MONITOR_VOLUME_SOURCE_URL:-https://github.com/timleland/mac-monitor-volume/archive/refs/heads/master.tar.gz}"
readonly PACKAGE_URL="$RELEASE_BASE_URL/$PRODUCT_ID-latest.pkg"
readonly CHECKSUM_URL="$PACKAGE_URL.sha256"
readonly DRIVER_PATH="/Library/Audio/Plug-Ins/HAL/$PRODUCT_ID.driver"
readonly AGENT_DIR="/Library/Application Support/$PRODUCT_ID"
readonly AGENT_PATH="$AGENT_DIR/${PRODUCT_ID}Agent"
readonly LAUNCH_LABEL="org.macmonitorvolume.agent"
readonly LAUNCH_PLIST="$HOME/Library/LaunchAgents/$LAUNCH_LABEL.plist"
readonly LOG_PATH="/tmp/$PRODUCT_ID.log"

if [[ -t 1 ]]; then
  readonly BOLD=$'\033[1m'
  readonly GREEN=$'\033[32m'
  readonly YELLOW=$'\033[33m'
  readonly RED=$'\033[31m'
  readonly RESET=$'\033[0m'
else
  readonly BOLD="" GREEN="" YELLOW="" RED="" RESET=""
fi

print_header() {
  clear 2>/dev/null || true
  print "${BOLD}$PRODUCT_NAME${RESET}"
  print "Use the normal macOS volume slider with compatible external monitor speakers."
  print
}

pause() {
  print
  read -r "?Press Return to continue..."
}

confirm() {
  local prompt="$1"
  local answer
  read -r "answer?$prompt [y/N] "
  [[ "$answer" == [yY] || "$answer" == [yY][eE][sS] ]]
}

project_root() {
  local candidate="${SCRIPT_PATH:h:h}"
  [[ -f "$candidate/Makefile" && -f "$candidate/Driver/Info.plist" ]] && print -r -- "$candidate"
}

bootstrap_source_checkout() {
  local temporary archive root exit_code
  temporary="$(mktemp -d -t mac-monitor-volume-source)"
  archive="$temporary/source.tar.gz"

  print "Downloading the latest $PRODUCT_NAME source..."
  if ! curl -fL --progress-bar "$SOURCE_ARCHIVE_URL" -o "$archive"; then
    find "$temporary" -mindepth 1 -delete 2>/dev/null || true
    rmdir "$temporary" 2>/dev/null || true
    print "${RED}The source download failed. Nothing was installed.${RESET}"
    return 1
  fi

  if ! tar -xzf "$archive" -C "$temporary"; then
    find "$temporary" -mindepth 1 -delete 2>/dev/null || true
    rmdir "$temporary" 2>/dev/null || true
    print "${RED}The source archive could not be opened. Nothing was installed.${RESET}"
    return 1
  fi

  root="$(find "$temporary" -mindepth 1 -maxdepth 1 -type d -name 'mac-monitor-volume-*' -print -quit)"
  if [[ -z "$root" || ! -f "$root/scripts/setup.sh" ]]; then
    find "$temporary" -mindepth 1 -delete 2>/dev/null || true
    rmdir "$temporary" 2>/dev/null || true
    print "${RED}The downloaded source is incomplete. Nothing was installed.${RESET}"
    return 1
  fi

  if /bin/zsh "$root/scripts/setup.sh"; then
    exit_code=0
  else
    exit_code=$?
  fi

  find "$temporary" -mindepth 1 -delete 2>/dev/null || true
  rmdir "$temporary" 2>/dev/null || true
  return "$exit_code"
}

check_platform() {
  if [[ "$(uname -s)" != "Darwin" ]]; then
    print "${RED}This installer only supports macOS.${RESET}"
    return 1
  fi
  if [[ "$(uname -m)" != "arm64" ]]; then
    print "${RED}This preview currently supports Apple Silicon Macs only.${RESET}"
    return 1
  fi
  local major
  major="$(sw_vers -productVersion | cut -d. -f1)"
  if (( major < 13 )); then
    print "${RED}macOS 13 or later is required.${RESET}"
    return 1
  fi
}

show_monitor_audio_devices() {
  print "${BOLD}Detected monitor audio outputs:${RESET}"
  local devices
  devices="$(system_profiler SPAudioDataType 2>/dev/null | awk '
    /^        [^ ].*:$/ {
      name=$0
      sub(/^        /, "", name)
      sub(/:$/, "", name)
    }
    /Transport: (HDMI|DisplayPort|Thunderbolt)/ {
      transport=$0
      sub(/^.*Transport: /, "", transport)
      print "  - " name " (" transport ")"
    }
  ')"
  if [[ -n "$devices" ]]; then
    print -r -- "$devices"
  else
    print "  ${YELLOW}No HDMI, DisplayPort, or Thunderbolt audio output found.${RESET}"
  fi
}

verify_checksum() {
  local package="$1" checksum_file="$2"
  local expected actual
  expected="$(awk '{print $1}' "$checksum_file")"
  actual="$(shasum -a 256 "$package" | awk '{print $1}')"
  [[ -n "$expected" && "$expected" == "$actual" ]]
}

install_remote_release() {
  local temporary package checksum
  if [[ -z "$RELEASE_BASE_URL" ]]; then
    print "${RED}No public release URL is configured.${RESET}"
    print "Set MAC_MONITOR_VOLUME_RELEASE_URL or run this script from a source checkout."
    return 1
  fi
  temporary="$(mktemp -d -t mac-monitor-volume)"
  package="$temporary/$PRODUCT_ID.pkg"
  checksum="$temporary/$PRODUCT_ID.pkg.sha256"

  print "Downloading the signed $PRODUCT_NAME package..."
  if ! curl -fL --progress-bar "$PACKAGE_URL" -o "$package"; then
    print "${RED}The public release package is not available yet.${RESET}"
    print "Expected: $PACKAGE_URL"
    find "$temporary" -mindepth 1 -delete 2>/dev/null || true
    rmdir "$temporary" 2>/dev/null || true
    return 1
  fi
  if ! curl -fsSL "$CHECKSUM_URL" -o "$checksum"; then
    print "${RED}The published checksum is unavailable. Nothing was installed.${RESET}"
    find "$temporary" -mindepth 1 -delete 2>/dev/null || true
    rmdir "$temporary" 2>/dev/null || true
    return 1
  fi
  if ! verify_checksum "$package" "$checksum"; then
    print "${RED}Package checksum verification failed. Nothing was installed.${RESET}"
    find "$temporary" -mindepth 1 -delete 2>/dev/null || true
    rmdir "$temporary" 2>/dev/null || true
    return 1
  fi
  if ! spctl -a -vv -t install "$package"; then
    print "${RED}Gatekeeper did not accept the package. Nothing was installed.${RESET}"
    find "$temporary" -mindepth 1 -delete 2>/dev/null || true
    rmdir "$temporary" 2>/dev/null || true
    return 1
  fi

  if ! sudo installer -pkg "$package" -target /; then
    find "$temporary" -mindepth 1 -delete 2>/dev/null || true
    rmdir "$temporary" 2>/dev/null || true
    return 1
  fi
  find "$temporary" -mindepth 1 -delete 2>/dev/null || true
  rmdir "$temporary" 2>/dev/null || true
}

install_product() {
  print_header
  check_platform || return
  show_monitor_audio_devices
  print
  print "This installs a virtual Core Audio driver and a small background helper."
  print "macOS will request an administrator password and briefly restart audio."
  print
  confirm "Install or update $PRODUCT_NAME?" || return

  local root
  root="$(project_root || true)"
  if [[ -n "$root" ]]; then
    "$root/scripts/install.sh"
  else
    install_remote_release
  fi

  sleep 2
  print
  if [[ -x "$AGENT_PATH" ]] && "$AGENT_PATH" --probe-ddc; then
    print "${GREEN}Monitor volume control is available.${RESET}"
  else
    print "${YELLOW}Installation finished, but DDC/CI volume could not be verified.${RESET}"
    print "Enable DDC/CI in the monitor menu and avoid docks that block display control."
  fi
  print "Choose the monitor output ending in “(Controlled)” in Control Center → Sound if needed."
}

diagnose_product() {
  print_header
  check_platform || return
  show_monitor_audio_devices
  print
  print "${BOLD}DDC/CI test:${RESET}"
  local root probe
  root="$(project_root || true)"
  if [[ -x "$AGENT_PATH" ]]; then
    probe="$AGENT_PATH"
  elif [[ -n "$root" && -x "$root/build/${PRODUCT_ID}Agent" ]]; then
    probe="$root/build/${PRODUCT_ID}Agent"
  else
    probe=""
  fi
  if [[ -n "$probe" ]]; then
    "$probe" --probe-ddc || true
  else
    print "  The diagnostic helper is not installed or built."
  fi

  print
  print "${BOLD}Core Audio bridge:${RESET}"
  if [[ -n "$probe" ]]; then
    "$probe" --probe-audio-bridge || true
  else
    print "  The diagnostic helper is not installed or built."
  fi

  print
  print "${BOLD}Background helper:${RESET}"
  if launchctl print "gui/$UID/$LAUNCH_LABEL" >/dev/null 2>&1; then
    print "  ${GREEN}Running${RESET}"
  else
    print "  ${YELLOW}Not running${RESET}"
  fi
  print "${BOLD}Driver:${RESET} $([[ -d "$DRIVER_PATH" ]] && print "Installed" || print "Not installed")"
  if [[ -f "$LOG_PATH" ]]; then
    print
    print "${BOLD}Recent log:${RESET}"
    tail -20 "$LOG_PATH"
  fi
}

uninstall_product() {
  print_header
  confirm "Remove $PRODUCT_NAME and restart Core Audio?" || return
  local root
  root="$(project_root || true)"
  if [[ -n "$root" ]]; then
    "$root/scripts/uninstall.sh"
    return
  fi

  launchctl bootout "gui/$UID/$LAUNCH_LABEL" 2>/dev/null || true
  rm -f "$LAUNCH_PLIST"
  sudo rm -rf "$DRIVER_PATH" "$AGENT_DIR"
  sudo killall coreaudiod 2>/dev/null || true
  print "${GREEN}$PRODUCT_NAME was removed.${RESET}"
}

main_menu() {
  local choice
  while true; do
    print_header
    print "1) Install or update"
    print "2) Diagnose"
    print "3) Uninstall"
    print "4) Quit"
    print
    read -r "choice?Choose an option [1-4]: "
    case "$choice" in
      1) install_product; pause ;;
      2) diagnose_product; pause ;;
      3) uninstall_product; pause ;;
      4) return ;;
      *) print "${YELLOW}Please choose 1, 2, 3, or 4.${RESET}"; sleep 1 ;;
    esac
  done
}

if [[ -z "$(project_root || true)" && -z "$RELEASE_BASE_URL" ]]; then
  bootstrap_source_checkout
else
  main_menu
fi
