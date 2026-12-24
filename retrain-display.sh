#!/usr/bin/env bash
# Retrain the internal eDP panel after the ThinkBook Plus Gen 5 Hybrid EC
# switches the display mux back from Android Tablet mode to the Intel GPU.
#
# Resilience measures:
#  - Exclusive lock (/run/thinkbook-hybrid-retrain.lock) to prevent overlapping runs.
#  - Hardware preconditions: aborts cleanly if tablet is detached, lid is closed,
#    or display ownership returned to Android.
#  - Waits past EC _QE8's ~1.5s internal handover window, then polls WMI panel
#    ownership and the eDP DisplayPort AUX channel (/dev/drm_dp_aux*).
#  - Bounded timeouts on all compositor/AUX calls + EXIT trap so a failure or
#    signal can never leave the display stuck in DPMS Off.
#  - Confirms the panel actually entered DPMS Off / disabled before turning it
#    back On, then polls DRM (status/enabled/dpms/bl_power) and DPCD D0 power
#    state (0x0600 == 0x01; PSR-safe) with progressive-backoff retries.
set -euo pipefail
shopt -s nullglob

readonly LOCK_FILE="/run/thinkbook-hybrid-retrain.lock"
readonly MAX_ATTEMPTS=3
readonly MIN_HANDOVER_STEPS=6      # 6 * 0.3s = 1.8s (past EC _QE8's 1.5s window)
readonly AUX_POLL_STEPS=16         # 16 * 0.25s = 4.0s max wait for AUX handover
readonly CMD_TIMEOUT="5s"

declare -a DPMS_RESTORE_CMD=()
DRM_RESTORE_STATUS=""

log() {
    if command -v logger >/dev/null 2>&1; then
        logger -t thinkbook-hybrid -- "$*" || true
    fi
    if [[ -t 2 ]]; then
        echo "thinkbook-hybrid: $*" >&2
    fi
}

run_with_timeout() {
    local secs="$1"
    shift
    if command -v timeout >/dev/null 2>&1; then
        timeout "${secs}" "$@"
    else
        "$@"
    fi
}

cleanup() {
    if [[ -n "${DRM_RESTORE_STATUS}" && -w "${DRM_RESTORE_STATUS}" ]]; then
        log "Restoring DRM connector status to detect on early exit"
        echo detect > "${DRM_RESTORE_STATUS}" 2>/dev/null || true
        DRM_RESTORE_STATUS=""
    fi
    if [[ "${#DPMS_RESTORE_CMD[@]}" -gt 0 ]]; then
        log "Restoring display power on early exit"
        run_with_timeout "${CMD_TIMEOUT}" "${DPMS_RESTORE_CMD[@]}" >/dev/null 2>&1 || true
        DPMS_RESTORE_CMD=()
    fi
}
trap cleanup EXIT
trap 'exit 130' INT
trap 'exit 143' TERM

acquire_lock() {
    command -v flock >/dev/null 2>&1 || return 0
    [[ -w /run ]] || return 0
    exec 9>"${LOCK_FILE}"
    if ! flock -n 9; then
        log "Another retrain instance is already running, exiting"
        exit 0
    fi
}

find_edp_dir() {
    local d
    for d in /sys/class/drm/card*-eDP-*; do
        [[ -d "${d}" ]] && { echo "${d}"; return 0; }
    done
    return 1
}

find_edp_aux() {
    local edp_dir="$1"
    local a dev
    for a in "${edp_dir}"/drm_dp_aux*; do
        [[ -d "${a}" ]] || continue
        dev="/dev/$(basename "${a}")"
        [[ -c "${dev}" ]] && { echo "${dev}"; return 0; }
    done
    # Load drm_dp_aux_dev on distros where it is not preloaded
    if command -v modprobe >/dev/null 2>&1; then
        modprobe -q drm_dp_aux_dev 2>/dev/null || true
        sleep 0.1
        for a in "${edp_dir}"/drm_dp_aux*; do
            [[ -d "${a}" ]] || continue
            dev="/dev/$(basename "${a}")"
            [[ -c "${dev}" ]] && { echo "${dev}"; return 0; }
        done
    fi
    return 1
}

