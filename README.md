# nRF54L DK PDM 录音测试例程

这个工程用于在 nRF Connect SDK 3.2.x 环境下，基于 nRF54L DK 测试 PDM 驱动和 PDM 麦克风录音效果。例程会采集 PCM 原始音频数据，并将 500 KB 录音数据保存到 nRF54L15 内部 RRAM flash，之后可使用 J-Flash 从指定地址读出。

## 硬件平台

- 开发板：nRF54L DK
- SoC：nRF54L15
- SDK：nRF Connect SDK 3.2.x
- PDM 外设：`pdm20`

## PDM 引脚

| 信号 | 引脚 |
| --- | --- |
| `PDM_CLK` | `P1.12` |
| `PDM_DIN` | `P1.13` |

设备树配置位于：

- `boards/nrf54l15dk_nrf54l15_cpuapp.overlay`

## 功能说明

- 默认不启动 PDM 录音。
- 按下 `button1` / `sw1` 后开始录音。
- 程序先擦除 PCM 存储区，再启动 PDM。
- 录音数据直接以 PCM 原始格式写入内部 RRAM flash。
- 写满 500 KB 后自动停止 PDM。
- 串口只输出日志，用于提示录音开始、擦除、完成和 flash 读取地址。

## PCM 数据格式

- 格式：裸 PCM，无 WAV 头
- 采样率：`16000 Hz`
- 位宽：`16-bit`
- 字节序：小端，`S16LE`
- 声道数：双声道
- 声道排列：左右声道交错，`L/R interleaved`
- 数据长度：`500 KB`，即 `512000 bytes`

## Flash 存储地址

录音数据写入 nRF54L15 内部 RRAM flash 的固定区域。

| 项目 | 地址 / 长度 |
| --- | --- |
| 起始地址 | `0x000B6000` |
| 长度 | `0x0007D000` (`512000 bytes`) |
| 终止地址 | `0x00133000` |

注意：终止地址 `0x00133000` 是结束边界地址，不包含在数据范围内。J-Flash 读取时使用起始地址 `0x000B6000` 和长度 `0x0007D000`。

该区域占用了默认分区中的 `slot1_partition` 位置，用作本例程的 PCM 存储区。如果后续需要 MCUboot 双 slot DFU 升级，需要重新规划 flash 分区。

## 构建

在 NCS 3.2.x 工具链环境中执行：

```powershell
west build -b nrf54l15dk/nrf54l15/cpuapp -p always .
```

## 烧录

```powershell
west flash
```

## 使用流程

1. 连接 PDM 麦克风到 `P1.12` 和 `P1.13`。
2. 编译并烧录工程到 nRF54L DK。
3. 打开串口日志，波特率为 `1000000`。
4. 按下 `button1` / `sw1` 开始录音。
5. 等待日志提示录音完成。
6. 使用 J-Flash 从 `0x000B6000` 读取 `0x0007D000` 字节。
7. 将读出的二进制文件按 `S16LE / 16000 Hz / 2ch` PCM 格式播放或分析。
