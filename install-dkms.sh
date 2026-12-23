#!/usr/bin/env bash
set -euo pipefail

PKG_NAME="thinkbook-hybrid-wmi"
PKG_VER="1.3.0"
SRC_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
DST_DIR="/usr/src/${PKG_NAME}-${PKG_VER}"

if [[ "${EUID}" -ne 0 ]]; then
    echo "Please run as root: sudo bash $0" >&2
    exit 1
fi

if ! command -v dkms >/dev/null 2>&1; then
    echo "Error: 'dkms' is not installed. Install dkms and your kernel headers first." >&2
    exit 1
fi

if dkms status "${PKG_NAME}/${PKG_VER}" | grep -q "${PKG_NAME}"; then
    echo "Removing previous DKMS registration..."
    dkms remove "${PKG_NAME}/${PKG_VER}" --all || true
fi

rm -rf "${DST_DIR}"
mkdir -p "${DST_DIR}"
cp "${SRC_DIR}/thinkbook_hybrid_wmi.c" "${SRC_DIR}/Makefile" "${SRC_DIR}/dkms.conf" "${DST_DIR}/"

dkms add -m "${PKG_NAME}" -v "${PKG_VER}"
dkms build -m "${PKG_NAME}" -v "${PKG_VER}"
dkms install -m "${PKG_NAME}" -v "${PKG_VER}"

install -Dm644 "${SRC_DIR}/thinkbook-hybrid-wmi.conf" /etc/modules-load.d/thinkbook-hybrid-wmi.conf
install -Dm644 "${SRC_DIR}/thinkbook-hybrid-video.conf" /etc/modprobe.d/thinkbook-hybrid-video.conf
install -Dm644 "${SRC_DIR}/99-thinkbook-hybrid.rules" /etc/udev/rules.d/99-thinkbook-hybrid.rules
install -Dm644 "${SRC_DIR}/thinkbook-hybrid-display-reset.service" /etc/systemd/system/thinkbook-hybrid-display-reset.service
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

echo "Done! Active status:"
dkms status "${PKG_NAME}/${PKG_VER}"
lsmod | grep thinkbook_hybrid_wmi
