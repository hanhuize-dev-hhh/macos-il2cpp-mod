# Apple Silicon 上最小的 Unity IL2CPP 注入模组

一个 C 文件，通过 `DYLD_INSERT_LIBRARIES` 注入游戏进程，直接调用游戏自带的 IL2CPP 运行时 API
修改数值。不需要 BepInEx，不需要外部加载器，**不改动磁盘上的游戏二进制**。

针对 *Punch The Walls*（Unity 6.x / IL2CPP / arm64 + x86_64）编写，macOS 26/27 实测。

> 仅限单人模式、本地已购买的游戏。不涉及绕过 DRM、不给多人模式带来优势、不再分发游戏文件。

## 改了什么

| 数值 | 原值 | 改后 |
| --- | --- | --- |
| 炸药 `basePrice` / `priceGrowth` | 850 | 0 |
| C4 `basePrice` / `priceGrowth` | 6000 | 0 |
| 商店库存 `V3State.stockC4` / `stockDyn` | 5 / 3 | 999，并保持满仓 |
| 持有上限 `ShopItem.maxCount` | 5 / 6 | 999 |

## 工作原理

1. **加载**：把 .app 主程序换成启动器脚本，脚本导出 `DYLD_INSERT_LIBRARIES` 后 `exec` 真正的
   游戏程序（原名保留为 `Punch The Walls.orig`），然后对整个 bundle 做 ad-hoc 重签名，
   否则内核拒绝执行。
2. **解析**：`__attribute__((constructor))` 在镜像加载时运行，用 `dlsym(RTLD_DEFAULT, ...)`
   动态解析所有 `il2cpp_*` 函数，编译期不链接任何 Unity 符号。
3. **定位**：遍历域内程序集，按名字找到游戏 image，再走到 `ShopItem` / `V3State` / `Progress`。
4. **打补丁**：读旧值 → 记日志 → 写新值。字段偏移由运行时提供，游戏更新重排字段也不会失效。
5. **验证**：写完后调用游戏自己的 `Price()` / `StockMax()` 复核，确认游戏读到的就是你写进去的值。

## 关键取舍：为什么 arm64 下方法体改写会失败

界面上的"库存上限"读的是 `Progress.StockMax()`，只改字段会让显示不对。要修就得把方法体换成
`return 999`。模组确实尝试了，并把结果如实写进日志：

- 对已签名镜像的代码页调 `mprotect(…PROT_WRITE…)` 会失败（该页的 max_protection 不含写）
- 退而求其次用 `mach_vm_protect(… VM_PROT_COPY)` 只能拿到私有副本，**CPU 取指取的仍是原始代码**
- 以 x86_64 走 Rosetta 时同一段代码能成功，因为翻译后的代码在进程可写的内存里

所以原生 arm64 下这个模组是**纯数据补丁**。这不是妥协，是刻意的设计：只改数据、不依赖改代码，
才能同时活过游戏更新并兼容两种架构。

## 文件

```
src/ptw_mod.c        模组本体（约 360 行，无第三方依赖）
ptw_mod.cfg          配置
install.sh           安装 / 修复脚本（启动器 + 备份 + 重签名）
entitlements.plist   重签名用的权限声明
```

## 安装

```bash
bash "PunchMods/install.sh"
```

游戏更新或 Steam「验证文件完整性」之后需要重跑一次，否则模组失效。

## 卸载

```bash
mv PunchMods/ptw_mod.dylib PunchMods/ptw_mod.dylib.off   # 只禁用
# 或完整还原：删掉启动器脚本，把 Punch The Walls.orig 改回原名
```

## 踩过的坑

- `arch -x86_64 ./binary` 会**静默剥离** `DYLD_*` 变量，dylib 根本不会加载，且不报错
- 动过 `.app` 里任何文件签名就失效；**动之前先用 `codesign -d --entitlements :-` 备份**
- arm64 上不要指望能写代码页，设计时就绕开它
- 每次写值都记录「旧值 → 新值」，把"游戏坏了"变成"第 240 行那次写入导致的"

英文版见 [README.md](README.md)。
