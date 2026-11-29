# TrafficMonitor Traffic Stats Plugin

[简体中文](./README.md) | English

Which app is using your bandwidth? `ProcessTrafficPlugin` is a third-party plugin for [TrafficMonitor](https://github.com/zhongyang219/TrafficMonitor). See per-process download and upload rates on your desktop, expand a process to inspect remote IP addresses, or compare process and adapter traffic over a selected period.

[Installation](#install) · [Upgrading](#upgrade) · [FAQ](#faq)

<img width="443" height="440" alt="image" src="https://github.com/user-attachments/assets/9ee482b9-0ce8-4870-9cec-014c1b1deb9e" />

Widgets can be adjusted to have a transparent background.

<img width="443" height="440" alt="image" src="https://github.com/user-attachments/assets/2592e933-7d92-4a46-8e74-155bcaebcf0c" />


<img width="900" height="831" alt="image" src="https://github.com/user-attachments/assets/f887b1c2-759f-45e4-a9f9-179c383a47d4" />


<summary>Preview the details window with IPv4 and IPv6 traffic expanded (sample data)</summary>

<img width="900" height="831" alt="image" src="https://github.com/user-attachments/assets/04953e91-d9f9-4bb2-a8e6-8532eda6e0b6" />


<a id="install"></a>
## Installation and first use

1. Use Windows x64 and a version of TrafficMonitor that supports plugin API `7`. Download the prebuilt plugin from Releases above. 
2. Exit TrafficMonitor. Place the plugin DLL from the release package in the `plugins/` folder beside `TrafficMonitor.exe`. When updating, replace the old DLL so that only one copy of the plugin is installed. If you have legacy history, see [Upgrading](#upgrade) first.
3. Start TrafficMonitor **as administrator** and confirm the plugin is loaded in the plugin manager. On first use, the desktop widget is visible and stays on top.
4. Select **Open traffic details** on the widget. Alternatively, right-click the plugin in TrafficMonitor’s plugin manager and choose **Traffic Details**. Select **Options** in the details window to choose an adapter, change the language, or adjust the display.

## Everyday use

| To… | Do this |
| --- | --- |
| Watch the desktop rankings | In **Plugin Options**, choose 3 to 20 rows by typing a number, using the stepper, or scrolling the mouse wheel. Drag the title bar to move the widget, toggle always-on-top, or close it. While the widget is open, the host tooltip omits the plugin rankings; closing it restores your previous tooltip setting. |
| Show just the widget text | The transparency button toggles between 0% and 100%; use Options for values in between. Above 50%, the widget hides the adapter speed row and uses larger, bold text without resizing. At 100%, unused rows show no placeholders. |
| Inspect remote IP addresses | Click the arrow at the left of a process row to expand its IPv4 and IPv6 traffic. Right-click a field to copy its value or the whole row. Expanding a live entry pauses the display; expanding a history entry does not. |
| Review or export history | Open **Total traffic**. The first visit shows today from 00:00 to now. Choose a day, week, month, year, or custom range; use **Pause** and **Resume** to control refresh. The window remembers the range and refresh state when reopened. Collapsing the summary leaves **Details** and **Export** available. Choose process or adapter history when exporting. |
| Change names, language, or adapter | App labels prefer shortcut names or program descriptions; you can switch back to raw process names. The UI follows TrafficMonitor’s language by default, or you can select English or Chinese. Use automatic or fixed adapter selection. Hiding anonymous PID rows does not change totals. |

<a id="upgrade"></a>
## History and upgrades

Plugin data lives in `history/` beside `TrafficMonitor.exe`. To back it up, exit TrafficMonitor and copy the entire directory.

| File or directory | Contents |
| --- | --- |
| `app_traffic_history/` | Per-process traffic history, application dictionary, and summaries. |
| `network_traffic_history/` | Independently sampled adapter traffic. The plugin does not read TrafficMonitor’s own history. |
| `ip_traffic_history/` | Per-minute remote IP details for the most recent **30 days**. This limit does not apply to process or adapter totals. |
| `app_traffic_state.tsv` | Interface settings, window positions and sizes, and cached cumulative totals. |
| `traffic_diagnostics.log` | Startup diagnostics. Each launch starts a new log; logging stops after 30 seconds of stable operation. Enable **Persistent logging** to investigate an intermittent issue. |

**Upgrading from a legacy directory or format:** Exit TrafficMonitor and back up both the old data and any existing `history/` folder. Place the release package’s `HistoryTrafficTool/` directory beside the host executable or in a subdirectory, then run [UpdateTrafficHistory.cmd](./HistoryTrafficTool/UpdateTrafficHistory.cmd). The tool detects the format. Wait for it to finish before restarting TrafficMonitor. If both locations contain data, do not merge or overwrite them by hand. Leave the host’s own `history_traffic.dat` and `history_traffic.dat.bak` in place. Fresh installations do not need migration.

<a id="faq"></a>
## FAQ

**Why don’t process totals match adapter totals?** Adapter totals come from byte counters on the selected interface. Process totals attribute TCP/UDP activity to applications, can include virtual adapters and tunnels, and exclude local loopback. These are different measurements. When comparing with TrafficMonitor, select the same adapter and compare **bytes added over the same start and end times**. Switching adapters affects future samples, not past records.

**Why is some traffic missing from a range total?** An adapter sample that crosses a query boundary is reported separately. Its bytes are neither split proportionally nor added to the range total. Incomplete sample coverage means part of the period was not observed, not that traffic was zero. Pausing the display does not stop background collection.

**What if process data is missing or shows `n/a` after restart?** For `StartTrace failed`, first check that TrafficMonitor is running as administrator. Open plugin diagnostics to check collection status, lost events, and history writes. After an unexpected shutdown, the plugin attempts to preserve damaged files in the corresponding `recovery/` folder and rebuild from trusted records. It does not estimate unsaved traffic. If errors persist, exit the host and back up all of `history/` before investigating; do not delete checkpoints or the application dictionary.

## Technical details and build

<details>
<summary>Collection, time boundaries, and write protection</summary>

- Adapter sampling takes differences between 64-bit counters roughly once per second. Automatic selection prefers physical adapters and compares successive valid samples, not totals since boot. Short samples within one minute can be merged; longer samples and those crossing a minute retain their actual endpoints. The UI filters by local time; adapter exports use UTC.
- Per-process collection uses ETW. TCP connections can switch to Windows TCP EStats after endpoint, lifecycle, and sequence checks. A source switch does not replay previously counted bytes; uncertain intervals are marked incomplete. Full executable paths distinguish same-name applications, and unattributed bytes remain under anonymous PIDs.
- History writes flush file buffers before replacement and retry on failure. Commit IDs and checksums guard against replay after restart. A damaged dictionary or a conflict between the append journal and raw history blocks unsafe writes. Old process history is not backfilled into adapter or IP history. Daily `.quality.tsv` files describe source and quality; they are not additional traffic to sum.

</details>

Only source builds require Visual Studio or Build Tools, MSVC v145, and the Windows SDK. From the solution directory, run:

```powershell
msbuild "ProcessTrafficPlugin.sln" /p:Configuration=Release /p:Platform=x64
```

The build produces `ProcessTrafficPlugin.dll` in the solution directory.
