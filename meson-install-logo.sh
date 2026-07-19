#!/bin/sh
# Installs the OS-auto-detected logo (ddmc --os-logo) into $datadir/ddm/logos,
# as a meson install script (see meson.build), so $MESON_SOURCE_ROOT and
# $MESON_INSTALL_DESTDIR_PREFIX come from meson.
set -e

ddmc="$1"
logos_reldir="$2"

cd "$MESON_SOURCE_ROOT"

logo=$("$ddmc" --os-logo) || {
    echo "ddm: no logo for this OS (see logos/), skipping install" >&2
    exit 0
}
id=$(basename "$logo" .png)

destdir="$MESON_INSTALL_DESTDIR_PREFIX/$logos_reldir"
mkdir -p "$destdir"
cp -f "$logo" "$destdir/$id.png"
chmod 644 "$destdir/$id.png"
echo "Installing $destdir/$id.png"
