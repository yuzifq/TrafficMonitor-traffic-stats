# TrafficMonitor 流量统计插件

简体中文 | [English](./README.En.md)

哪个程序正在占用带宽？`ProcessTrafficPlugin` 是 [TrafficMonitor](https://github.com/zhongyang219/TrafficMonitor) 的第三方插件：在桌面看进程上传、下载排行，展开查看远端 IP，或按时段对照进程流量和网卡流量。

 [安装](#install) · [旧版升级](#upgrade) · [常见问题](#faq)

<img width="418" height="440" alt="image" src="https://github.com/user-attachments/assets/8c2b3a19-b764-4f9d-8d65-28f79f64ad7f" />

小组件可以调整为透明背景。

<img width="418" height="440" alt="image" src="https://github.com/user-attachments/assets/c7ebe5a7-1d97-4def-8832-ac93f8c123c9" />



<img width="900" height="831" alt="image" src="https://github.com/user-attachments/assets/19b8def3-3e5f-4503-abe9-985d59003e74" />


<summary>查看详情窗口：展开一个进程的 IPv4 / IPv6 明细（示例数据）</summary>
  
<img width="900" height="831" alt="image" src="https://github.com/user-attachments/assets/5775126e-75de-456c-b8a0-a8212a9ad98b" />


<a id="install"></a>
## 安装与首次使用

1. 准备 Windows x64 和支持插件 API `7` 的 TrafficMonitor。从上方 Releases 下载预编译插件。
2. 退出 TrafficMonitor，将发布包内的插件 DLL 放入 `TrafficMonitor.exe` 旁的 `plugins/`。更新时替换旧 DLL，同一插件只保留一份。已有旧版历史请先看[升级说明](#upgrade)。
3. 以**管理员身份**启动 TrafficMonitor，在插件管理器中确认插件已加载。首次启动默认显示置顶小组件。
4. 点击小组件的「打开主界面」。也可以在 TrafficMonitor 插件管理器中右键本插件，选择「流量详情」。在详情窗口点「选项」可以选择采集网卡、切换语言或调整显示。

## 日常使用

| 想做什么 | 怎么操作 |
| --- | --- |
| 在桌面看排行 | 在「插件选项」中将行数设为 3 至 20，可直接输入、点击步进按钮或滚动鼠标滚轮。拖动标题栏可移动小组件，也可切换置顶或关闭。小组件打开时，宿主悬浮提示不重复显示插件排行；关闭后按原设置恢复。 |
| 让小组件只显示文字 | 透明度快捷按钮可在 0% 和 100% 间切换，也可在选项中微调。超过 50% 时隐藏网卡速率行，文字加粗、放大，窗口大小不变；100% 时不显示空行占位符。 |
| 查看某个程序连接的 IP | 点击进程行左侧的小箭头，展开 IPv4 / IPv6 明细。右键字段可复制该值或整行。展开实时明细会自动暂停界面刷新；展开历史明细不会暂停。 |
| 查历史或导出 | 进入「总流量」，首次显示当天 00:00 至当前时间。可按日、周、月、年或自定义时段查询，用「暂停刷新／继续刷新」控制更新。重开时恢复上次的时段和刷新状态。底部统计表可收起，「详细信息」和「导出」仍可用；导出时可选进程或网卡历史。 |
| 切换名称、语言或网卡 | 插件优先显示快捷方式名称或程序描述，可切回原始进程名。语言默认跟随 TrafficMonitor，也可手动切换中英文。采集网卡可自动选择或固定，隐藏匿名 PID 不会改变总量。 |

<a id="upgrade"></a>
## 历史数据与旧版升级

插件数据在 `TrafficMonitor.exe` 同目录的 `history/` 中。备份时请先退出 TrafficMonitor，再复制整个目录。

| 文件或目录 | 用途 |
| --- | --- |
| `app_traffic_history/` | 按进程保存的流量历史、应用字典和汇总。 |
| `network_traffic_history/` | 所选网卡的独立采样记录，不读取 TrafficMonitor 官方历史。 |
| `ip_traffic_history/` | 按分钟保存的远端 IP 明细，保留最近 **30 天**。此限制不适用于进程和网卡总量。 |
| `app_traffic_state.tsv` | 保存界面设置、窗口位置与大小，以及累计值缓存。 |
| `traffic_diagnostics.log` | 启动诊断日志。每次启动重新写入，稳定运行 30 秒后停止；需要排查间歇性问题时可开启「持续日志」。 |

**从旧目录或旧格式升级：** 退出 TrafficMonitor，备份旧数据以及已有的 `history/`。将发布包中的 `HistoryTrafficTool/` 放在主程序目录或其子目录，运行 [UpdateTrafficHistory.cmd](./HistoryTrafficTool/UpdateTrafficHistory.cmd)。工具会检测格式；等它完成后再启动主程序。新旧目录都有数据时，不要直接合并或覆盖。宿主的 `history_traffic.dat` 和 `history_traffic.dat.bak` 不属于插件，保留在原处。全新安装无需迁移。

<a id="faq"></a>
## 常见问题

**为什么进程合计和网卡总量不同？** 网卡统计来自所选接口的字节计数；进程统计按 TCP/UDP 活动归属，可能包含虚拟网卡或隧道流量，并过滤本机回环。两者不是同一组计数。与 TrafficMonitor 官方统计对比时，请选同一网卡、同一起止时间，比较**新增流量**。切换网卡只影响之后的采集，不改变已有历史。

**为什么上一分钟有流量，区间总量里却没有？** 跨越查询边界的网卡采样列为「边界待归属」，不按比例拆分，也不加入区间合计。「采样覆盖」不足表示那段时间没有完整观测，不等于零流量。暂停窗口刷新不会暂停后台采集。

**没有进程数据或重启后显示 `n/a` 怎么办？** 若出现 `StartTrace failed`，先确认是以管理员身份启动的 TrafficMonitor。查看插件诊断中的采集状态、事件丢失和历史保存状态。异常关机后，插件会尽量保留损坏文件到相应的 `recovery/`，从可信记录恢复；未落盘的数据不会估算补齐。若仍报错，先退出并备份整个 `history/`，不要删除检查点或字典。

## 技术细节与编译

<details>
<summary>采集口径、时间边界与写入保护</summary>

- 网卡按约 1 秒的间隔读取 64 位累计字节并计算增量；自动选择优先物理网卡，比较的是相邻有效采样，而非开机累计值。同一分钟的短采样可合并；跨分钟或长采样保留真实起止时间。界面按本地时间筛选，网卡导出使用 UTC。
- 进程采集使用 ETW；对通过端点、生命周期和序列验证的 TCP 连接，可使用 Windows TCP EStats。切换来源不重算已记流量，无法确认的区间标记为不完整。同名应用可按完整可执行路径区分，无法确认归属的流量保留在匿名 PID 下。
- 历史文件替换前显式刷盘，写入失败会重试。提交 ID 和校验值防止重启后重复累计；字典损坏或追加日志与原始历史冲突时停止不安全写入。旧进程历史不会补写成网卡或 IP 历史。每日 `.quality.tsv` 是来源与质量信息，不能当作另一份流量相加。

</details>

仅自行编译时需要 Visual Studio 或 Build Tools、MSVC v145 和 Windows SDK。在解决方案目录运行：

```powershell
msbuild "ProcessTrafficPlugin.sln" /p:Configuration=Release /p:Platform=x64
```

输出为解决方案目录中的 `ProcessTrafficPlugin.dll`。
