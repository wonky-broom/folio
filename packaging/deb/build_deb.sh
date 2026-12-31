#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
PKG_NAME="folio-reader"
VERSION="1.0.1"
ARCH="amd64"
OUT_DIR="${ROOT_DIR}/dist"
STAGE="$(mktemp -d)"
trap 'rm -rf "$STAGE"' EXIT

echo "==> Building libfolio & CLI..."
make -C "$ROOT_DIR" all

if [ ! -f "${ROOT_DIR}/gui/libfolio_viewer.so" ] || \
   [ "${ROOT_DIR}/gui/viewer_bridge.cpp" -nt "${ROOT_DIR}/gui/libfolio_viewer.so" ] || \
   [ "${ROOT_DIR}/gui/folio_markups_core.hpp" -nt "${ROOT_DIR}/gui/libfolio_viewer.so" ]; then
  echo "==> Building libfolio_viewer.so..."
  mkdir -p "${ROOT_DIR}/build/pic"
  gcc -std=c11 -O2 -fPIC -I"${ROOT_DIR}/third_party/monocypher" \
    -c "${ROOT_DIR}/third_party/monocypher/monocypher.c" -o "${ROOT_DIR}/build/pic/monocypher.o"
  gcc -std=c11 -O2 -fPIC -I"${ROOT_DIR}/third_party/monocypher" \
    -c "${ROOT_DIR}/third_party/monocypher/monocypher-ed25519.c" -o "${ROOT_DIR}/build/pic/monocypher-ed25519.o"
  g++ -std=c++20 -O2 -fPIC -shared \
    -I"${ROOT_DIR}/include" -I"${ROOT_DIR}/gui" -I"${ROOT_DIR}/third_party/monocypher" -I"${ROOT_DIR}/third_party/stb" \
    "${ROOT_DIR}/gui/viewer_bridge.cpp" \
    "${ROOT_DIR}/src/sha256.cpp" "${ROOT_DIR}/src/json.cpp" "${ROOT_DIR}/src/zip.cpp" \
    "${ROOT_DIR}/src/fpg.cpp" "${ROOT_DIR}/src/crypto.cpp" "${ROOT_DIR}/src/forms.cpp" \
    "${ROOT_DIR}/src/ttf_subset.cpp" "${ROOT_DIR}/src/math.cpp" "${ROOT_DIR}/src/folio.cpp" \
    "${ROOT_DIR}/src/folio_c.cpp" "${ROOT_DIR}/src/markdown.cpp" "${ROOT_DIR}/src/odt.cpp" "${ROOT_DIR}/src/render.cpp" "${ROOT_DIR}/src/pdf_export.cpp" \
    "${ROOT_DIR}/build/pic/monocypher.o" "${ROOT_DIR}/build/pic/monocypher-ed25519.o" \
    -o "${ROOT_DIR}/gui/libfolio_viewer.so"
else
  echo "==> libfolio_viewer.so is up to date."
fi

echo "==> Staging package tree..."
PKG_ROOT="${STAGE}/${PKG_NAME}_${VERSION}_${ARCH}"
mkdir -p \
  "${PKG_ROOT}/DEBIAN" \
  "${PKG_ROOT}/usr/bin" \
  "${PKG_ROOT}/usr/lib/folio-reader" \
  "${PKG_ROOT}/usr/share/applications" \
  "${PKG_ROOT}/usr/share/mime/packages" \
  "${PKG_ROOT}/usr/share/icons/hicolor/scalable/mimetypes" \
  "${PKG_ROOT}/usr/share/icons/hicolor/scalable/apps" \
  "${PKG_ROOT}/usr/share/pixmaps" \
  "${PKG_ROOT}/usr/share/doc/${PKG_NAME}"

