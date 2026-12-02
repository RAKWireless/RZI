# RAK3372-F MCUboot 升级与回滚日志说明

适用于 RAK3372-F / STM32WLE5、RZI AT 示例和启用了 INFO 进度日志的 MCUboot scratch 交换固件。使用开发板的 USB-UART 控制台，波特率 **115200**。本次实测对应 Windows **COM17**，测试时以本机实际端口为准。请在复位或断电前开始录制，覆盖到应用启动。

AT 示例默认关闭 MCUboot 日志。测试前，按仓库说明应用 west 补丁，将 `samples/at/sysbuild/mcuboot.conf` 中的 `CONFIG_MCUBOOT_LOG_LEVEL_OFF=y` 临时替换为 `CONFIG_MCUBOOT_LOG_LEVEL_INF=y`，然后重新构建并烧录。

## 如何判读

- `Swap type: none` 表示本次启动无需交换。结合 `Image version` 和应用启动输出确认实际启动的版本。
- `Swap type: test` 表示试运行升级。新版启动后若未确认，下次启动会触发回滚。
- `Swap type: perm` 表示永久升级。该镜像无需通过试运行确认。
- `Swap type: revert` 表示试运行镜像未确认，MCUboot 将旧镜像换回主槽。
- `fail` 和 `panic` 是失败类型，分别表示待运行镜像无效和遇到不可恢复错误。请保留前后的错误行和最终启动结果。
- `Swap progress: 已完成组数/总组数 (百分比)` 在一组 Flash 扇区完成交换且进度标记写入成功后打印。组数随镜像大小和分区配置变化，百分比向下取整，`100%` 表示扇区交换完成。还需要检查 `Image version`、`Jumping to the first image slot` 和应用启动输出。
- `Resuming swap: N/M complete` 表示从 Flash 中恢复出已完成的组数。随后从下一组继续，恢复段可能直接打印续交换日志。
- `Boot source: primary slot` 或 `Boot source: none` 描述 scratch 交换状态记录的来源。实际启动结果以镜像版本、跳转和应用日志为准。
- `Primary image` 和 `Scratch` 行用于辅助定位。对 `copy_done` 和 `image_ok`，日志枚举 `0x1` 表示已设置，`0x2` 表示无效，`0x3` 表示未设置。

## 真机日志节选

**正常启动。** 无待处理交换，旧版应用正常启动。

```text
I: Image index: 0, Swap type: none
I: Image version: v0.0.0
I: Jumping to the first image slot
+EVT:BOOT:RZI_0.1.0_rak3372_f
```

**试升级及中途复位。** 测试镜像直接写入外部 Flash 的 `slot1`，首次启动进入 TEST 交换。交换中通过 J-Link 复位，重新启动后恢复进度并完成交换。以下省略中间的进度行。

```text
I: Image index: 0, Swap type: test
I: Starting swap using scratch algorithm.
I: Swap progress: 1/22 (4%)
```

```text
I: Starting swap using scratch algorithm.
I: Resuming swap: 10/22 complete
I: Swap progress: 11/22 (50%)
I: Swap progress: 22/22 (100%)
```

**未确认回滚。** 试运行镜像未确认，再次复位后执行 REVERT，旧版应用重新启动。

```text
I: Image index: 0, Swap type: revert
I: Swap progress: 22/22 (100%)
I: Image version: v0.0.0
I: Jumping to the first image slot
+EVT:BOOT:RZI_0.1.0_rak3372_f
```

## 测试步骤与通过条件

先记录旧版 A 和新版 B 的镜像版本，确认 A 正常启动，且没有待处理的交换。每次记录切断电源或触发复位的具体时点。

1. **试升级与回滚。** 用测试升级方式写入 B。复位后应看到 `test`，进度达到 `100%`，并启动 B。保持 B 未确认，再次复位应看到 `revert`，进度达到 `100%`，并启动 A。
2. **交换中断后恢复。** 在 `Swap progress` 已出现且尚未达到 `100%` 时中断。重启后应看到 `Resuming swap`，并从已保存的组数继续到 `100%`。确认最终启动的版本符合本次交换方向。上面的真机记录覆盖了 J-Link 复位，物理断电需单独验证。
3. **全量镜像写入中断。** 在应用写入 `slot1` 的过程中断电，此时最后一块尚未写完且尚未设置 TEST 标记。重新上电后预期看到 `none`，并启动 A。此项为代码预期，待通过实际全量升级入口断电验证。
4. **差分重建写入中断。** 先确认该版本的差分实现以 A 为基线，将重建镜像写入 `slot1`，并在完整写入和校验后设置升级标记。满足该条件时，在重建写入过程中断电，重新上电后预期看到 `none`，并启动 A。若实现会原地修改 `slot0`，需按实际恢复机制制定通过条件。此项尚未实测。

提交测试结果时，请附主控板型号、固件构建版本、A/B 镜像版本、升级方式、中断方式与时点，以及覆盖中断前后和应用启动的原始串口日志。若启动异常，请保留完整输出。
