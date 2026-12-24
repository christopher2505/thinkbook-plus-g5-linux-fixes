#!/usr/bin/env bash
set -euo pipefail
shopt -s nullglob

PKG_NAME="thinkbook-hybrid-wmi"
PKG_VER="1.4.0"
SRC_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
DST_DIR="/usr/src/${PKG_NAME}-${PKG_VER}"

usage() {
    cat <<EOF
Usage: sudo bash $0 [OPTIONS]

Install, upgrade, or uninstall the Lenovo ThinkBook Plus Gen 5 Hybrid (21N9)
DKMS driver, display-switch helper, persistent-settings hook, and CLI tool.

Options:
  --uninstall, -u   Remove the DKMS module and installed helper/config files
                    (keeps /etc/thinkbook-hybrid.conf unless --purge is set)
  --purge           With --uninstall, also remove /etc/thinkbook-hybrid.conf
                    and /etc/modprobe.d/thinkbook-tas2781.conf
  --help, -h        Show this help message
EOF
}

ACTION="install"
PURGE=0
for arg in "$@"; do
    case "${arg}" in
        --uninstall|-u)
            ACTION="uninstall"
            ;;
        --purge)
            PURGE=1
            ;;
        --help|-h)
            usage
            exit 0
            ;;
        *)
            echo "Unknown option: ${arg}" >&2
            usage >&2
            exit 2
            ;;
    esac
done

if [[ "${EUID}" -ne 0 ]]; then
    echo "Please run as root: sudo bash $0 $*" >&2
    exit 1
fi

remove_all_dkms_versions() {
    local ver found=0
    if command -v dkms >/dev/null 2>&1; then
        while IFS= read -r ver; do
            [[ -n "${ver}" ]] || continue
            found=1
            echo "Removing DKMS registration ${PKG_NAME}/${ver}..."
            dkms remove -m "${PKG_NAME}" -v "${ver}" --all || true
        done < <(
            dkms status "${PKG_NAME}" 2>/dev/null \
                | sed -nE "s|^${PKG_NAME}[/,][[:space:]]*([^,:[:space:]]+).*|\1|p" \
                | sort -u
        )
    fi

    local src_dir
    for src_dir in /usr/src/"${PKG_NAME}"-*; do
        [[ -d "${src_dir}" ]] || continue
        echo "Removing ${src_dir}..."
        rm -rf "${src_dir}"
    done

    return 0
}

do_uninstall() {
    if lsmod | grep -q '^thinkbook_hybrid_wmi\b'; then
        echo "Unloading thinkbook_hybrid_wmi..."
        rmmod thinkbook_hybrid_wmi || true
    fi

    remove_all_dkms_versions

    rm -f \
        /etc/modules-load.d/thinkbook-hybrid-wmi.conf \
        /etc/modprobe.d/thinkbook-hybrid-video.conf \
        /etc/udev/rules.d/99-thinkbook-hybrid.rules \
        /etc/systemd/system/thinkbook-hybrid-display-reset.service \
        /etc/systemd/system/thinkbook-hybrid-apply.service \
        /usr/lib/systemd/system-sleep/thinkbook-hybrid-apply \
        /usr/lib/thinkbook-hybrid/retrain-display.sh \
        /usr/local/bin/thinkbook-hybrid
    rmdir --ignore-fail-on-non-empty /usr/lib/thinkbook-hybrid 2>/dev/null || true

    if [[ -f /etc/modprobe.d/thinkbook-tas2781.conf ]]; then
        if [[ "${PURGE}" -eq 1 ]] || head -n 1 /etc/modprobe.d/thinkbook-tas2781.conf | grep -q "Lenovo ThinkBook Plus Gen 5 Hybrid"; then
            rm -f /etc/modprobe.d/thinkbook-tas2781.conf
        else
            echo "Keeping custom /etc/modprobe.d/thinkbook-tas2781.conf (use --purge to remove)."
        fi
    fi

    if [[ -f /etc/thinkbook-hybrid.conf ]]; then
        if [[ "${PURGE}" -eq 1 ]]; then
            rm -f /etc/thinkbook-hybrid.conf
        else
            echo "Keeping saved config /etc/thinkbook-hybrid.conf (use --purge to remove)."
        fi
    fi

    udevadm control --reload-rules || true
    systemctl daemon-reload || true

    echo "Uninstalled ${PKG_NAME} cleanly."
}

if [[ "${ACTION}" == "uninstall" ]]; then
    do_uninstall
    exit 0
fi

if ! command -v dkms >/dev/null 2>&1; then
    echo "Error: 'dkms' is not installed. Install dkms and your kernel headers first." >&2
    exit 1
fi

# Clean up any previously installed versions to prevent stale DKMS entries on upgrades
remove_all_dkms_versions

mkdir -p "${DST_DIR}"
cp "${SRC_DIR}/thinkbook_hybrid_wmi.c" "${SRC_DIR}/Makefile" "${SRC_DIR}/dkms.conf" "${DST_DIR}/"

dkms add -m "${PKG_NAME}" -v "${PKG_VER}"
dkms build -m "${PKG_NAME}" -v "${PKG_VER}"
dkms install -m "${PKG_NAME}" -v "${PKG_VER}"

install -Dm644 "${SRC_DIR}/thinkbook-hybrid-wmi.conf" /etc/modules-load.d/thinkbook-hybrid-wmi.conf
install -Dm644 "${SRC_DIR}/thinkbook-hybrid-video.conf" /etc/modprobe.d/thinkbook-hybrid-video.conf
install -Dm644 "${SRC_DIR}/99-thinkbook-hybrid.rules" /etc/udev/rules.d/99-thinkbook-hybrid.rules
install -Dm644 "${SRC_DIR}/thinkbook-hybrid-display-reset.service" /etc/systemd/system/thinkbook-hybrid-display-reset.service
install -Dm644 "${SRC_DIR}/thinkbook-hybrid-apply.service" /etc/systemd/system/thinkbook-hybrid-apply.service
install -Dm755 "${SRC_DIR}/thinkbook-hybrid-sleep-apply" /usr/lib/systemd/system-sleep/thinkbook-hybrid-apply
install -Dm755 "${SRC_DIR}/retrain-display.sh" /usr/lib/thinkbook-hybrid/retrain-display.sh
install -Dm755 "${SRC_DIR}/thinkbook-hybrid" /usr/local/bin/thinkbook-hybrid

if [[ -w /sys/module/video/parameters/report_key_events ]]; then
    echo 2 > /sys/module/video/parameters/report_key_events || true
fi
udevadm control --reload-rules || true
systemctl daemon-reload || true

if [[ ! -f /etc/modprobe.d/thinkbook-tas2781.conf ]]; then
    install -Dm644 "${SRC_DIR}/thinkbook-tas2781.conf" /etc/modprobe.d/thinkbook-tas2781.conf
    echo "Installed /etc/modprobe.d/thinkbook-tas2781.conf (reboot required for base speaker quirk to take effect)."
else
    echo "Keeping existing /etc/modprobe.d/thinkbook-tas2781.conf unchanged."
fi

if lsmod | grep -q '^thinkbook_hybrid_wmi\b'; then
    rmmod thinkbook_hybrid_wmi
fi
modprobe thinkbook_hybrid_wmi

if [[ -r /etc/thinkbook-hybrid.conf ]]; then
    /usr/local/bin/thinkbook-hybrid apply || true
fi

echo "Done! Active status:"
dkms status "${PKG_NAME}/${PKG_VER}"
lsmod | grep thinkbook_hybrid_wmi