find_wmi_dir() {
    local d
    for d in /sys/bus/wmi/devices/E8FFBD48-5673-1B2D-816F-C01E972A130E*; do
        [[ -d "${d}" && -r "${d}/slate_panel_owner" ]] && { echo "${d}"; return 0; }
    done
    return 1
}

# Checks whether the hardware state still warrants retraining the Linux eDP panel.
# Returns 0 to proceed, 1 if we should abort cleanly.
should_proceed() {
    local wmi_dir="${1:-}"
    local val

    if [[ -n "${wmi_dir}" ]]; then
        if [[ -r "${wmi_dir}/slate_status" ]]; then
            val="$(cat "${wmi_dir}/slate_status" 2>/dev/null || echo "")"
            if [[ "${val}" == "1" ]]; then
                log "Tablet detached (slate_status=1), aborting retrain"
                return 1
            fi
        fi

        if [[ -r "${wmi_dir}/slate_panel_owner" ]]; then
            val="$(cat "${wmi_dir}/slate_panel_owner" 2>/dev/null || echo "")"
            if [[ -n "${val}" && "${val}" != "1" ]]; then
                log "Display owned by tablet (owner=${val}), aborting retrain"
                return 1
            fi
        fi

        if [[ -r "${wmi_dir}/lid_status" ]]; then
            val="$(cat "${wmi_dir}/lid_status" 2>/dev/null || echo "")"
            if [[ "${val}" == "closed" ]]; then
                log "Lid is closed, aborting retrain"
                return 1
            fi
        fi
    fi

    return 0
}

# Reads DPCD revision (0x0000) and power state (0x0600) from /dev/drm_dp_aux*.
# Prints "<rev_hex> <pwr_hex>" and returns 0 if AUX responds with rev != 0.
# Returns 2 if python3 is unavailable (caller skips DPCD check gracefully).
read_dpcd_state() {
    local aux_dev="$1"
    command -v python3 >/dev/null 2>&1 || return 2
    run_with_timeout 3s python3 -c '
import os, sys
try:
    fd = os.open(sys.argv[1], os.O_RDONLY)
    try:
        rev_b = os.pread(fd, 1, 0x0000)
        pwr_b = os.pread(fd, 1, 0x0600)
    finally:
        os.close(fd)
    if len(rev_b) != 1 or len(pwr_b) != 1:
        sys.exit(1)
    rev, pwr = rev_b[0], pwr_b[0]
    print(f"{rev:02x} {pwr:02x}")
    sys.exit(0 if rev != 0 else 1)
except (OSError, IndexError):
    sys.exit(1)
' "${aux_dev}" 2>/dev/null
}

wait_for_aux_ready() {
    local aux_dev="${1:-}"
    local wmi_dir="${2:-}"
    local i owner_ok aux_ok owner rc

    for ((i = 1; i <= AUX_POLL_STEPS; i++)); do
        should_proceed "${wmi_dir}" || return 1

        owner_ok=1
        aux_ok=1

        if [[ -n "${wmi_dir}" && -r "${wmi_dir}/slate_panel_owner" ]]; then
            owner="$(cat "${wmi_dir}/slate_panel_owner" 2>/dev/null || echo "")"
            [[ "${owner}" == "1" ]] || owner_ok=0
        fi

        if [[ -n "${aux_dev}" ]]; then
            rc=0
            read_dpcd_state "${aux_dev}" >/dev/null || rc=$?
            # rc == 2 means python3 unavailable -> do not stall waiting on AUX
            [[ "${rc}" -eq 0 || "${rc}" -eq 2 ]] || aux_ok=0
        fi

        if [[ "${owner_ok}" -eq 1 && "${aux_ok}" -eq 1 ]]; then
            return 0
        fi
        sleep 0.25
    done

    log "Warning: eDP handover check timed out (attempting retrain anyway)"
    return 0
}

