#!/usr/bin/env bash
# 为 external/fex 子模块幂等应用 macOS 适配补丁。
set -euo pipefail

# 定位仓库根目录、FEX 子模块目录与补丁文件路径
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT_DIR="$(cd "${SCRIPT_DIR}/../.." && pwd)"
FEX_DIR="${ROOT_DIR}/external/fex"
PATCH_FILE="${SCRIPT_DIR}/patches/fex-macos.patch"

if [ ! -f "${PATCH_FILE}" ]; then
    echo "错误: 未找到补丁文件 ${PATCH_FILE}" >&2
    exit 1
fi

if [ ! -d "${FEX_DIR}/.git" ] && [ ! -f "${FEX_DIR}/.git" ]; then
    echo "错误: ${FEX_DIR} 不是有效的 Git 子模块，请先执行 git submodule update --init external/fex" >&2
    exit 1
fi

# 先反向检查补丁是否已经完整应用
if git -C "${FEX_DIR}" apply --reverse --check "${PATCH_FILE}" >/dev/null 2>&1; then
    echo "提示: external/fex 已应用 macOS 适配补丁，无需重复操作。"
    exit 0
fi

# 再正向预检补丁能否干净应用
if ! git -C "${FEX_DIR}" apply --check "${PATCH_FILE}"; then
    echo "错误: 补丁无法干净应用到 ${FEX_DIR}，请检查子模块是否包含冲突改动或版本不一致。" >&2
    exit 1
fi

# 正式应用补丁
git -C "${FEX_DIR}" apply "${PATCH_FILE}"
echo "成功: 已将 macOS 适配补丁应用到 external/fex。"
