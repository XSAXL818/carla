# 交付门禁（delivery gate）

**一句话**：提交产品代码时，如果 `acceptance/` 里没有一份比这些代码更新、且判定为 PASS 的验收报告，git 会拒绝这次提交。

## 为什么需要它

「提交前要找人独立验收」这条规则写在 agent 的提示词里，而提示词是会被跳过的——尤其当实现者自己交的报告写得很详细、有行号有日志时，读起来和验收报告没什么区别。

2026-12-01 我连着三轮跳过了独立验收（面板六项、两处缺陷修复、健康探测），每一轮都直接采信了实现者的自检。这不是记性问题，是判断被漂亮的自检报告说服了。

所以规则不能只活在提示词里。这个东西的判据由 git 提供，不由人提供。

## 它拦什么

暂存区里出现下列路径的改动时触发（`Unreal/CarlaUnreal/Source/TestPlatform/Platform/tools/delivery_gate.py` 的 `PRODUCT_PREFIXES`）：

- `Unreal/CarlaUnreal/Source/TestPlatform/**`
- `Unreal/CarlaUnreal/Plugins/Carla/**`

**不拦**（`PRODUCT_EXEMPT_MARKERS`）：

- `.../Platform/tools/**` —— 工具脚本本身
- `.../Platform/backend/tests/**` —— 后端单测
- 所有文档、`acceptance/` 自身

范围刻意收窄：如果什么都拦，大家会学会无脑 `--no-verify`，门禁就烂了。

## 它要什么

一份 `Unreal/CarlaUnreal/acceptance/**.md`，同时满足：

1. **修改时间**晚于本次提交里最新的产品文件（允许 60 秒松弛，因为报告随提交入库时时间戳会变成提交时间）
2. **判定为 PASS**——识别这些写法：
   - `verdict: PASS` / `verdict: PASS`（带粗体、表格、引用前缀都行）
   - `判定：PASS` / `结果：通过`
   - 单独一行的 `PASS`

判定为 `FAIL` 的报告会被明确排除，不会因为「有报告」就放行。

## 它不保证什么

- **不保证验收员真的独立**。报告可以是实现者自己写的。要判断这个，读报告里的 `agent:` 字段，或者看 `mission_log` 里记的「实现者 / 验收者」是不是同一个。
- **不保证验收质量**。门禁只保证「有人看过」，不保证「看的人认真」。

这两件事无法用代码强制，只能靠报告格式统一 + 事后可核查。

## 怎么装

`.githooks/` 是仓库内容，但 git 不会自动用它。每个 clone 装一次：

```powershell
pwsh -File Unreal\CarlaUnreal\Source\TestPlatform\Platform\tools\install-git-hooks.ps1
```

它做的事就一句：`git config core.hooksPath .githooks`。

`setup.ps1` 会自动跑这一步（`-Check` 模式下只报告状态，不安装）。检查是否已装：

```powershell
pwsh -File Unreal\CarlaUnreal\Source\TestPlatform\Platform\tools\install-git-hooks.ps1 -Check
# git hooks: armed (core.hooksPath = .githooks)
```

## 怎么绕过

```bash
git commit --no-verify
```

这是刻意留的逃生口。一个凌晨三点绕不过去的门禁，凌晨四点就会被删掉。

**规矩**：用了 `--no-verify`，在 commit message 里写一句为什么。这样「reviewed」和「skipped」在历史里是能分开的两件事，而不是看起来一样。

## 手工跑（不提交）

```powershell
python Unreal\CarlaUnreal\Source\TestPlatform\Platform\tools\delivery_gate.py
```

它读的是**暂存区**，所以要先 `git add`。退出码 0 = 放行，1 = 拒绝。

## 缺 python 时

hook 会找 `python3` / `python` / `py`，再退到 conda 与常见安装路径。都找不到时**放行并打印警告**——环境问题不该把所有提交堵死，那只会让人删 hook 而不是修环境。

## 三条自测（2026-12-01 做过）

| 场景 | 期望 | 实测 |
|---|---|---|
| 暂存区无产品代码 | 放行 | exit 0 |
| 暂存一个产品文件，无新报告 | 拒绝 | exit 1，列出 35 份报告及各自被排除的原因（都早于代码改动时间） |
| 补一份 PASS 报告 | 放行 | exit 0，`1 product file(s) covered by ...` |

第三条的真实输出：

```
delivery gate: refusing to commit product code without an acceptance report
==============================================================================

Product files in this commit:
  Unreal/CarlaUnreal/Source/TestPlatform/Private/GateProbe.cpp

Reports considered:
  Unreal/CarlaUnreal/acceptance/20261130T133253Z-short-map-name-launcher.md: older than the newest product change (2026-11-30 21:34 vs 2026-12-01 12:12)
  ... and 27 more
```

在真实 `git commit` 下也验过：探测用的产品文件被拦，`commit exit=1`。
