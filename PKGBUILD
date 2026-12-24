# Maintainer: Chris
pkgname=thinkbook-plus-g5-audio-dkms
pkgver=1.4.0
pkgrel=3
pkgdesc="Linux audio, display-switch, and WMI platform driver for Lenovo ThinkBook Plus Gen 5 Hybrid (21N9)"
arch=('x86_64')
url="https://github.com/christopher2505/thinkbook-plus-g5-audio.git"
license=('GPL-2.0-only')
depends=('dkms' 'python')
optdepends=(
    'linux-headers: build module for stock Arch kernel'
    'linux-cachyos-headers: build module for CachyOS kernel'
    'linux-lts-headers: build module for Arch LTS kernel'
)
source=(
    'thinkbook_hybrid_wmi.c'
    'Makefile'
    'dkms.conf'
    'thinkbook-tas2781.conf'
    'thinkbook-hybrid-video.conf'
    'thinkbook-hybrid-wmi.conf'
    '99-thinkbook-hybrid.rules'
    'thinkbook-hybrid-display-reset.service'
    'thinkbook-hybrid-apply.service'
    'thinkbook-hybrid-sleep-apply'
    'retrain-display.sh'
    'thinkbook-hybrid'
    'LICENSE'
)
sha256sums=(
    'SKIP'
    'SKIP'
    'SKIP'
    'SKIP'
    'SKIP'
    'SKIP'
    'SKIP'
    'SKIP'
    'SKIP'
    'SKIP'
    'SKIP'
    'SKIP'
    'SKIP'
)

package() {
    local dkms_dir="${pkgdir}/usr/src/thinkbook-hybrid-wmi-${pkgver}"

    install -dm755 "${dkms_dir}"
    install -Dm644 "${srcdir}/thinkbook_hybrid_wmi.c" "${dkms_dir}/thinkbook_hybrid_wmi.c"
    install -Dm644 "${srcdir}/Makefile"               "${dkms_dir}/Makefile"
    install -Dm644 "${srcdir}/dkms.conf"              "${dkms_dir}/dkms.conf"

    # Base speaker TXNW2781 quirk, ACPI video hotkey quirk, and WMI autoload
    install -Dm644 "${srcdir}/thinkbook-tas2781.conf" \
        "${pkgdir}/usr/lib/modprobe.d/thinkbook-tas2781.conf"
    install -Dm644 "${srcdir}/thinkbook-hybrid-video.conf" \
        "${pkgdir}/usr/lib/modprobe.d/thinkbook-hybrid-video.conf"
    install -Dm644 "${srcdir}/thinkbook-hybrid-wmi.conf" \
        "${pkgdir}/usr/lib/modules-load.d/thinkbook-hybrid-wmi.conf"

    # Automatic eDP display retrain & persistent settings apply hooks
    install -Dm644 "${srcdir}/99-thinkbook-hybrid.rules" \
        "${pkgdir}/usr/lib/udev/rules.d/99-thinkbook-hybrid.rules"
    install -Dm644 "${srcdir}/thinkbook-hybrid-display-reset.service" \
        "${pkgdir}/usr/lib/systemd/system/thinkbook-hybrid-display-reset.service"
    install -Dm644 "${srcdir}/thinkbook-hybrid-apply.service" \
        "${pkgdir}/usr/lib/systemd/system/thinkbook-hybrid-apply.service"
    install -Dm755 "${srcdir}/thinkbook-hybrid-sleep-apply" \
        "${pkgdir}/usr/lib/systemd/system-sleep/thinkbook-hybrid-apply"
    install -Dm755 "${srcdir}/retrain-display.sh" \
        "${pkgdir}/usr/lib/thinkbook-hybrid/retrain-display.sh"

    # Interactive CLI helper
    install -Dm755 "${srcdir}/thinkbook-hybrid" \
        "${pkgdir}/usr/bin/thinkbook-hybrid"

    install -Dm644 "${srcdir}/LICENSE" \
        "${pkgdir}/usr/share/licenses/${pkgname}/LICENSE"
}
