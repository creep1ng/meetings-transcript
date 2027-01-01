#!/usr/bin/env bash
# Builds the Blood version of Actas and installs it for the current user, in the place of the
# Rust one: same binaries, service, library, settings, Noctalia plugin and theme template.
# To go back to Rust, run ../desktop/install.sh.
set -euo pipefail
cd "$(dirname "$0")"

BIN="$HOME/.local/bin"
DATA="${XDG_DATA_HOME:-$HOME/.local/share}"
CONF="${XDG_CONFIG_HOME:-$HOME/.config}"
PACKAGING="$PWD/../desktop/packaging"
export WGPU="${WGPU:-$HOME/.local/wgpu-native}"

# workspace.blood pins this version. Use it even if another one is the default or none is in PATH.
VERSION=0.0.29
[[ -x "$HOME/.blood/toolchains/v$VERSION/blood" ]] && PATH="$HOME/.blood/toolchains/v$VERSION:$PATH"
if [[ "$(blood --version 2>/dev/null)" != "blood $VERSION "* ]]; then
  echo "Falta Blood $VERSION en ~/.blood/toolchains/v$VERSION (ver README.md)." >&2; exit 1
fi
[[ -e "$WGPU/lib/libwgpu_native.so" ]] || { echo "Falta wgpu-native v29 en $WGPU (ver README.md)." >&2; exit 1; }

OUT=target/release
make -j3 PROFILE=release

# Populate the per-user plugin registry before the first recording.
if command -v gst-inspect-1.0 >/dev/null; then
  gst-inspect-1.0 --exists pulsesrc || echo "Falta pulsesrc para grabar el audio." >&2
fi

install -Dm755 "$OUT/.actas-ui/actas" "$BIN/.actas-ui/actas"
install -Dm755 "$OUT/actas" "$BIN/actas"
install -Dm755 "$OUT/actasd" "$BIN/actasd"
install -Dm644 "$PACKAGING/actasd.service" "$CONF/systemd/user/actasd.service"
install -Dm644 "$PACKAGING/actas.desktop" "$DATA/applications/actas.desktop"
[[ -e "$CONF/hypr/actas.lua" ]] || install -Dm644 "$PACKAGING/actas.lua" "$CONF/hypr/actas.lua"

# An existing link stays: it may point at another checkout on purpose.
PLUGIN="$DATA/noctalia/plugins/actas"
[[ -e "$PLUGIN" ]] || { mkdir -p "${PLUGIN%/*}"; ln -sfn "$(realpath ../desktop/noctalia-plugin)" "$PLUGIN"; }

install -Dm644 "$PACKAGING/noctalia-actas-theme.json" "$CONF/noctalia/templates/actas-theme.json"
if [[ -f "$CONF/noctalia/config.toml" ]] && ! grep -q "theme.templates.user.actas" "$CONF/noctalia/config.toml"; then
  cat >> "$CONF/noctalia/config.toml" <<'TOML'

# Actas (grabación de reuniones): paleta para su interfaz.
[theme.templates.user.actas]
input_path = "$XDG_CONFIG_HOME/noctalia/templates/actas-theme.json"
output_path = "$XDG_CONFIG_HOME/actas/theme.json"
TOML
fi

# A running interface would keep the old binary; the daemon starts it again.
pkill -x actas 2>/dev/null || true
systemctl --user daemon-reload
systemctl --user enable --now actasd.service
systemctl --user restart actasd.service

if command -v noctalia >/dev/null 2>&1; then
  noctalia msg plugins enable actas/actas >/dev/null 2>&1 || true
  noctalia msg config-reload >/dev/null 2>&1 || true
  noctalia msg templates-apply >/dev/null 2>&1 || true
fi

echo "Actas (Blood) instalado. Estado: systemctl --user status actasd"