# Binaries & GUI
install -m 0755 "${ROOT_DIR}/build/folio" "${PKG_ROOT}/usr/bin/folio"
install -m 0755 "${ROOT_DIR}/gui/folio_reader.py" "${PKG_ROOT}/usr/lib/folio-reader/folio_reader.py"
install -m 0755 "${ROOT_DIR}/gui/libfolio_viewer.so" "${PKG_ROOT}/usr/lib/folio-reader/libfolio_viewer.so"

cat > "${PKG_ROOT}/usr/bin/folio-reader" <<'EOF'
#!/usr/bin/env bash
exec python3 /usr/lib/folio-reader/folio_reader.py "$@"
EOF
chmod 0755 "${PKG_ROOT}/usr/bin/folio-reader"

# Desktop entry
cat > "${PKG_ROOT}/usr/share/applications/folio-reader.desktop" <<'EOF'
[Desktop Entry]
Type=Application
Name=Folio Reader
GenericName=Folio Document Viewer
Comment=Read, verify, and inspect .folio and .folio.enc archival documents
Exec=/usr/bin/folio-reader %F
Icon=folio-reader
Terminal=false
Categories=Office;Viewer;
MimeType=application/vnd.folio+zip;application/vnd.folio.encrypted;
StartupNotify=true
StartupWMClass=org.folio.Reader
EOF
chmod 0644 "${PKG_ROOT}/usr/share/applications/folio-reader.desktop"

# MIME types
cat > "${PKG_ROOT}/usr/share/mime/packages/folio.xml" <<'EOF'
<?xml version="1.0" encoding="UTF-8"?>
<mime-info xmlns="http://www.freedesktop.org/standards/shared-mime-info">
  <mime-type type="application/vnd.folio+zip">
    <comment>Folio Archival Document</comment>
    <sub-class-of type="application/zip"/>
    <glob pattern="*.folio"/>
    <icon name="application-vnd.folio+zip"/>
    <generic-icon name="application-vnd.folio+zip"/>
  </mime-type>
  <mime-type type="application/vnd.folio.encrypted">
    <comment>Encrypted Folio Archival Document</comment>
    <glob pattern="*.folio.enc"/>
    <icon name="application-vnd.folio.encrypted"/>
    <generic-icon name="application-vnd.folio.encrypted"/>
  </mime-type>
</mime-info>
EOF
chmod 0644 "${PKG_ROOT}/usr/share/mime/packages/folio.xml"

# Icons (SVG + multi-size PNGs generated directly from icons/*-512.png)
install -m 0644 "${ROOT_DIR}/icons/folio.svg" "${PKG_ROOT}/usr/share/icons/hicolor/scalable/mimetypes/application-vnd.folio+zip.svg"
install -m 0644 "${ROOT_DIR}/icons/folio-enc.svg" "${PKG_ROOT}/usr/share/icons/hicolor/scalable/mimetypes/application-vnd.folio.encrypted.svg"
install -m 0644 "${ROOT_DIR}/icons/folio.svg" "${PKG_ROOT}/usr/share/icons/hicolor/scalable/apps/folio-reader.svg"

python3 - "${ROOT_DIR}" "${PKG_ROOT}" <<'PY'
import sys
from pathlib import Path
from PIL import Image

root = Path(sys.argv[1])
pkg = Path(sys.argv[2])
doc_img = Image.open(root / "icons" / "folio-512.png").convert("RGBA")
enc_img = Image.open(root / "icons" / "folio-enc-512.png").convert("RGBA")

doc_img.resize((256, 256), Image.Resampling.LANCZOS).save(pkg / "usr/share/pixmaps/folio-reader.png")
for sz in (16, 24, 32, 48, 128, 256):
    m_dir = pkg / f"usr/share/icons/hicolor/{sz}x{sz}/mimetypes"
    a_dir = pkg / f"usr/share/icons/hicolor/{sz}x{sz}/apps"
    m_dir.mkdir(parents=True, exist_ok=True)
    a_dir.mkdir(parents=True, exist_ok=True)
    d_sz = doc_img.resize((sz, sz), Image.Resampling.LANCZOS)
    e_sz = enc_img.resize((sz, sz), Image.Resampling.LANCZOS)
    d_sz.save(m_dir / "application-vnd.folio+zip.png")
    e_sz.save(m_dir / "application-vnd.folio.encrypted.png")
    d_sz.save(a_dir / "folio-reader.png")
