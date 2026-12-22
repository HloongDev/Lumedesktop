# 用 LumeNotify 发送本地提醒

运行同一目录里的 `LumeShell.exe` 后，可从 PowerShell 或本机 Agent 调用 `LumeNotify.exe`。命令只负责提交请求，收到结果后立即退出。提醒由 Lume 的本地提醒服务调度，无须保持终端或 Agent 会话。

## 在灵动岛中配置

1. 打开「桌面美化 → 灵动岛 → Agent 提醒」，点击「复制配置提示词」。提示词使用当前安装目录中的 `LumeNotify.exe`，不包含已有任务。
2. 将提示词粘贴给能执行本地程序的 Agent。试着说「20 分钟后提醒我看实验，之后每小时提醒一次，一共三次」。
3. 在「已有定时任务」里查看下次提醒时间、重复次数、提醒方式和任务 ID。点击「取消任务」并确认即可停止后续提醒。也可以点「新建提醒」直接添加。

「启用提醒」只控制本页和命令行创建的提醒。暂停期间仍可添加、查询和取消任务。恢复后每条逾期任务最多提醒一次。日历待办、喝水等内置提醒不受影响。更换默认提醒方式只影响之后未指定通道的新任务。

## 在 PowerShell 中试用

在程序目录执行。源码构建默认放在 `build-artifacts\native-rebuild\release`。

```powershell
# 先预览，检查时间，不会保存，也不要求 Lume 已启动
.\LumeNotify.exe --dry-run add --message '起来走走' --after 45m

# 即时通知和一次性提醒
.\LumeNotify.exe add --title '构建完成' --message '可以查看结果了'
.\LumeNotify.exe add --message '关火' --after 10m
.\LumeNotify.exe add --message '参加例会' --at 15:30 --channel island

# 从下一次 09:00 开始，每两小时提醒一次，共四次
.\LumeNotify.exe add --message '休息一下' --at 09:00 --every 2h --count 4

# 每 30 分钟一次，直到取消
.\LumeNotify.exe add --message '喝水' --every 30m --id water
.\LumeNotify.exe list
.\LumeNotify.exe cancel water
```

| 选项 | 约定 |
| --- | --- |
| `--message`、`--title` | 单行纯文本，正文必填，最多 255 个 UTF-16 代码单元。标题默认 Lume，最多 63 个代码单元。 |
| `--after` | 正整数加 `s`、`m`、`h` 或 `d`，例如 `90s`，最长 3650 天。 |
| `--at` | 本地时间 `HH:mm[:ss]` 取下一个该时刻。指定日期时用 `YYYY-MM-DDTHH:mm[:ss]`，过去或不存在的时间会报错。与 `--after` 互斥。 |
| `--every`、`--count` | 间隔至少 10 秒。省略首次时间时，在一个间隔后首次提醒。次数含首次，省略次数则持续到取消。间隔是固定时长，`1d` 表示 24 小时。 |
| `--channel` | 省略时使用应用中的默认设置。初始值 `auto` 依次尝试灵动岛、桌面弹窗和系统托盘。也可指定 `island`、`popup` 或 `tray`。 |
| `--id` | 可选，最多 64 个英文字母、数字、点、下划线或短横线。同名待执行提醒不会被覆盖。 |

提醒保存在当前 Lume 数据目录的 `cli-reminders.json`。队列最多 128 条。Lume 退出期间不会唤醒电脑。重启或休眠恢复后，每项逾期提醒最多补发一次，再按原间隔继续。全屏、游戏和锁屏等限制沿用各通道的策略。指定通道不可用时会稍后重试，例如关闭灵动岛后，`island` 会等待重新启用。系统也可能根据通知设置隐藏托盘消息。

## 接入能执行本地程序的 Agent

提醒内容会以明文保存在本地队列中，灵动岛也会记录已显示的通知。避免在标题和正文中放入密码或密钥。

也可以手动将下面的规则放入 Agent 的项目指令或工具说明，绑定同目录下的 `LumeNotify.exe` 为本地工具。让 Agent 负责理解自然语言，用程序路径和独立的参数数组调用工具。不要把用户原文拼进 Shell 脚本。

> 用户要求提醒时，提取正文、首次时间、间隔、次数和通道。用 `add --message` 提交，用户未指定提醒方式时省略 `--channel`。相对时间用 `--after`，明确日期时把「明天」等换成本地日历日期后使用 `--at`，周期用 `--every`。有歧义时先确认。用户想检查计划时用 `--dry-run add`。只有退出码为 0 且 JSON 中的 ok 为 true、status 为 scheduled，才告诉用户已安排，并返回首次时间、周期和 reminder.id。如果 paused 为 true，说明投递已暂停。收到取消请求时，按已知 ID 执行 `cancel`，不确定就先用 `list` 匹配。

例如用户说「20 分钟后提醒我看实验，之后每小时再提醒一次，一共三次」，对应参数为

```json
["add", "--message", "看实验", "--after", "20m", "--every", "1h", "--count", "3"]
```

除帮助外，标准输出为 UTF-8 JSON。`list` 返回 `jobs`，每条记录的 `nextAt` 为 Unix 毫秒时间戳，`intervalMs` 为间隔毫秒数，`remaining` 为剩余次数，0 代表持续重复。`scheduled` 表示已保存请求，`preview` 只校验参数，`cancelled` 表示已取消后续提醒。

`list` 返回 `jobs`、`paused` 和 `defaultChannel`。`--dry-run` 仅在本地解析参数，未指定通道时预览显示 `auto`，实际提交以后端回执为准。

失败时检查 `error`。`shell-not-running` 表示未找到同目录且同一桌面的 Lume。`unconfirmed` 表示未收到确认，先查 `list`，避免盲目重发。已投递的一次性提醒会从列表移除。
