#!/bin/bash
# Punch The Walls - 模组安装/修复脚本
# 用法：bash "PunchMods/install.sh"
# 作用：把游戏主程序换成启动器脚本，让它加载 ptw_mod.dylib，并对修改后的
#       app 做 ad-hoc 重签名（否则 macOS 会因签名失效拒绝运行）。
set -e
GAME_DIR="$(cd "$(dirname "$0")/.." && pwd)"
APP="$GAME_DIR/Punch The Walls.app"
MACOS="$APP/Contents/MacOS"
EXE="Punch The Walls"
ENT="$GAME_DIR/PunchMods/entitlements.plist"

if [ ! -d "$APP" ]; then echo "找不到游戏：$APP"; exit 1; fi

# 1) 备份原始主程序
if [ ! -f "$MACOS/$EXE.orig" ]; then
  cp "$MACOS/$EXE" "$MACOS/$EXE.orig"
  echo "已备份原始主程序 -> $MACOS/$EXE.orig"
fi

# 2) 写入启动器
cat > "$MACOS/$EXE" <<'LAUNCHER'
#!/bin/sh
# Punch The Walls 启动器（模组注入）
DIR=$(cd "$(dirname "$0")" && pwd)
ROOT=$(cd "$DIR/../../.." && pwd)
if [ -f "$ROOT/PunchMods/ptw_mod.dylib" ]; then
  DYLD_INSERT_LIBRARIES="$ROOT/PunchMods/ptw_mod.dylib"
  export DYLD_INSERT_LIBRARIES
fi
exec "$DIR/Punch The Walls.orig" "$@"
LAUNCHER
chmod +x "$MACOS/$EXE"

# 3) 重签名（内层程序 + 整个 bundle）
codesign -f -s - --entitlements "$ENT" "$MACOS/$EXE.orig" >/dev/null 2>&1
codesign -f -s - --entitlements "$ENT" "$APP" >/dev/null 2>&1
echo "安装完成：请从 Steam 启动《Punch The Walls》"