PY

# Docs / License
install -m 0644 "${ROOT_DIR}/LICENSE" "${PKG_ROOT}/usr/share/doc/${PKG_NAME}/LICENSE"
install -m 0644 "${ROOT_DIR}/NOTICE" "${PKG_ROOT}/usr/share/doc/${PKG_NAME}/NOTICE"

INSTALLED_KB=$(du -sk "${PKG_ROOT}" | awk '{print $1}')

# DEBIAN/control
cat > "${PKG_ROOT}/DEBIAN/control" <<EOF
Package: ${PKG_NAME}
Version: ${VERSION}
Section: utils
Priority: optional
Architecture: ${ARCH}
Installed-Size: ${INSTALLED_KB}
Maintainer: Robert Zamperoni <https://github.com/wonky-broom/folio>
Homepage: https://github.com/wonky-broom/folio
Depends: python3 (>= 3.10), python3-gi, gir1.2-gtk-4.0, python3-pil, libc6 (>= 2.38), libstdc++6 (>= 13)
Description: Folio (.folio) desktop document reader and CLI
 Native GTK 4 reader, file-type icons, MIME associations, and reference CLI
 for the Folio v1.0 archival document standard (.folio and .folio.enc).
 .
 Features pixel-exact page rendering, spatial-index search, #layer toggles,
 semantic text/Markdown view, cryptographic integrity & Ed25519 signature
 inspection, and Argon2id + XChaCha20-Poly1305 .folio.enc decryption.
 .
 Built on Ubuntu 24.04 LTS (amd64); compatible with Ubuntu 24.04+,
 Linux Mint 22+, and Debian 13+ (x86_64).
EOF

# DEBIAN/postinst
cat > "${PKG_ROOT}/DEBIAN/postinst" <<'EOF'
#!/bin/sh
set -e
if command -v update-mime-database >/dev/null 2>&1; then
  update-mime-database /usr/share/mime >/dev/null 2>&1 || true
fi
if command -v update-desktop-database >/dev/null 2>&1; then
  update-desktop-database /usr/share/applications >/dev/null 2>&1 || true
fi
if command -v gtk-update-icon-cache >/dev/null 2>&1; then
  gtk-update-icon-cache -f -t /usr/share/icons/hicolor >/dev/null 2>&1 || true
fi
exit 0
EOF
chmod 0755 "${PKG_ROOT}/DEBIAN/postinst"

# DEBIAN/postrm
cat > "${PKG_ROOT}/DEBIAN/postrm" <<'EOF'
#!/bin/sh
set -e
if command -v update-mime-database >/dev/null 2>&1; then
  update-mime-database /usr/share/mime >/dev/null 2>&1 || true
fi
if command -v update-desktop-database >/dev/null 2>&1; then
  update-desktop-database /usr/share/applications >/dev/null 2>&1 || true
fi
if command -v gtk-update-icon-cache >/dev/null 2>&1; then
  gtk-update-icon-cache -f -t /usr/share/icons/hicolor >/dev/null 2>&1 || true
fi
exit 0
EOF
chmod 0755 "${PKG_ROOT}/DEBIAN/postrm"

mkdir -p "${OUT_DIR}"
DEB_PATH="${OUT_DIR}/${PKG_NAME}_${VERSION}_${ARCH}.deb"
dpkg-deb --build --root-owner-group "${PKG_ROOT}" "${DEB_PATH}"
echo "==> Built: ${DEB_PATH}"
ls -lh "${DEB_PATH}"
sha256sum "${DEB_PATH}"
