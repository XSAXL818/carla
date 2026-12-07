# 交付门禁（delivery gate）

**一句话**：提交产品代码时，如果 `acceptance/` 里没有一份比这些代码更新、且判定为 PASS 的验收报告，git 会拒绝这次提交（**agent 模式，默认**）。切到 **human 模式** 后由人工验收：闸门不要求报告，只把本次提交的产品文件列出来并放行。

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

## 验收模式：agent / human 可切换（2026-12-07）

「有人看过」这件事可以是 agent 看，也可以是人看。边开发边给建议时，人就是验收者，不需要为了过闸门专门产出一份报告文件。所以闸门有两个模式：

| 模式 | 行为 |
|---|---|
| agent（默认） | 现状：产品代码必须有比它更新、判定 PASS 的 acceptance/**.md，否则拒绝提交 |
| human | 放行，但打印「本次提交的产品文件」清单，让你清楚自己在验收什么；如果存在覆盖本次改动的 **FAIL** 报告，会作为警告打出来（不拦） |

**优先级**（第一个合法值生效）：

1. 命令行 --mode agent|human（一次性）
2. 环境变量 ACCEPTANCE_MODE
3. git 目录里的 acceptance-mode 文件（本机、不进版本库、不出现在 git status，由 --set-mode 写入）
4. 默认 agent

非法值会被报告并跳过，**永远退回严格模式** —— 拼错不会悄悄把闸门关掉。默认值保持 agent，所以别人 clone 下来不会自动变松。

**查看 / 切换**：

```powershell
python Unreal\CarlaUnreal\Source\TestPlatform\Platform\tools\delivery_gate.py --show-mode
python Unreal\CarlaUnreal\Source\TestPlatform\Platform\tools\delivery_gate.py --set-mode human
python Unreal\CarlaUnreal\Source\TestPlatform\Platform\tools\delivery_gate.py --set-mode agent

# 只对这一次提交生效：
$env:ACCEPTANCE_MODE='human'; git commit -m "..."
```

**human 模式不保证什么**：闸门只保证「你看到了清单」，不保证清单里的改动真的被验收过，也不保证判据匹配 —— 报告覆盖的是不是同一个交付物，代码判不出来（2026-12-07 Chief 就抓到 T-014 被一份覆盖另一交付物的 PASS 报告标成 done）。

**单测**：python -m pytest Unreal\CarlaUnreal\Source\TestPlatform\Platform\tools\tests\test_delivery_gate.py（12 项，全部在临时 git 仓库里跑，不碰真实暂存区）。

### 提交信息里的尾行：Acceptance-Mode: human

human 模式下，.githooks/commit-msg 会自动在 commit message 里追加一行（位置在最后一个正文行之后、git 的注释块之前）：

    Acceptance-Mode: human

于是历史里三件事一眼能分开：

| 提交 | 含义 |
|---|---|
| 带 Acceptance-Mode: human | 人工验收放行 |
| 不带尾行、但闸门放行 | agent 模式（acceptance/ 里有 PASS 报告） |
| 不带尾行、且用了 --no-verify | 跳过了闸门（commit-msg 也不跑，所以没有尾行） |

细节：

- agent 模式不写任何尾行 —— 报告本身就是记录。
- 作者自己写了以 Acceptance-Mode: 开头的行（比如 Acceptance-Mode: agent）时不再追加，不覆盖人工写的内容。
- 提交信息为空（只有注释）时不追加，让 git 照常中止提交。
- 找不到 python 时 hook 放行、不加尾行：它从不因为自己出问题而拦提交。
