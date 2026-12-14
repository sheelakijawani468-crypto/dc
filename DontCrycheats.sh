#!/system/bin/sh
# DontCrycheats — OXIDE launcher (arm64)
set -u
BASE=/data/local/tmp/DontCrycheats
LIB=$BASE/libaudiofx.so
CONF=$BASE/offsets.conf
AIMFLAG=$BASE/aim_on
ESPFLAG=$BASE/esp_on
PKG=${DC_PKG:-com.catsbit.oxidesurvivalisland}

log(){ echo "[DC] $*"; }

conf_default() {
  cat > "$CONF" <<'EOF'
AIM_FOV=180.0
AIM_SMOOTH=0.22
AIM_MAX_DIST=400.0
AIM_RANDOM_DEG=0.25
EOF
  chmod 777 "$CONF"
}

install_() {
  [ "$(id -u)" = "0" ] || { log "root required"; exit 1; }
  mkdir -p "$BASE"; chmod 777 "$BASE"
  [ -f "$CONF" ] || conf_default
  [ -f "$LIB" ] && chmod 777 "$LIB"
  touch "$AIMFLAG" "$ESPFLAG" 2>/dev/null; chmod 777 "$AIMFLAG" "$ESPFLAG" 2>/dev/null
  log "installed -> $BASE"
}

start_() {
  local PKG="${1:-$PKG}"
  [ "$(id -u)" = "0" ] || { log "root required"; exit 1; }
  [ -f "$LIB" ] || { log "missing $LIB"; exit 1; }
  chmod 777 "$LIB"

  am force-stop "$PKG" >/dev/null 2>&1
  sleep 1
  setprop wrap."$PKG" "LD_PRELOAD=$LIB" 2>/dev/null || {
    setenforce 0 2>/dev/null
    setprop wrap."$PKG" "LD_PRELOAD=$LIB" 2>/dev/null
  }
  monkey -p "$PKG" -c android.intent.category.LAUNCHER 1 >/dev/null 2>&1
  logcat -c
  exec logcat -s DC_
}

stop_() {
  local PKG="${1:-$PKG}"
  setprop wrap."$PKG" "" 2>/dev/null
  rm -f "$AIMFLAG"
  log "stopped ($PKG)"
}

case "${1:-}" in
  install) install_ ;;
  start)   shift; start_ "${1:-}" ;;
  aim)     [ "${2:-on}" = on ] && touch "$AIMFLAG" || rm -f "$AIMFLAG"; log "aim ${2:-on}" ;;
  esp)     [ "${2:-on}" = on ] && touch "$ESPFLAG" || rm -f "$ESPFLAG"; log "esp ${2:-on}" ;;
  stop)    shift; stop_ "${1:-}" ;;
  *)       echo "usage: $0 {install|start <pkg>|aim on|off|esp on|off|stop <pkg>}" ;;
esac
