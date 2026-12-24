# Lenovo ThinkBook Plus Gen 5 Hybrid (21N9) — Linux Fixes & WMI Driver

[![License: GPL v2](https://img.shields.io/badge/License-GPL--2.0--only-blue.svg)](LICENSE)
[![Linux Kernel](https://img.shields.io/badge/Linux-6.10%2B%20%2F%207.x-brightgreen.svg)](#requirements)
[![Distros](https://img.shields.io/badge/Distros-Arch%20%7C%20CachyOS%20%7C%20Fedora%20%7C%20Ubuntu-orange.svg)](#installation)

Complete native Linux fix for the **Lenovo ThinkBook Plus Gen 5 Hybrid** (**ThinkBook Plus G5 Hybrid**, model **`21N9`**, 14" Intel Core Ultra Meteor Lake-P Station + detachable Android Hybrid Tab, audio subsystem ID **`17aa:38fd`**).

Fixes **no sound on base speakers**, **silent docked tablet speakers**, **black screen & popup when switching back from Android Tablet mode**, and exposes native Linux **tablet battery (`power_supply` / UPower)**, **dual-fan RPM `hwmon` telemetry**, **dust-cleaning fan boost**, and **persistent WMI hardware controls** via DKMS and a guided CLI.

---

## Problems Fixed

| Problem on Linux | Root Cause | How This Repo Fixes It |
| :--- | :--- | :--- |
| **No sound from base (Station) speakers** on cold boot or after sleep/Tablet mode (`tasdevice_prmg_load: Firmware is NULL`) | Mainline `alc269.c` maps `17aa:38fd` to `TIAS2781` instead of `TXNW2781`, so `TAS2XXX38FD.bin` never loads | `modprobe.d` quirk (`thinkbook-tas2781.conf`) sets `hda_model=17aa:391f` |
| **Docked Android tablet speakers stay silent** (audio only plays from laptop base, unlike Windows dual-speaker output) | Tablet Smart AMP stays muted until EC WMI `LENOVO_TB_G5_CTRL` receives `AndroidSmartAmpControl(2)` | DKMS driver (`thinkbook_hybrid_wmi`) auto-enables on boot/resume/lid-open/mode-switch and releases on sleep/shutdown |
| **Screen stays black after switching back from Android Tablet mode** until closing & reopening the lid | EC muxes `eDP-1` away from Intel `i915` to Android and back without triggering an eDP link retrain | WMI `pc_mode` uevent + udev/systemd runs a quick DPMS off→on retrain (KDE, GNOME, wlroots, X11) |
| **Spurious "Only use built-in screen" / Display Switch popup** after returning from Tablet mode | EC fires `Notify(GFX0, 0x81)`, causing `acpi_video` (`Video Bus`) to emit `KEY_SWITCHVIDEOMODE` | `modprobe.d` quirk (`thinkbook-hybrid-video.conf`) sets `options video report_key_events=2` |
| **No Linux control for Hybrid Center features, tablet battery widget, or fan telemetry** (tablet battery %, battery sharing thresholds, software Tablet switch, dual-fan RPM, dust-cleaning boost) | Mainline Linux has no driver for `LENOVO_TB_G5_CTRL` (`E8FFBD48-5673-1B2D-816F-C01E972A130E`) or Compal EC fan registers (`0x06`/`0xFE`, VPC `0x59 0x77`) | Native `power_supply` tablet battery (KDE/GNOME/UPower) + `hwmon` dual-fan RPM + persistent sysfs controls & interactive CLI (`thinkbook-hybrid`) |

Volume control (PipeWire / WirePlumber / PulseAudio) controls **both** the Station and docked Tablet speakers together, and DKMS rebuilds the kernel module automatically on every kernel update.

### Contents
- [Requirements](#requirements)
- [Installation (Arch/CachyOS, Fedora, Ubuntu/Debian)](#installation)
- [Verify It's Working](#verify-its-working)
- [Using the Guided CLI (`thinkbook-hybrid`)](#using-the-guided-cli-thinkbook-hybrid)
- [Camera Tips (Tablet Back Camera & IR Face Unlock)](#camera-tips-tablet-back-camera--ir-face-unlock)
- [Android Tablet Standby Battery Tips (Optional ADB Tweaks)](#android-tablet-standby-battery-tips-optional-adb-tweaks)
- [Troubleshooting](#troubleshooting)
- [Uninstall](#uninstall)
- [WMI Sysfs Controls & Fan Telemetry](#wmi-sysfs-controls--fan-telemetry)
- [How It Works (Technical Details)](#how-it-works-technical-details)
- [EC Firmware & Register Reference](#ec-firmware--register-reference-ite8380-ec-v143--compal-lb455)

---

## Requirements

- **Hardware:** Lenovo ThinkBook Plus Gen 5 Hybrid (`21N9` / `LENOVO-21N9-ThinkBookPlusG5Station`, Realtek ALC287 + TI TAS2781 `TXNW2781`, SSID `17aa:38fd`).
- **Linux kernel:** 6.10+ (tested on `6.18-lts` GCC and `7.3` Clang/LLVM) with matching **kernel headers** installed.
- **Firmware:** standard `linux-firmware` package containing `TAS2XXX38FD.bin`.
- **Desktop support for automatic display recovery:** KDE Plasma Wayland (`kscreen-doctor`), GNOME Wayland (`busctl` / Mutter), wlroots compositors (`wlr-randr`), or X11 (`xset`).
- **Secure Boot note:** On distros that enforce kernel lockdown / module signing under Secure Boot (such as Fedora and Ubuntu), enroll your DKMS MOK signing key (`mokutil`) or disable Secure Boot so `thinkbook_hybrid_wmi.ko` can load. On Arch/CachyOS kernels without `MODULE_SIG_FORCE` / EFI lockdown enabled, unsigned DKMS modules load even with Secure Boot on.

---

## Installation

### Arch Linux, CachyOS, EndeavourOS (Recommended)

Make sure the headers for your running kernel are installed (e.g. `linux-headers`, `linux-cachyos-headers`, or `linux-lts-headers`), then build and install the pacman-managed DKMS package (`thinkbook-plus-g5-audio-dkms`), which bundles the audio fixes, display recovery, WMI driver, and `thinkbook-hybrid` CLI:

```bash
git clone https://github.com/christopher2505/thinkbook-plus-g5-audio.git
cd thinkbook-plus-g5-audio
makepkg -si
```

Then **reboot**. `pacman` and DKMS will automatically rebuild the module whenever your kernel updates.

### Fedora (Workstation / KDE Spin)

```bash
sudo dnf install -y dkms kernel-devel python3
git clone https://github.com/christopher2505/thinkbook-plus-g5-audio.git
cd thinkbook-plus-g5-audio
sudo bash install-dkms.sh
```

Then **reboot** (if base speakers are still silent after rebooting, run `sudo dracut --regenerate-all --force` and reboot once more).

### Ubuntu, Kubuntu, Debian

```bash
sudo apt update && sudo apt install -y dkms linux-headers-$(uname -r) python3
git clone https://github.com/christopher2505/thinkbook-plus-g5-audio.git
cd thinkbook-plus-g5-audio
sudo bash install-dkms.sh
```

Then **reboot** (if base speakers are still silent after rebooting, run `sudo update-initramfs -u` and reboot once more).

*(For other distros, install `dkms`, your kernel headers, and `python3` — plus `clang`/`lld` if you run a Clang-built kernel — then run `sudo bash install-dkms.sh` and reboot.)*

---

## Verify It's Working

After rebooting:
1. Play any audio — sound should come from **both** the laptop base and docked tablet speakers, controlled together by your desktop volume slider.
2. Switch to **Android Tablet mode** and back to **Linux** — the display should come right back on within ~1–2 seconds with no lid-folding, no Display Switch popup, and both speakers working.

Quick diagnostic check:

```bash
# 1. Base speaker quirk active (should print: 17aa:391f)
cat /sys/module/snd_sof_intel_hda_generic/parameters/hda_model

# 2. ACPI video popup suppression active (should print: 2)
cat /sys/module/video/parameters/report_key_events

# 3. DKMS driver installed for your kernel
dkms status thinkbook-hybrid-wmi

# 4. Live WMI status, decoded tablet battery %, fan RPMs, and speaker state
thinkbook-hybrid status

# 5. Native Linux tablet battery (UPower / desktop battery widget)
upower -e | grep thinkbook_hybrid_tablet

# 6. Kernel log check (should show TXNW2781 bound + "AndroidSmartAmpControl(2) -> 1")
sudo dmesg | grep -iE "TXNW2781|thinkbook-hybrid-wmi"
```

---

## Using the Guided CLI (`thinkbook-hybrid`)

Run `thinkbook-hybrid` with no arguments for an interactive menu that shows live hardware status (including decoded tablet battery %) and walks you through audio, battery sharing, display switching, and advanced WMI settings (automatically prompting via `sudo` only when saving a change):

```bash
thinkbook-hybrid
```

Direct subcommands are also available for scripts and desktop shortcuts (e.g. KDE Plasma / GNOME). Add `--save` to `speakers`, `battery`, or `set` (or run `thinkbook-hybrid save`) to persist settings across reboots and suspend/hibernation in `/etc/thinkbook-hybrid.conf`:

```bash
thinkbook-hybrid status                      # Show dock state, tablet battery %, fan RPMs, audio & policies
thinkbook-hybrid speakers on                 # Enable / re-trigger docked tablet speakers
thinkbook-hybrid speakers auto-on --save     # Enable automatic recovery (default) and save to config
thinkbook-hybrid battery tablet-first --save # Base battery charges docked tablet up to 99% (persisted)
thinkbook-hybrid battery eq                  # Base charges tablet only within EQ thresholds
thinkbook-hybrid battery no-charge --save    # Stop base-to-tablet charging on battery (persisted)
thinkbook-hybrid battery base-min 20 --save  # Stop sharing power below 20% base battery (EQ mode)
thinkbook-hybrid battery tablet-max 50       # Charge tablet up to 50% on battery (EQ mode)
thinkbook-hybrid fan dust-clean              # 30s 100% full-speed dust-cleaning fan boost (auto-restores)
thinkbook-hybrid fan dust-clean 60           # Custom duration (5-180s) dust-cleaning burst
thinkbook-hybrid fan full                    # Turn 100% full-speed fan boost ON manually
thinkbook-hybrid fan auto                    # Return fans to automatic EC thermal curve
thinkbook-hybrid tablet                      # Switch display to Android Tablet mode (add --yes to skip prompt)
thinkbook-hybrid save                        # Save current live settings to /etc/thinkbook-hybrid.conf
thinkbook-hybrid config                      # View saved persistent settings
thinkbook-hybrid apply                       # Re-apply saved settings immediately
thinkbook-hybrid reset-config                # Clear /etc/thinkbook-hybrid.conf (revert to EC defaults)
```

Settings saved in `/etc/thinkbook-hybrid.conf` are automatically re-applied on every boot / module reload (via `udev` → `thinkbook-hybrid-apply.service`) and after suspend/hibernation (via `/usr/lib/systemd/system-sleep/thinkbook-hybrid-apply`).

---

## Camera Tips (Tablet Back Camera & IR Face Unlock)

These work with mainline Linux drivers (no extra module required), but have two quirks worth knowing on the ThinkBook Plus Gen 5 Hybrid:

- **Docked tablet rear camera (`17ef:7ebf`, UVC webcam) shows a grey padlock icon:** That padlock frame is Android's built-in privacy placeholder whenever the Android tablet is locked. Switch to Android Tablet mode once, unlock Android, and switch back to Linux — the live camera feed will work at `1280×720` (YUYV) and `1920×1080` (MJPEG). Note that Android takes ~1 s to wake up the rear sensor on stream start; browsers, OBS, `mpv`, and `ffplay` wait cleanly, while GNOME Snapshot's `jpegparse` may abort during warm-up.
- **Front Infrared (IR) camera (`04f2:b7f5`) for face unlock (Howdy):** Both the IR sensor (`Y800`) and IR emitter LED work out of the box on Linux. Because `/dev/video*` numbers shift when switching Tablet mode, use the stable `by-path` device in Howdy:
  ```text
  /dev/v4l/by-path/pci-0000:00:14.0-usb-0:8:1.2-video-index0
  ```

---

## Android Tablet Standby Battery Tips (Optional ADB Tweaks)

If you rarely use the Android side and want to minimize multi-day standby drain on the docked tablet without powering it off every time:

- **What drains the tablet battery:**
  - *While Linux is running unplugged:* the 14" OLED panel is powered by the tablet battery (unless the base is sharing power via `tablet-first` or `eq` thresholds), and the active USB connection (`a600000.ssusb`) keeps the Snapdragon SoC awake.
  - *While the laptop is off/suspended:* the tablet enters real Android Deep Sleep. Enabling **Airplane / Flight Mode** + **Battery Saver** (or open-source [SaverTuner](https://f-droid.org/packages/s1m.savertuner/) from F-Droid) brings docked overnight drain down to **~0.5–0.6%/hour** (~7 days standby), close to the hardware floor set by periodic EC I2C wakeups (`hybrid_ec_i2c`).

The following optional `adb` tweaks (via USB or Wireless Debugging) are **100% reversible** and further trim background wakeups and telemetry:

<details>
<summary><strong>Optional ADB standby optimization commands (click to expand)</strong></summary>

#### 1. Disable background Wi-Fi & BLE scanning
```bash
adb shell settings put global wifi_scan_always_enabled 0
adb shell settings put global ble_scan_always_enabled 0
# Undo: replace 0 with 1
```

#### 2. Enter Deep Doze faster & space out maintenance windows
Skips stationary motion checks (`DeviceIdleController.motion`) and lengthens intervals between idle maintenance windows:
```bash
adb shell settings put global device_idle_constants "light_after_inactive_to=0,inactive_to=30000,sensing_to=0,locating_to=0,motion_inactive_to=0,idle_after_inactive_to=0,idle_pending_to=30000,max_idle_pending_to=60000,idle_to=3600000,max_idle_to=21600000"
# Undo:
adb shell settings delete global device_idle_constants
```

#### 3. Disable unnecessary Lenovo telemetry & Google background bloat
`pm disable-user --user 0` does not uninstall anything and can be undone anytime with `adb shell pm enable <package>`:
```bash
# Lenovo telemetry, push notifications & promos
adb shell pm disable-user --user 0 com.lenovo.ue.device
adb shell pm disable-user --user 0 com.lenovo.lsf.device
adb shell pm disable-user --user 0 com.lenovo.rt
adb shell pm disable-user --user 0 com.tblenovo.lenovowhatsnew
adb shell pm disable-user --user 0 com.tblenovo.tabpushout

# Google Entertainment Space & unused background services
adb shell pm disable-user --user 0 com.google.android.apps.mediahome.launcher
adb shell pm disable-user --user 0 com.google.android.apps.wellbeing
adb shell pm disable-user --user 0 com.google.android.apps.safetyhub
adb shell pm disable-user --user 0 com.google.android.videos
adb shell pm disable-user --user 0 com.google.android.apps.tachyon
```

> **Do NOT disable:** `com.lenovo.hybridmanager`, `com.lenovo.hybrid.usbmonitor`, `com.lenovo.hybrid.folder`, `com.zui.launcher`, `com.zui.pp`, `com.zui.udevice` (or `com.lenovo.penservice` if you use a stylus).


#### 4. Turn off Wireless Debugging when finished
Disable **Wireless debugging** in Android Developer Options once you're done so `adbd` does not idle in the background.

</details>

---

## Troubleshooting

- **Base speakers are still silent after reboot:** Your distro may load `snd_sof_intel_hda_generic` inside the early initramfs before `modprobe.d` is read. Rebuild your initramfs (`sudo mkinitcpio -P`, `sudo limine-mkinitcpio`, `sudo dracut --regenerate-all --force`, or `sudo update-initramfs -u`) and reboot.
- **DKMS build fails during install:** Verify the kernel headers package matches your *exact* running kernel (`uname -r`).
- **Tablet speakers didn't re-enable after switching back from Tablet mode:** Check `sudo dmesg | grep thinkbook-hybrid-wmi`, or re-trigger manually with `thinkbook-hybrid speakers on`.
- **Screen still stays black after switching back from Tablet mode:** Check `journalctl -t thinkbook-hybrid -n 10` to confirm `retrain-display.sh` ran on `slate_execution: 0x107` and matched your desktop compositor.

---

## Uninstall

**Arch / CachyOS / EndeavourOS:**

```bash
sudo pacman -R thinkbook-plus-g5-audio-dkms
```

**Other distros (installed via `install-dkms.sh`):**

```bash
sudo bash install-dkms.sh --uninstall
```

*(Pass `--purge` as well if you also want to remove `/etc/thinkbook-hybrid.conf` and any custom `/etc/modprobe.d/thinkbook-tas2781.conf`.)*

---

## WMI Sysfs Controls & Fan Telemetry

All WMI controls are exposed directly by the kernel driver under `/sys/bus/wmi/devices/E8FFBD48-5673-1B2D-816F-C01E972A130E-22/` (the trailing `-22` instance suffix may vary slightly depending on BIOS version; `thinkbook-hybrid` detects it automatically).

In addition, the driver registers two standard Linux kernel interfaces:
- **Native Tablet Battery (`power_supply` / UPower):** `/sys/class/power_supply/thinkbook_hybrid_tablet/` exposes the docked Android Hybrid Tab battery (`capacity`, `status`, `present`, `scope=Device`) so KDE Plasma, GNOME, `upower`, and status bars display it natively alongside the Station battery (marked `Device` scope so a low tablet battery never triggers a critical laptop shutdown, and marked absent when detached).
- **Dual-Fan RPM Telemetry (`hwmon`):** **`thinkbook_hybrid`** (`/sys/class/hwmon/hwmon*/`, visible to `sensors`, KDE System Monitor, and `thinkbook-hybrid status`) exposes live Station fan RPMs read from the EC (`fan1_input` / `fan1_label` = `Fan 1`, `fan2_input` / `fan2_label` = `Fan 2`).

> **Note:** Several controls talk to the docked Android tablet through the Embedded Controller (EC). When the tablet is physically detached (`slate_status = 1`), the firmware returns `255` (`0xFF`) for tablet-dependent queries/commands.

### Audio

- **`auto_enable`** (`RW`, default `1`)
  Controls the driver's automatic tablet speaker recovery. When set to `1`, the driver automatically sends `AndroidSmartAmpControl(2)` after boot, after resuming from suspend/hibernation, on lid open, and whenever the display switches back from Android Tablet mode to Linux (only when docked and PC-owned). Write `0` if you want to manage `android_smart_amp` manually or disable automatic re-enabling.
- **`android_smart_amp`** (`RW`, values: `1`, `2`)
  Directly invokes `LENOVO_TB_G5_CTRL.AndroidSmartAmpControl` (`0x19`) to control the docked Android tablet's internal smart amplifier:
  - `2` — **Start / enable** the tablet Smart AMP so audio plays through both the laptop base speakers and the docked tablet speakers simultaneously.
  - `1` — Sends the firmware's **stop** command (used on sleep/shutdown/unload to release the tablet Smart AMP).
  Reading this file returns the last value written since the module loaded (or `unset`).
- **`hybrid_audio_policy`** (`RW`, values: `0`–`255`)
  Reads/writes the EC's `AAOP` audio policy register (`Get/SetHybridAudioPolicy`, `0x0F` / `0x10`). Defaults to `0` on this machine; changing it is not required for dual-speaker playback.

### Tablet Status & Display Switching

- **`slate_status`** (`RO`)
  Reports whether the Android Hybrid Tab is physically docked to the Station (`GetSlateStatus`, `0x01`): `1` = detached, `2` or `3` = docked, `0` = standby.
- **`slate_panel_owner`** (`RW`, values: `1`, `2`)
  Reports or switches which operating system currently owns the display (`Get/SetSlatePanelOwner`, `0x13` / `0x12`):
  - `1` — **Linux / PC** owns the display (normal laptop mode).
  - `2` — **Android Tablet** owns the display. Writing `2` triggers a live switch into Android Tablet mode.
- **`slate_battery_status`** (`RO`)
  Reads the EC's raw 16-bit `STBS` tablet battery status register (`GetSlateBatteryStatus`, `0x20`), printed in hex:
  - **Low byte (`val & 0xFF`):** tablet battery percentage (`0x00`–`0x64` = `0%`–`100%`).
  - **High byte (`(val >> 8) & 0xFF`):** power state (`0x01` = Charging / AC, `0x02` = Discharging, `0x03` = Full, `0x00`/`0xFF` = Unknown / Idle).
  For example, `0x0164` = 100% Charging/AC, `0x0264` = 100% Discharging, and `0xff4d` = 77% Unknown/Idle. Also exposed natively as `/sys/class/power_supply/thinkbook_hybrid_tablet` and decoded by `thinkbook-hybrid status`.
- **`lid_status`** (`RO`)
  Reports the hardware lid sensor state (`GetLidStatus`, `0x11`) as `open` (raw `0xAA`) or `closed` (raw `0x55`).
- **`hybrid_manager_status`** (`RO`)
  Reads the EC's `AHMS` register (`GetHybridManagerStatus`, `0x1A`), reflecting the Android-side Hybrid Manager state (typically `2` when ready and docked).
- **`animation_function`** (`RW`, values: `0`–`2`)
  Reads/writes the EC's `AMIF` panel auto-switch flag (`Get/SetAnimationFunction`, `0x15` / `0x14`). Keep at `1` on Linux (`2` is only used by Windows' `HybridAnimation.exe` transition video).

### Power & Battery Sharing Policies

These mirror and extend the dual-battery power settings in the EC (`ITE8380-EC-V1.43`), which otherwise cannot be changed from Linux:

- **`base_battery_output_policy`** (`RW`, values: `0`–`255`)
  Controls how the Station battery shares power with the docked tablet while running on battery (`Get/SetBaseBatteryOutputPolicy`, `0x09` / `0x0A`, EC default `3`):
  - `2` — **Tablet First mode:** the base battery charges the docked tablet up to **99%** (resuming once below **95%**).
  - `3` (or any value `!= 2`) — **Equalize (EQ) mode:** the base battery only outputs power to the tablet when `tablet_soc <= tablet_charge_max_level` (EC default `10%`) **and** `base_soc >= base_battery_min_level` (EC default `0%`).
- **`base_battery_min_level`** (`RW`, values: `0`–`100`)
  Sets the minimum Station battery percentage below which base-to-tablet charging stops in EQ mode (writes `BOPL = 0x0100 | pct` via `SetBatteryOutputLevel`, `0x17`; EC boot default is `0%`). Reading returns the last value written since module load (or `unset`).
- **`tablet_charge_max_level`** (`RW`, values: `0`–`100`)
  Sets the maximum tablet battery percentage to charge up to from the Station battery in EQ mode (writes `BOPL = 0x0300 | pct` via `SetBatteryOutputLevel`, `0x17`; EC boot default is `10%`). Setting this to `0` in EQ mode effectively **disables base-to-tablet charging on battery**. Reading returns the last value written since module load (or `unset`).
- **`battery_output_level`** (`WO`, values: `0x0000`–`0xFFFF`)
  Raw 16-bit write to `BOPL` (`SetBatteryOutputLevel`, `0x17`). Uses packed `(selector << 8) | percent` encoding: high byte `0x01`/`0x02` updates `base_battery_min_level`, high byte `0x03`/`0x04` updates `tablet_charge_max_level`; other high bytes are ignored by the EC.
- **`ac_charging_policy`** (`RW`, values: `0`–`255`, *unused in EC firmware*)
  Reads/writes the EC's `ACHP` register (`Get/SetACChargingPolicy`, `0x07` / `0x08`). Disassembly of `ITE8380-EC-V1.43` confirms `ACHP` is never read by the EC firmware.

### Fans & Thermal

- **`fan_full_speed`** (`RW`, values: `0`, `1`, default `0`)
  Triggers the EC's dust-cleaning / full-speed fan override (`EC0.ECM1(0x59, 0x77)` ON / `0x76` OFF, toggling `0x080C15` bit 7):
  - `1` — Forces both Station fans (Fan 1 & Fan 2) to **100% PWM** for dust cleaning or maximum cooling.
  - `0` — Returns both fans to the automatic EC thermal curve.
  The driver automatically resets `fan_full_speed` to `0` on suspend/hibernation, shutdown/reboot, and module unload so fans cannot remain stuck at 100%.

### Peripherals & Hotkeys

- **`hybrid_camera_policy`** (`RW`, values: `0`–`255`)
  Reads/writes the EC's `ACMP` register (`Get/SetHybridCameraPolicy`, `0x0B` / `0x0C`). Note: Android firmware on tested units leaves `ACMP` at `0`.
- **`mtp_and_acm`** (`RW`, values: `0`–`255`)
  Reads/writes the EC's `MTPM` register (`Get/SetMTPandACM`, `0x1D` / `0x1C`), controlling whether the docked tablet exposes its USB MTP and CDC-ACM (`/dev/ttyACM0`) interfaces. The EC translates `1 → 0` (off) and `2 → 1` (on) before forwarding to Android.
- **`smart_key_swap`** (`RW`, values: `0`–`255`)
  Reads/writes the EC's `KSWP` register (`Get/SetSmartKeySwap`, `0x1F` / `0x1E`). Handled locally by the EC and forwarded over I2C (`0x88`, cmd `0xCC`, sub `0x07`) to the `ZEPHYR IT5003` keyboard/base MCU.

---

## How It Works (Technical Details)

<details>
<summary><strong>1. Base speakers — modprobe quirk (<code>thinkbook-tas2781.conf</code>)</strong></summary>

The Station pairs an Intel Meteor Lake-P SOF IPC4 audio controller (`0000:00:1f.3`, `snd_sof_intel_hda_generic`) and Realtek ALC287 codec (`0x10ec0287`, SSID `17aa:38fd`) with two Texas Instruments TAS2781 I2C smart amplifiers exposed in ACPI under hardware ID `TXNW2781` (`i2c-TXNW2781:00-tas2781-hda.0` and `.1`).

Mainline Linux (`sound/hda/codecs/realtek/alc269.c`) maps `17aa:38fd` to `ALC287_FIXUP_TAS2781_I2C`, which looks for ACPI HID `TIAS2781` instead of `TXNW2781`. Because the HID does not match, `snd_hda_scodec_tas2781_i2c` never binds and `/lib/firmware/TAS2XXX38FD.bin` is never loaded into amplifier RAM (`tasdevice_prmg_load: Firmware is NULL`).

Setting `options snd_sof_intel_hda_generic hda_model=17aa:391f` selects `ALC287_FIXUP_TXNW2781_I2C` so the `TXNW2781` amplifiers bind properly, while the TAS2781 driver still reads the board's real SSID (`38fd`) and loads the correct `TAS2XXX38FD.bin` calibration firmware.

</details>

<details>
<summary><strong>2. Docked tablet speakers & Hybrid controls — WMI kernel driver (<code>thinkbook_hybrid_wmi.c</code>)</strong></summary>

The docked Android tablet does not expose a USB audio class device or use DisplayPort/HDMI audio. Instead, it receives audio from the Station directly and keeps its internal Smart AMP muted until told to unmute via ACPI WMI.

On Windows, the TI `TAS2xxx.sys` audio driver checks for SSID `17aa:38fd` and calls WMI class `LENOVO_TB_G5_CTRL` (`{E8FFBD48-5673-1B2D-816F-C01E972A130E}`), method `0x19` (`AndroidSmartAmpControl`) with parameter `2` on start and `1` on stop.

`thinkbook_hybrid_wmi` is a clean-room Linux WMI kernel module that binds to `LENOVO_TB_G5_CTRL` and the `WMTB` WMI event GUIDs (`0245439E-A022-B4C4-F713-ADDC9379042C`, `838CAB95-0693-4F00-D6C7-602DD209BD92`, `A413453A-7564-E6EB-B550-5244B327DA73`) and automatically manages the tablet Smart AMP whenever the tablet is docked and PC-owned (`slate_status != 1` and `slate_panel_owner == 1`):
- Enables (`AndroidSmartAmpControl(2)`) on boot / module load, on switching back from Tablet mode or re-docking, on lid open, and on resume from suspend/hibernation.
- Releases (`AndroidSmartAmpControl(1)`) cleanly on suspend/hibernation prepare, system shutdown/reboot, and module unload so the tablet can power down its Smart AMP to save battery.

</details>

<details>
<summary><strong>3. Tablet → Linux display recovery (<code>thinkbook-hybrid-video.conf</code> + udev/systemd)</strong></summary>

When switching to Android Tablet mode, the EC switches the internal eDP display mux away from the Intel GPU (`i915`) to the Qualcomm Android SoC, and switches it back when returning (`WMI event slate_execution: 0x107`). Because eDP is an internal panel, `i915` does not automatically re-train the eDP link or power sequence, leaving the screen black until a modeset/DPMS cycle occurs. In addition, the EC fires `Notify(GFX0, 0x81)`, causing Linux's `acpi_video` (`Video Bus`) driver to emit a fake `KEY_SWITCHVIDEOMODE` keypress that pops up the desktop's Display Switch OSD.

- `thinkbook-hybrid-video.conf` sets `options video report_key_events=2` to suppress firmware output-switch keypresses while keeping brightness keys and keyboard `Meta+P` working.
- On `slate_execution: 0x107`, `thinkbook_hybrid_wmi` emits a `THINKBOOK_HYBRID_EVENT=pc_mode` uevent. `99-thinkbook-hybrid.rules` triggers `thinkbook-hybrid-display-reset.service`, which runs `/usr/lib/thinkbook-hybrid/retrain-display.sh`.
- `retrain-display.sh` waits past the EC `_QE8` handover window (~1.8 s) and polls both WMI `slate_panel_owner` and the eDP DisplayPort AUX channel (`/dev/drm_dp_aux*`) until the panel responds to Intel, then performs a DPMS off→on cycle (`kscreen-doctor` on KDE Wayland, `Mutter PowerSaveMode` on GNOME Wayland, `wlr-randr` on wlroots, `xset` on X11, or a kernel DRM `detect` probe on TTY) without suspending or locking the session.
- After cycling DPMS, it verifies that DRM reports `connected`/`enabled`/`DPMS=On`, backlight `bl_power=0`, and DPCD power state `0x0600 == 0x01` (D0 active, PSR-safe). If Attempt 1 fails (for example, if keyboard/touchpad input cancels KWin's 500 ms DPMS fade-out), it automatically escalates on Attempts 2–3 to a kernel DRM hotplug disconnect/reconnect cycle (`off` → `detect` on `/sys/class/drm/card*-eDP-*/status`), while guarding against closed-lid/detached/tablet-owned states and restoring both DRM status and DPMS via an exit trap if interrupted.

</details>

---

## EC Firmware & Register Reference (`ITE8380-EC-V1.43` / Compal `LB455`)

Reverse-engineered from the Station's ACPI `DSDT` (`Device (WMTB)` / `EC0`) and the Compal `LB455` Embedded Controller firmware (**ITE8380**, Andes NDS32 core, `ITE8380-EC-V1.43` from BIOS `P8CN47WW`).

<details>
<summary><strong>A. <code>ECTB</code> Shared SRAM Register Map (Host <code>0xFE0B0800</code> / EC SRAM <code>0x080800</code>)</strong></summary>

| Offset | EC SRAM | ACPI Field | Size | Access / Purpose |
| :--- | :--- | :--- | :--- | :--- |
| `0x45`–`0x46` | `0x080845` | *(undocumented)* | 2×8-bit | Internal EC counter/status flags (not exposed in DSDT) |
| `0x60` | `0x080860` | `ABTS` | 8-bit | Docked Android tablet battery percentage (`0`–`100%`), used by EC charging logic |
| `0x61` | `0x080861` | `ATRB` | 8-bit | Android tablet remaining battery / reserved byte (unused by EC) |
| `0x62` | `0x080862` | `ATHS` | 8-bit | Android thermal/hybrid status reported from tablet |
| `0x63` | `0x080863` | `ACMP` | 8-bit | Hybrid camera policy (`Get/SetHybridCameraPolicy`, `0x0B`/`0x0C`) |
| `0x64` | `0x080864` | `AACB` | 8-bit | AI camera blur setting (`Get/SetAICameraBlurSetting`, `0x0D`/`0x0E`) |
| `0x65` | `0x080865` | `AAOP` | 8-bit | Hybrid audio policy (`Get/SetHybridAudioPolicy`, `0x0F`/`0x10`) |
| `0x66` | `0x080866` | `ASTS` | 8-bit | Android system status reported from tablet |
| `0x67`–`0x68` | `0x080867` | `RTNS` | 16-bit | WMI `slate_execution` event payload returned by `_WED(0x83)` (e.g. `0x0107` = PC mode, `0x0207` = Tablet mode, `0x0709` = WinHybridService ready) |
| `0x69` | `0x080869` | `ASPL` | 8-bit | Reserved in DSDT (unused by EC) |
| `0x6A` | `0x08086A` | `AHMS` | 8-bit | Android Hybrid Manager status (`GetHybridManagerStatus`, `0x1A`; `2` when ready) |
| `0x6B` | `0x08086B` | `WHMS` | 8-bit | Windows Hybrid Service status (`SetWinHybridServiceStatus`, `0x1B`) |
| `0x6C`–`0x6D` | `0x08086C` | `STBS` | 16-bit | Docked tablet battery status (`GetSlateBatteryStatus`, `0x20`): low byte = `%` (`0`–`100`), high byte = state (`0x01` charging/AC, `0x02` discharging) |
| `0x70` | `0x080870` | `ACHP` | 8-bit | AC charging policy (`Get/SetACChargingPolicy`, `0x07`/`0x08`) — **unreferenced / dead in EC firmware** |
| `0x71` | `0x080871` | `BOTP` | 8-bit | Base battery output policy (`Get/SetBaseBatteryOutputPolicy`, `0x09`/`0x0A`): `2` = Tablet First (charge to 99%, resume <95%); any value `!= 2` (boot default `3`) = EQ threshold mode |
| `0x72`–`0x73` | `0x080872` | `BOPL` | 16-bit | Base/tablet EQ thresholds (`SetBatteryOutputLevel`, `0x17`): `0x01XX`/`0x02XX` → `base_min_soc` (`0x0818A0`, default `0%`); `0x03XX`/`0x04XX` → `tablet_max_soc` (`0x0818A1`, default `10%`) |
| `0x74` | `0x080874` | `S4PO` | 1-bit | S4 / hibernation flag |
| `0x90` | `0x080890` | *(undocumented)* | 8-bit | Internal EC bitflags (`bit 5` / `bit 6`) |
| `0xA0` | `0x0808A0` | `WKMD` | 8-bit | Hybrid work mode (`1` = PC/Laptop, `2` = Tablet) |
| `0xA1` | `0x0808A1` | `STCS` | 8-bit | Slate connection status (`0` = standby, `1` = detached, `2`/`3` = docked) |
| `0xA2`–`0xA3` | `0x0808A2` | `BIDN` | 16-bit | Random base pairing ID (`GetBaseIdRN`, `0x05`) |
| `0xA4` | `0x0808A4` | `AMIF` | 8-bit | Panel auto-switch animation flag (`Get/SetAnimationFunction`, `0x15`/`0x14`; `1` = off, `2` = on) |
| `0xA5` | `0x0808A5` | *(undocumented)* | 8-bit | **Live cached `AndroidSmartAmpControl` state** (`1` = off, `2` = on); skipped in DSDT |
| `0xA6` | `0x0808A6` | `GPNO` | 8-bit | Current display panel owner (`GetSlatePanelOwner`, `0x13`; `1` = PC/Linux, `2` = Android Tablet) |
| `0xA7` | `0x0808A7` | `RESV` | 8-bit | Tablet dock/charge handshake state (`0x55`, `0x10`, `0xFF`) |
| `0xA8` | `0x0808A8` | `MTPM` | 8-bit | USB MTP & ACM enable (`Get/SetMTPandACM`, `0x1D`/`0x1C`; EC maps `1→0`, `2→1` for Android) |
| `0xA9` | `0x0808A9` | `KSWP` | 8-bit | Smart Key swap (`Get/SetSmartKeySwap`, `0x1F`/`0x1E`; relayed via I2C to `IT5003`) |
| `0xAA` | `0x0808AA` | *(undocumented)* | 8-bit | Internal tablet state byte written by EC |
| `0xB0` | `0x0808B0` | `APSF` | 8-bit | `EVTC` command busy/ack flag (cleared by EC when `0xEC` finishes) |
| `0xB1` | `0x0808B1` | `EVTC` | 8-bit | WMI-to-EC subcommand ID triggered by `ECM1(0xEC, 1)` |
| `0xB2`–`0xB3` | `0x0808B2` | `DATL`/`DATH` | 16-bit | Parameter low/high bytes for `EVTC` command |

</details>

<details>
<summary><strong>B. <code>LENOVO_TB_G5_CTRL</code> WMI Methods (<code>0x01</code>–<code>0x20</code>) &amp; <code>EVTC</code> Codes</strong></summary>

| WMI ID | Method Name | `EVTC` / Action | Notes |
| :--- | :--- | :--- | :--- |
| `0x01` | `GetSlateStatus` | Reads `STCS`/`PAID`/`EDPV` | `1` = detached, `2`/`3` = docked, `0` = standby |
| `0x02` | `SetSlateHybridStatus` | `EVTC = 0x22` → Android | Forwarded over I2C (`0x30`) to tablet |
| `0x03` | `SetSlateSleepStatus` | `EVTC = 0x23` → Android | Forwarded over I2C (`0x30`) to tablet |
| `0x04` | `SetScreenMirrorStatus` | `EVTC = 0x24` → Android | Forwarded over I2C (`0x30`) to tablet |
| `0x05` | `GetBaseIdRN` | Reads `BIDN` | Returns hex string of 16-bit pairing ID |
| `0x06` | `SetBaseIdRN` | SMI `IOB2 = 0xA9` | Resets tablet/base pairing ID (**not exposed** in driver for safety) |
| `0x07`/`0x08` | `Get`/`SetACChargingPolicy` | R/W `ACHP` (`0x70`) | Unused/dead in `ITE8380-EC-V1.43` |
| `0x09`/`0x0A` | `Get`/`SetBaseBatteryOutputPolicy` | R/W `BOTP` (`0x71`) | `2` = Tablet First, `!= 2` (`3`) = EQ threshold mode |
| `0x0B`/`0x0C` | `Get`/`SetHybridCameraPolicy` | Reads `ACMP` / `EVTC = 0x2C` | Forwarded to Android; reads back `0` on tested firmware |
| `0x0D`/`0x0E` | `Get`/`SetAICameraBlurSetting` | Reads `AACB` / `EVTC = 0x2E` | Forwarded to Android; reads back `0` on tested firmware |
| `0x0F`/`0x10` | `Get`/`SetHybridAudioPolicy` | Reads `AAOP` / `EVTC = 0x30` | Forwarded to Android |
| `0x11` | `GetLidStatus` | Reads `EC0.LSTE` | `0xAA` = open, `0x55` = closed |
| `0x12`/`0x13` | `Set`/`GetSlatePanelOwner` | `EVTC = 0x33` / reads `GPNO` | `1` = Linux/PC, `2` = Android Tablet |
| `0x14`/`0x15` | `Set`/`GetAnimationFunction` | `EVTC = 0x34` / reads `AMIF` | `1` = off (recommended on Linux), `2` = Windows transition animation |
| `0x16` | `ForceHibernate` | BIOS no-op (`Return(0)`) | Unimplemented in DSDT |
| `0x17` | `SetBatteryOutputLevel` | Writes `BOPL` (`0x72`–`0x73`) | `0x01XX`/`0x02XX` = base min %, `0x03XX`/`0x04XX` = tablet max % |
| `0x18` | `AndroidStreamingControl` | `EVTC = 0x37` → Android | Android-to-Windows streaming control |
| `0x19` | `AndroidSmartAmpControl` | `EVTC = 0x3B` → `0xA5` + Android | `2` = enable tablet speakers, `1` = release/stop |
| `0x1A` | `GetHybridManagerStatus` | Reads `AHMS` (`0x6A`) | `2` when Android Hybrid Manager is ready |
| `0x1B` | `SetWinHybridServiceStatus` | `EVTC = 0x3F` → `WHMS` + Android | Non-zero also emits `RTNS = 0x0709` via `_QEC` |
| `0x1C`/`0x1D` | `Set`/`GetMTPandACM` | `EVTC = 0x41` / reads `MTPM` | Translates `1→0`, `2→1` before sending to Android |
| `0x1E`/`0x1F` | `Set`/`GetSmartKeySwap` | `EVTC = 0xFE` / reads `KSWP` | Relayed via EC I2C (`0x88`, `0xCC`, sub `0x07`) to `IT5003` MCU |
| `0x20` | `GetSlateBatteryStatus` | Reads `STBS` (`0x6C`–`0x6D`) | Low byte = `%`, high byte = `0x01` charging / `0x02` discharging |

</details>

<details>
<summary><strong>C. Station ACPI <code>EC0</code>, Hardware Fan/PWM, &amp; Internal Bus Registers</strong></summary>

| Address | Space | Description |
| :--- | :--- | :--- |
| `0x06` (`0x080406`) | ACPI `EC0` | **Fan 1 speed (RPM ÷ 100)** — computed from tach `0x00F0181E`–`0x00F0181F` (`2156250 / ticks`, max 7000 RPM). Exposed by `thinkbook_hybrid` `hwmon` (`fan1_input`). |
| `0xFE` (`0x0804FE`) | ACPI `EC0` | **Fan 2 speed (RPM ÷ 100)** — computed from tach `0x00F01820`–`0x00F01821`. Exposed by `thinkbook_hybrid` `hwmon` (`fan2_input`). |
| `0xA3` (`0x0804A3`) | ACPI `EC0` | AC adapter status (`bit 7` = AC plugged in; checked before `BOTP`). |
| `0xCE` (`0x0804CE`) | ACPI `EC0` | Base battery percentage (`RSOC`, mirrored to internal `0x08189D` for EQ mode). |
| `0x00F01804` / `0x00F01809` | EC MMIO | ITE PWM duty-cycle registers for Fan 1 and Fan 2. |
| `0x0818A0` / `0x0818A1` | EC SRAM | Internal EQ battery-sharing thresholds: `base_min_soc` (default `0%`) and `tablet_max_soc` (default `10%`), updated via `BOPL`. |
| `0x080ED0`–`0x080ED2`, `0x080FFE` | EC SRAM | Standard Lenovo `VPC2004` (`ideapad_acpi`) control flags (conservation mode, rapid charge, keyboard backlight, fn-lock, camera power, always-on USB, thermal profile) — already handled natively by mainline `ideapad_acpi`. |
| `0x080C15` (`bit 7`) | EC SRAM | **Full-speed / dust-cleaning fan override** — checked by fan PWM loop (`0x2395E` → `0x0F0DA`). Set via `EC cmd 0x59` sub `0x77` (ON) / `0x76` (OFF). |
| `0x080500` (`bit 7`) + `0x08027A` | EC SRAM | 60-second VPC status timer (`EC cmd 0x59` sub `0xE8` starts `0x3C` = 60 s countdown; `0xE9` cancels). |
| `0x0818E8` / `0x0818E9` | EC SRAM | Hidden `0x7F`-framed tablet I2C notifications (`reg 0x13` on lid/power state; `reg 0x15` via `EC cmd 0x59` sub `0xEB`/`0xEC`). |
| EC Port `0x66` cmds | Host EC | `0x41 0xA1` → `"COMPAL"`, `0x52 0xA0` → `"LB455"`, `0x46` → Fan 1/2 RPM, `0x59` → Lenovo `VPC` dispatcher, `0xDF` (`0x9527`) → Hybrid debug reset, `0xEC` → `WMTB` `EVTC` dispatcher, `0xED` → `IT5003` I2C sub `0x2C`. |
| I2C `addr 0x30` | EC → Android | 12 outbound tablet commands (`0x33`, `0x3B`, `0x3E`, `0x3F`, `0x40`, `0x55`, `0x5C`, `0x64`, `0x70`, `0xAA`, `0xAB`, plus generic `EVTC` relay) + `0x7F` frames (`0x13`, `0x15`). |
| I2C `bus 0, addr 0x88, cmd 0xCC` | EC → `IT5003` | Base keyboard/touchpad MCU bridge: sub `0x07` (`KSWP` Smart Key swap), `0x2C` (`EC cmd 0xED`), `0x3A` (`EC cmd 0x5A`), `0x03`, `0x0A`, `0x2D`. |

</details>

---

## License

GPL-2.0-only — see [LICENSE](LICENSE).