wait_for_handover() {
    local aux_dev="${1:-}"
    local wmi_dir="${2:-}"
    local i

    # Wait past EC _QE8's Sleep(1000)+Sleep(500) handover window while still
    # checking preconditions in case the user switches back or closes the lid.
    for ((i = 1; i <= MIN_HANDOVER_STEPS; i++)); do
        should_proceed "${wmi_dir}" || return 1
        sleep 0.3
    done

    wait_for_aux_ready "${aux_dev}" "${wmi_dir}"
}

# Waits until DRM confirms the eDP pipe actually powered off or disabled
# (up to max_steps * 0.1s), followed by a short 0.3s settle before restoring.
# Returns 0 if panel actually went off/disabled, 1 if it stayed active.
wait_for_panel_off() {
    local edp_dir="${1:-}"
    local max_steps="${2:-12}"
    local i dpms enabled

    if [[ -z "${edp_dir}" ]]; then
        sleep 0.6
        return 0
    fi

    for ((i = 1; i <= max_steps; i++)); do
        dpms="$(cat "${edp_dir}/dpms" 2>/dev/null || echo "")"
        enabled="$(cat "${edp_dir}/enabled" 2>/dev/null || echo "")"
        if [[ ( -n "${dpms}" && "${dpms}" != "On" ) || "${enabled}" == "disabled" ]]; then
            sleep 0.3
            return 0
        fi
        sleep 0.1
    done

    log "Notice: eDP did not enter Off/disabled within ${max_steps}00ms (DPMS may have been cancelled by input)"
    sleep 0.3
    return 1
}

