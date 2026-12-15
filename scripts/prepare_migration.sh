#!/bin/bash
# 迁移到树莓派 CM5 的准备脚本
# 用法: ./prepare_migration.sh [目标路径]
#
# 生成一个自解压的迁移包，包含：
#   - git 仓库（代码+文档）
#   - backups/ 备份（7.2GB，git 不含）

set -e
DEST="${1:-$PWD/../tr205-migration}"
SRC="$PWD"

echo "=========================================="
echo " TR205 迁移准备"
echo "=========================================="
echo "源目录: $SRC"
echo "目标:   $DEST"
echo

# 检查备份是否存在
if [ ! -d "$SRC/backups/adb_full" ]; then
    echo "❌ 错误: 找不到 backups/adb_full"
    echo "   没有备份就不要迁移，先重新备份！"
    exit 1
fi

mkdir -p "$DEST"

# 1. 打包 git 仓库（只含已跟踪文件，自动排除 models/venv/backups）
echo "[1/3] 打包代码仓库（git tracked only）..."
git -C "$SRC" archive --format=tar.gz -o "$DEST/tr205-repo.tar.gz" HEAD
echo "   完成: $(du -h "$DEST/tr205-repo.tar.gz" | cut -f1)"

# 2. 复制备份（用 rsync 支持断点续传）
echo "[2/3] 复制备份 (7.2GB，可能较慢)..."
if command -v rsync >/dev/null 2>&1; then
    rsync -av --progress "$SRC/backups/" "$DEST/backups/"
else
    cp -R "$SRC/backups" "$DEST/backups"
fi
echo "   完成: $(du -sh "$DEST/backups" | cut -f1)"

# 3. 生成说明
echo "[3/3] 生成说明..."
cat > "$DEST/README.txt" <<'EOF'
TR205 开发迁移包
================

内容:
  tr205-repo.tar.gz   代码仓库（不含备份）
  backups/            分区备份 7.2GB（必须带走！）

在树莓派 CM5 上:
  mkdir -p ~/tr205-dev && cd ~/tr205-dev
  tar xzf /path/to/tr205-repo.tar.gz
  cp -R /path/to/backups ./
  cat docs/HANDOFF.md

第一步必读: docs/HANDOFF.md
完整指南:   docs/DEVELOPMENT_GUIDE.md

验证备份完整性:
  cd backups/adb_full && shasum -a 256 -c SHA256SUMS.txt
  cd backups/loader_dump && shasum -a 256 -c SHA256SUMS.txt

注意: 没有 backups/ 就没有恢复能力，务必带走。
EOF

echo
echo "=========================================="
echo " 完成"
echo "=========================================="
echo "迁移包位置: $DEST"
du -sh "$DEST" 2>/dev/null | awk '{print "总大小: "$1}'
echo
echo "传输方式（任选）:"
echo "  rsync -av --progress $DEST/ cm5@<ip>:~/tr205-dev/"
echo "  或拷贝到 U 盘"
