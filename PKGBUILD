# Maintainer: Luis Aguero
# Build from a checkout of this repository: makepkg -si
# Rebuild after every KWin update; KWin refuses plugins built for another version.
pkgname=oled-care
pkgver=0.1.0
pkgrel=1
pkgdesc="OLED burn-in protection for KDE Plasma 6 on Wayland (KWin effect: pixel shift, panel dimming, idle black screen)"
arch=('x86_64' 'aarch64')
url="https://github.com/luisagd/oled-care"
license=('MIT')
depends=('kwin' 'kconfig' 'kcoreaddons' 'kglobalaccel' 'ki18n' 'kcmutils' 'qt6-base')
makedepends=('cmake' 'extra-cmake-modules' 'ninja' 'vulkan-headers')
source=()
sha256sums=()

build() {
    cmake -B build -S "$startdir" -G Ninja \
        -DCMAKE_BUILD_TYPE=Release \
        -DCMAKE_INSTALL_PREFIX=/usr
    cmake --build build
}

package() {
    DESTDIR="$pkgdir" cmake --install build
    install -Dm644 "$startdir/LICENSE" "$pkgdir/usr/share/licenses/$pkgname/LICENSE"
    install -Dm644 "$startdir/packaging/oled-care-kwin-upgrade.hook" \
        "$pkgdir/usr/share/libalpm/hooks/oled-care-kwin-upgrade.hook"
}