# Lists /run/user/<uid> directories, prioritizing active graphical logind sessions.
get_candidate_runtime_dirs() {
    local -a dirs=()
    local seen=" "
    local sid uid state class rdir

    if command -v loginctl >/dev/null 2>&1; then
        while read -r sid uid _rest; do
            [[ -n "${sid}" && -n "${uid}" ]] || continue
            state="$(run_with_timeout 2s loginctl show-session "${sid}" -p State --value 2>/dev/null || true)"
            class="$(run_with_timeout 2s loginctl show-session "${sid}" -p Class --value 2>/dev/null || true)"
            if [[ "${state}" == "active" && ( "${class}" == "user" || "${class}" == "greeter" ) ]]; then
                rdir="/run/user/${uid}"
                if [[ -d "${rdir}" && "${seen}" != *" ${rdir} "* ]]; then
                    dirs+=("${rdir}")
                    seen+="${rdir} "
                fi
            fi
        done < <(run_with_timeout 2s loginctl list-sessions --no-legend 2>/dev/null || true)
    fi

    for rdir in /run/user/*; do
        [[ -d "${rdir}" ]] || continue
        if [[ "${seen}" != *" ${rdir} "* ]]; then
            dirs+=("${rdir}")
            seen+="${rdir} "
        fi
    done

    if [[ "${#dirs[@]}" -gt 0 ]]; then
        printf '%s\n' "${dirs[@]}"
    fi
}

find_xauthority() {
    local user="$1"
    local uid home xauth
    uid="$(id -u "${user}" 2>/dev/null || true)"
    if [[ -n "${uid}" ]]; then
        for xauth in "/run/user/${uid}"/xauth_* "/run/user/${uid}/Xauthority" "/run/user/${uid}/gdm/Xauthority"; do
            [[ -r "${xauth}" ]] && { echo "${xauth}"; return 0; }
        done
    fi
    home="$(getent passwd "${user}" 2>/dev/null | cut -d: -f6 || true)"
    if [[ -n "${home}" && -r "${home}/.Xauthority" ]]; then
        echo "${home}/.Xauthority"
        return 0
    fi
    return 1
}

trigger_drm_detect() {
    local edp_dir="${1:-}"
    if [[ -n "${edp_dir}" && -w "${edp_dir}/status" ]]; then
        echo detect > "${edp_dir}/status" 2>/dev/null || true
    fi
}

# Unstoppable fallback: forces a kernel DRM hotplug disconnect/reconnect on eDP
# (bypasses KWin's 500ms DPMS fade animation and cannot be cancelled by input).
cycle_drm_hotplug() {
    local edp_dir="${1:-}"
    local edp_name="${2:-eDP-1}"

    if [[ -z "${edp_dir}" || ! -w "${edp_dir}/status" ]]; then
        return 1
    fi

    log "Escalating: forcing kernel DRM hotplug off->detect on ${edp_name}"
    DRM_RESTORE_STATUS="${edp_dir}/status"
    echo off > "${edp_dir}/status" 2>/dev/null || { DRM_RESTORE_STATUS=""; return 1; }
    wait_for_panel_off "${edp_dir}" 20 || true
    echo detect > "${edp_dir}/status" 2>/dev/null || true
    DRM_RESTORE_STATUS=""
    return 0
}

cycle_dpms() {
    local edp_dir="${1:-}"
    local edp_name="${2:-eDP-1}"
    local runtime_dir sock wayland_disp user dbus_addr xsock disp xauth

    # Wayland sessions (KDE Plasma, GNOME Mutter, or wlroots compositors)
    while IFS= read -r runtime_dir; do
        [[ -n "${runtime_dir}" ]] || continue
        for sock in "${runtime_dir}"/wayland-*; do
            [[ -S "${sock}" ]] || continue
            wayland_disp="$(basename "${sock}")"
            user="$(stat -c '%U' "${sock}")"
            dbus_addr="unix:path=${runtime_dir}/bus"

            # 1. KDE Plasma (KWin Wayland)
            if command -v kscreen-doctor >/dev/null 2>&1 &&
               run_with_timeout "${CMD_TIMEOUT}" runuser -u "${user}" -- env \
                   LC_ALL=C.UTF-8 \
                   XDG_RUNTIME_DIR="${runtime_dir}" \
                   WAYLAND_DISPLAY="${wayland_disp}" \
                   kscreen-doctor --dpms off >/dev/null 2>&1; then
                DPMS_RESTORE_CMD=(
                    runuser -u "${user}" -- env
                    LC_ALL=C.UTF-8
                    XDG_RUNTIME_DIR="${runtime_dir}"
                    WAYLAND_DISPLAY="${wayland_disp}"
                    kscreen-doctor --dpms on
                )
                log "Retraining ${edp_name} via kscreen-doctor DPMS cycle for ${user} (${wayland_disp})"
                wait_for_panel_off "${edp_dir}" || true
                run_with_timeout "${CMD_TIMEOUT}" "${DPMS_RESTORE_CMD[@]}" >/dev/null 2>&1 || true
                DPMS_RESTORE_CMD=()
                return 0
            fi

            # 2. GNOME (Mutter Wayland)
            if [[ -S "${runtime_dir}/bus" ]] && command -v busctl >/dev/null 2>&1 &&
               run_with_timeout "${CMD_TIMEOUT}" runuser -u "${user}" -- env \
                   XDG_RUNTIME_DIR="${runtime_dir}" \
                   DBUS_SESSION_BUS_ADDRESS="${dbus_addr}" \
                   busctl --user set-property org.gnome.Mutter.DisplayConfig \
                   /org/gnome/Mutter/DisplayConfig org.gnome.Mutter.DisplayConfig \
                   PowerSaveMode i 1 >/dev/null 2>&1; then
                DPMS_RESTORE_CMD=(
                    runuser -u "${user}" -- env
                    XDG_RUNTIME_DIR="${runtime_dir}"
                    DBUS_SESSION_BUS_ADDRESS="${dbus_addr}"
                    busctl --user set-property org.gnome.Mutter.DisplayConfig
                    /org/gnome/Mutter/DisplayConfig org.gnome.Mutter.DisplayConfig
                    PowerSaveMode i 0
                )
                log "Retraining ${edp_name} via GNOME Mutter PowerSaveMode for ${user} (${wayland_disp})"
                wait_for_panel_off "${edp_dir}" || true
                run_with_timeout "${CMD_TIMEOUT}" "${DPMS_RESTORE_CMD[@]}" >/dev/null 2>&1 || true
                DPMS_RESTORE_CMD=()
                return 0
            fi

            # 3. wlroots compositors (Sway, Hyprland, etc.)
            if command -v wlr-randr >/dev/null 2>&1 &&
               run_with_timeout "${CMD_TIMEOUT}" runuser -u "${user}" -- env \
                   XDG_RUNTIME_DIR="${runtime_dir}" \
                   WAYLAND_DISPLAY="${wayland_disp}" \
                   wlr-randr --output "${edp_name}" --off >/dev/null 2>&1; then
                DPMS_RESTORE_CMD=(
                    runuser -u "${user}" -- env
                    XDG_RUNTIME_DIR="${runtime_dir}"
                    WAYLAND_DISPLAY="${wayland_disp}"
                    wlr-randr --output "${edp_name}" --on
                )
                log "Retraining ${edp_name} via wlr-randr for ${user} (${wayland_disp})"
                wait_for_panel_off "${edp_dir}" || true
                run_with_timeout "${CMD_TIMEOUT}" "${DPMS_RESTORE_CMD[@]}" >/dev/null 2>&1 || true
                DPMS_RESTORE_CMD=()
                return 0
            fi
        done
    done < <(get_candidate_runtime_dirs)

    # 4. Fallback for X11 sessions
    if command -v xset >/dev/null 2>&1; then
        for xsock in /tmp/.X11-unix/X*; do
            [[ -S "${xsock}" ]] || continue
            disp=":${xsock##*X}"
            user="$(stat -c '%U' "${xsock}")"
            xauth="$(find_xauthority "${user}" || true)"
            local -a xenv=(DISPLAY="${disp}")
            [[ -n "${xauth}" ]] && xenv+=(XAUTHORITY="${xauth}")

            if run_with_timeout "${CMD_TIMEOUT}" runuser -u "${user}" -- env \
                "${xenv[@]}" xset dpms force off >/dev/null 2>&1; then
                DPMS_RESTORE_CMD=(
                    runuser -u "${user}" -- env
                    "${xenv[@]}" xset dpms force on
                )
                log "Retraining ${edp_name} via xset DPMS cycle for ${user} (${disp})"
                wait_for_panel_off "${edp_dir}" || true
                run_with_timeout "${CMD_TIMEOUT}" "${DPMS_RESTORE_CMD[@]}" >/dev/null 2>&1 || true
                DPMS_RESTORE_CMD=()
                return 0
            fi
        done
    fi

    # 5. Kernel DRM re-probe fallback (e.g., Linux VT / no graphical session)
    if [[ -n "${edp_dir}" && -w "${edp_dir}/status" ]]; then
        log "No graphical compositor responded; triggering kernel DRM detect on ${edp_name}"
        trigger_drm_detect "${edp_dir}"
        return 0
    fi

    log "Warning: no display session or DRM connector available to retrain"
    return 1
}

# Polls up to 1.5s after DPMS On for the panel to reach a healthy active state:
# DRM connected + enabled + DPMS On + backlight unblanked + DPCD D0 (0x0600=0x01).
# Note: DPCD lane status (0x0202) is intentionally not checked because PSR/PSR2
# powers down link lanes on static OLED frames.
verify_display_active() {
    local edp_dir="${1:-}"
    local aux_dev="${2:-}"
    local i reason status enabled dpms bl_file bl_power state rev pwr rc

    for ((i = 1; i <= 10; i++)); do
        reason=""

        if [[ -n "${edp_dir}" ]]; then
            if [[ -r "${edp_dir}/status" ]]; then
                status="$(cat "${edp_dir}/status" 2>/dev/null || echo "")"
                [[ "${status}" == "connected" ]] || reason="status=${status}"
            fi
            if [[ -z "${reason}" && -r "${edp_dir}/enabled" ]]; then
                enabled="$(cat "${edp_dir}/enabled" 2>/dev/null || echo "")"
                [[ "${enabled}" == "enabled" ]] || reason="enabled=${enabled}"
            fi
            if [[ -z "${reason}" && -r "${edp_dir}/dpms" ]]; then
                dpms="$(cat "${edp_dir}/dpms" 2>/dev/null || echo "")"
                [[ "${dpms}" == "On" ]] || reason="dpms=${dpms}"
            fi
            if [[ -z "${reason}" ]]; then
                for bl_file in "${edp_dir}"/*/bl_power; do
                    [[ -r "${bl_file}" ]] || continue
                    bl_power="$(cat "${bl_file}" 2>/dev/null || echo "")"
                    if [[ -n "${bl_power}" && "${bl_power}" != "0" ]]; then
                        reason="bl_power=${bl_power}"
                    fi
                    break
                done
            fi
        fi

        rev=""
        pwr=""
        if [[ -z "${reason}" && -n "${aux_dev}" ]]; then
            rc=0
            state="$(read_dpcd_state "${aux_dev}")" || rc=$?
            if [[ "${rc}" -eq 0 ]]; then
                read -r rev pwr <<< "${state}"
                if [[ "${pwr}" != "01" ]]; then
                    reason="DPCD rev=0x${rev} pwr=0x${pwr} (expected 0x01 D0)"
                fi
            elif [[ "${rc}" -eq 1 ]]; then
                reason="eDP AUX (${aux_dev}) did not respond"
            fi
        fi

        if [[ -z "${reason}" ]]; then
            if [[ -n "${rev}" ]]; then
                log "Verified eDP active (DPMS=On, DPCD rev=0x${rev}, pwr=0x${pwr})"
            else
                log "Verified eDP active (DPMS=On)"
            fi
            return 0
        fi

        sleep 0.25
    done

    log "Verify failed: ${reason}"
    return 1
}

