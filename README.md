# Lenovo ThinkBook Plus Gen 5 Hybrid (21N9) — Linux Fixes & WMI Driver

[![License: GPL v2](https://img.shields.io/badge/License-GPL--2.0--only-blue.svg)](LICENSE)
[![Linux Kernel](https://img.shields.io/badge/Linux-6.10%2B%20%2F%207.x-brightgreen.svg)](#requirements)
[![Distros](https://img.shields.io/badge/Distros-Arch%20%7C%20CachyOS%20%7C%20Fedora%20%7C%20Ubuntu-orange.svg)](#installation)

Complete native Linux fix for the **Lenovo ThinkBook Plus Gen 5 Hybrid** (**ThinkBook Plus G5 Hybrid**, model **`21N9`**, 14" Intel Core Ultra Meteor Lake-P Station + detachable Android Hybrid Tab, audio subsystem ID **`17aa:38fd`**).

Fixes **no sound on base speakers**, **silent docked tablet speakers**, **black screen & popup when switching back from Android Tablet mode**, and exposes native Linux **WMI hardware controls** (tablet battery %, battery sharing mode, software Tablet switch) via DKMS and a guided CLI.

---

## Problems Fixed

| Problem on Linux | Root Cause | How This Repo Fixes It |
| :--- | :--- | :--- |
| **No sound from base (Station) speakers** on cold boot or after sleep/Tablet mode (`tasdevice_prmg_load: Firmware is NULL`) | Mainline `alc269.c` maps `17aa:38fd` to `TIAS2781` instead of `TXNW2781`, so `TAS2XXX38FD.bin` never loads | `modprobe.d` quirk (`thinkbook-tas2781.conf`) sets `hda_model=17aa:391f` |
| **Docked Android tablet speakers stay silent** (audio only plays from laptop base, unlike Windows dual-speaker output) | Tablet Smart AMP stays muted until EC WMI `LENOVO_TB_G5_CTRL` receives `AndroidSmartAmpControl(2)` | DKMS driver (`thinkbook_hybrid_wmi`) auto-enables on boot/resume/lid-open/mode-switch and releases on sleep/shutdown |
| **Screen stays black after switching back from Android Tablet mode** until closing & reopening the lid | EC muxes `eDP-1` away from Intel `i915` to Android and back without triggering an eDP link retrain | WMI `pc_mode` uevent + udev/systemd runs a quick DPMS off→on retrain (KDE, GNOME, wlroots, X11) |
| **Spurious "Only use built-in screen" / Display Switch popup** after returning from Tablet mode | EC fires `Notify(GFX0, 0x81)`, causing `acpi_video` (`Video Bus`) to emit `KEY_SWITCHVIDEOMODE` | `modprobe.d` quirk (`thinkbook-hybrid-video.conf`) sets `options video report_key_events=2` |
| **No Linux control for Hybrid Center features** (tablet battery %, Tablet First vs. Equalize battery sharing, software Tablet switch) | Mainline Linux has no driver for `LENOVO_TB_G5_CTRL` (`E8FFBD48-5673-1B2D-816F-C01E972A130E`) | Sysfs controls + interactive guided CLI (`thinkbook-hybrid`) |

Volume control (PipeWire / WirePlumber / PulseAudio) controls **both** the Station and docked Tablet speakers together, and DKMS rebuilds the kernel module automatically on every kernel update.

### Contents
- [Requirements](#requirements)
- [Installation (Arch/CachyOS, Fedora, Ubuntu/Debian)](#installation)
- [Verify It's Working](#verify-its-working)
- [Using the Guided CLI (`thinkbook-hybrid`)](#using-the-guided-cli-thinkbook-hybrid)
- [Camera Tips (Tablet Back Camera & IR Face Unlock)](#camera-tips-tablet-back-camera--ir-face-unlock)
- [Troubleshooting](#troubleshooting)
- [Uninstall](#uninstall)
- [WMI Sysfs Controls](#wmi-sysfs-controls)
- [How It Works (Technical Details)](#how-it-works-technical-details)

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

# 4. Live WMI status, decoded tablet battery %, and speaker state
thinkbook-hybrid status

# 5. Kernel log check (should show TXNW2781 bound + "AndroidSmartAmpControl(2) -> 1")
sudo dmesg | grep -iE "TXNW2781|thinkbook-hybrid-wmi"
```

---

## Using the Guided CLI (`thinkbook-hybrid`)

Run `thinkbook-hybrid` with no arguments for an interactive menu that shows live hardware status (including decoded tablet battery %) and walks you through audio, battery sharing, display switching, and advanced WMI settings (automatically prompting via `sudo` only when saving a change):

```bash
thinkbook-hybrid
```

Direct subcommands are also available for scripts and desktop shortcuts (e.g. KDE Plasma / GNOME):

```bash
thinkbook-hybrid status                # Show dock state, tablet battery %, audio & policy status
thinkbook-hybrid speakers on           # Enable / re-trigger docked tablet speakers
thinkbook-hybrid speakers auto-on      # Enable automatic recovery (default)
thinkbook-hybrid battery tablet-first  # Base battery prioritizes charging the tablet
thinkbook-hybrid battery eq            # Base & tablet batteries discharge evenly
thinkbook-hybrid tablet                # Switch display to Android Tablet mode (add --yes to skip prompt)
```

---

## Camera Tips (Tablet Back Camera & IR Face Unlock)

These work with mainline Linux drivers (no extra module required), but have two quirks worth knowing on the ThinkBook Plus Gen 5 Hybrid:

- **Docked tablet rear camera (`17ef:7ebf`, UVC webcam) shows a grey padlock icon:** That padlock frame is Android's built-in privacy placeholder whenever the Android tablet is locked. Switch to Android Tablet mode once, unlock Android, and switch back to Linux — the live camera feed will work at `1280×720` (YUYV) and `1920×1080` (MJPEG). Note that Android takes ~1 s to wake up the rear sensor on stream start; browsers, OBS, `mpv`, and `ffplay` wait cleanly, while GNOME Snapshot's `jpegparse` may abort during warm-up.
- **Front Infrared (IR) camera (`04f2:b7f5`) for face unlock (Howdy):** Both the IR sensor (`Y800`) and IR emitter LED work out of the box on Linux. Because `/dev/video*` numbers shift when switching Tablet mode, use the stable `by-path` device in Howdy:
  ```text
  /dev/v4l/by-path/pci-0000:00:14.0-usb-0:8:1.2-video-index0
  ```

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
sudo rmmod thinkbook_hybrid_wmi
sudo dkms remove thinkbook-hybrid-wmi/1.2.0 --all
sudo rm -rf /usr/src/thinkbook-hybrid-wmi-1.2.0 \
    /etc/modules-load.d/thinkbook-hybrid-wmi.conf \
    /etc/modprobe.d/thinkbook-tas2781.conf \
    /etc/modprobe.d/thinkbook-hybrid-video.conf \
    /etc/udev/rules.d/99-thinkbook-hybrid.rules \
    /etc/systemd/system/thinkbook-hybrid-display-reset.service \
    /usr/lib/thinkbook-hybrid \
    /usr/local/bin/thinkbook-hybrid
sudo udevadm control --reload-rules
sudo systemctl daemon-reload
```

---

## WMI Sysfs Controls

All controls are exposed directly by the kernel driver under `/sys/bus/wmi/devices/E8FFBD48-5673-1B2D-816F-C01E972A130E-22/` (the trailing `-22` instance suffix may vary slightly depending on BIOS version; `thinkbook-hybrid` detects it automatically).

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
  - **High byte (`(val >> 8) & 0xFF`):** power state (`0x01` = Charging / AC, `0x02` = Discharging).
  For example, `0x0164` = 100% Charging/AC and `0x0264` = 100% Discharging. `thinkbook-hybrid status` decodes this automatically.
- **`lid_status`** (`RO`)
  Reports the hardware lid sensor state (`GetLidStatus`, `0x11`) as `open` (raw `0xAA`) or `closed` (raw `0x55`).
- **`hybrid_manager_status`** (`RO`)
  Reads the EC's `AHMS` register (`GetHybridManagerStatus`, `0x1A`), reflecting the Android-side Hybrid Manager state (typically `2` when ready and docked).
- **`animation_function`** (`RW`, values: `0`–`2`)
  Reads/writes the EC's `AMIF` panel auto-switch flag (`Get/SetAnimationFunction`, `0x15` / `0x14`). Keep at `1` on Linux (`2` is only used by Windows' `HybridAnimation.exe` transition video).

### Power & Battery Sharing Policies

These mirror the dual-battery power settings found in Lenovo Hybrid Center on Windows, which persist in the EC and otherwise cannot be changed from Linux:

- **`base_battery_output_policy`** (`RW`, values: `0`–`255`)
  Controls how the Station battery shares power with the docked tablet while running on battery (`Get/SetBaseBatteryOutputPolicy`, `0x09` / `0x0A`):
  - `2` — **Tablet First mode:** the base battery prioritizes charging the docked tablet so it stays topped up before undocking.
  - `3` — **Equalize (EQ) mode:** the base and tablet batteries discharge evenly together for balanced laptop runtime.
- **`ac_charging_policy`** (`RW`, values: `0`–`255`, *experimental*)
  Reads/writes the EC's `ACHP` register (`Get/SetACChargingPolicy`, `0x07` / `0x08`). Unused by Lenovo's Windows Hybrid Center UI; non-zero values are unverified.
- **`battery_output_level`** (`WO`, values: `0`–`100`, *experimental*)
  Writes the EC's `BOPL` register (`SetBatteryOutputLevel`, `0x17`). Write-only and unused by Lenovo's Windows Hybrid Center UI; exact EC behavior is unverified.

### Peripherals & Hotkeys

- **`hybrid_camera_policy`** (`RW`, values: `0`–`255`)
  Reads/writes the EC's `ACMP` register (`Get/SetHybridCameraPolicy`, `0x0B` / `0x0C`). Note: Android firmware on tested units leaves `ACMP` at `0`.
- **`mtp_and_acm`** (`RW`, values: `0`–`255`)
  Reads/writes the EC's `MTPM` register (`Get/SetMTPandACM`, `0x1D` / `0x1C`), controlling whether the docked tablet exposes its USB MTP and CDC-ACM (`/dev/ttyACM0`) interfaces.
- **`smart_key_swap`** (`RW`, values: `0`–`255`)
  Reads/writes the EC's `KSWP` register (`Get/SetSmartKeySwap`, `0x1F` / `0x1E`), controlling firmware Smart Key / mode-switch hotkey swap behavior.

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
- After cycling DPMS, it verifies that DRM reports `connected`/`enabled`/`DPMS=On`, backlight `bl_power=0`, and DPCD power state `0x0600 == 0x01` (D0 active, PSR-safe), automatically retrying up to 3 times with progressive backoff if needed, while guarding against closed-lid/detached/tablet-owned states and restoring display power via an exit trap if interrupted.

</details>

---

## License

GPL-2.0-only — see [LICENSE](LICENSE).
