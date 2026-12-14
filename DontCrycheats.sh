#!/system/bin/sh
PKG="com.catsbit.oxidesurvivalisland"
BIN="/data/local/tmp/DontCrycheats/injector"

echo "[DC] Starting DontCrycheats..."

if [ "$(id -u)" -ne 0 ]; then
    echo "[DC] Error: Root required. Run 'su' first."
    exit 1
fi

if [ ! -f "$BIN" ]; then
    echo "[DC] Error: injector binary not found at $BIN"
    exit 1
fi
chmod 777 "$BIN"

if ! pidof "$PKG" > /dev/null; then
    echo "[DC] Launching game..."
    monkey -p "$PKG" -c android.intent.category.LAUNCHER 1 > /dev/null 2>&1
else
    echo "[DC] Game is already running."
fi

echo "[DC] Waiting 15 seconds for game to load..."
sleep 15

echo "[DC] Injecting cheat into $PKG..."
$BIN "$PKG"

if [ $? -eq 0 ]; then
    echo "[DC] Injection successful!"
else
    echo "[DC] Injection failed."
fi