main() {
    acquire_lock

    local edp_dir edp_name aux_dev wmi_dir attempt backoff
    edp_dir="$(find_edp_dir || true)"
    edp_name="eDP-1"
    aux_dev=""
    if [[ -n "${edp_dir}" ]]; then
        edp_name="$(basename "${edp_dir}")"
        edp_name="${edp_name#card*-}"
        aux_dev="$(find_edp_aux "${edp_dir}" || true)"
    fi
    wmi_dir="$(find_wmi_dir || true)"

    wait_for_handover "${aux_dev}" "${wmi_dir}" || exit 0

    for ((attempt = 1; attempt <= MAX_ATTEMPTS; attempt++)); do
        should_proceed "${wmi_dir}" || exit 0

        if [[ "${attempt}" -eq 1 ]]; then
            if cycle_dpms "${edp_dir}" "${edp_name}" && verify_display_active "${edp_dir}" "${aux_dev}"; then
                exit 0
            fi
        else
            # Escalate to kernel DRM hotplug off->detect if DPMS failed (e.g., KWin
            # cancelled DPMS Off due to keyboard/touchpad activity during fade-out).
            wait_for_aux_ready "${aux_dev}" "${wmi_dir}" || exit 0
            if cycle_drm_hotplug "${edp_dir}" "${edp_name}" && verify_display_active "${edp_dir}" "${aux_dev}"; then
                exit 0
            fi
        fi

        if [[ "${attempt}" -lt "${MAX_ATTEMPTS}" ]]; then
            backoff="${attempt}"
            log "eDP retrain attempt ${attempt}/${MAX_ATTEMPTS} failed, retrying in ${backoff}s..."
            sleep "${backoff}"
        fi
    done

    log "Warning: eDP verification did not pass after ${MAX_ATTEMPTS} attempts"
}

main "$@"
