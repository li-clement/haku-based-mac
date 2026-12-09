#!/usr/bin/env bash
# 将 haku-based-mac 打包为独立可分发的 macOS 应用程序包 (haku-based-mac.app)
set -euo pipefail

BIN_PATH="$1"
APP_DIR="$2"
REPO_DIR="$3"

if [ ! -x "$BIN_PATH" ]; then
  echo "错误: 未找到可执行文件 $BIN_PATH" >&2
  exit 1
fi

CONTENTS="$APP_DIR/Contents"
MACOS_DIR="$CONTENTS/MacOS"
FW_DIR="$CONTENTS/Frameworks"
RES_DIR="$CONTENTS/Resources"
ICD_DIR="$RES_DIR/vulkan/icd.d"

rm -rf "$APP_DIR"
mkdir -p "$MACOS_DIR" "$FW_DIR" "$ICD_DIR"

cp "$BIN_PATH" "$MACOS_DIR/haku-based-mac"
chmod 755 "$MACOS_DIR/haku-based-mac"
cp "$REPO_DIR/native/app/Info.plist" "$CONTENTS/Info.plist"

# 1. 基于仓库现有高清图标生成标准 macOS AppIcon.icns
ICON_SRC="$REPO_DIR/android/app/src/main/res/mipmap-xxxhdpi/ic_launcher.png"
if [ -f "$ICON_SRC" ] && command -v iconutil >/dev/null 2>&1; then
  TMP_ICONSET="$(mktemp -d /tmp/haku_based_mac_icon.XXXXXX)/AppIcon.iconset"
  mkdir -p "$TMP_ICONSET"
  for sz in 16 32 128 256 512; do
    sips -z "$sz" "$sz" "$ICON_SRC" --out "$TMP_ICONSET/icon_${sz}x${sz}.png" >/dev/null 2>&1
    sz2=$((sz * 2))
    sips -z "$sz2" "$sz2" "$ICON_SRC" --out "$TMP_ICONSET/icon_${sz}x${sz}@2x.png" >/dev/null 2>&1
  done
  iconutil -c icns "$TMP_ICONSET" -o "$RES_DIR/AppIcon.icns"
  rm -rf "$(dirname "$TMP_ICONSET")"
fi

# 1.5 内置金手指与补丁数据库（.etm / .xbtf、cheats.txt、mods）
for res in cheats mods; do
  if [ -d "$REPO_DIR/$res" ]; then
    cp -R "$REPO_DIR/$res" "$RES_DIR/$res"
    find "$RES_DIR/$res" -name '.DS_Store' -delete
  fi
done

# 2. 收集并重定位非系统动态库（如 Homebrew libfmt）至 Frameworks 目录
fix_non_system_deps() {
  local target="$1"
  local deps
  deps=$(otool -L "$target" | tail -n +2 | awk '{print $1}' | grep -E '^(/opt/homebrew|/usr/local)/' || true)
  for dep in $deps; do
    local base
    base="$(basename "$dep")"
    if [ ! -f "$FW_DIR/$base" ] && [ -f "$dep" ]; then
      cp -L "$dep" "$FW_DIR/$base"
      chmod 755 "$FW_DIR/$base"
      install_name_tool -id "@executable_path/../Frameworks/$base" "$FW_DIR/$base"
      fix_non_system_deps "$FW_DIR/$base"
    fi
    install_name_tool -change "$dep" "@executable_path/../Frameworks/$base" "$target"
  done
}

fix_non_system_deps "$MACOS_DIR/haku-based-mac"

# 3. 内嵌 Vulkan Loader 与 MoltenVK 后端，确保脱离 VulkanSDK 独立运行
SDK_ROOT="${VULKAN_SDK:-}"
if [ -z "$SDK_ROOT" ]; then
  SDK_ROOT=$(ls -d "$HOME"/VulkanSDK/*/macOS 2>/dev/null | sort -r | head -n 1 || true)
fi
if [ -n "$SDK_ROOT" ] && [ -f "$SDK_ROOT/lib/libMoltenVK.dylib" ]; then
  cp -L "$SDK_ROOT/lib/libMoltenVK.dylib" "$FW_DIR/libMoltenVK.dylib"
  chmod 755 "$FW_DIR/libMoltenVK.dylib"
  install_name_tool -id "@executable_path/../Frameworks/libMoltenVK.dylib" "$FW_DIR/libMoltenVK.dylib"

  if [ -f "$SDK_ROOT/lib/libvulkan.1.dylib" ]; then
    cp -L "$SDK_ROOT/lib/libvulkan.1.dylib" "$FW_DIR/libvulkan.1.dylib"
    chmod 755 "$FW_DIR/libvulkan.1.dylib"
    install_name_tool -id "@executable_path/../Frameworks/libvulkan.1.dylib" "$FW_DIR/libvulkan.1.dylib"
  fi

  cat > "$ICD_DIR/MoltenVK_icd.json" <<'EOF'
{
    "file_format_version": "1.0.0",
    "ICD": {
        "library_path": "../../../Frameworks/libMoltenVK.dylib",
        "api_version": "1.4.0",
        "is_portability_driver": true
    }
}
EOF
fi

# 4. 执行本地 ad-hoc 深度签名（Apple Silicon 运行必需）
codesign --force --deep --sign - "$APP_DIR"

echo "已成功生成 macOS 应用包: $APP_DIR"
