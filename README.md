# Blue Tech-Anime Eyes

为 Waveshare ESP32-S3-DualEye-LCD-1.28（两块 240×240 GC9A01 圆屏）从零编写的
单色蓝色眼球固件。不使用 LVGL、不依赖官方 demo，所有画面由
`main/eye_render.c` 渲染。

![10 种情绪双眼演示](docs/demo.gif)

> 22 秒双眼演示 GIF：按顺序展示全部 10 种情绪（每种约 2.2 秒），情绪之间带有
> 亮度淡出淡入的眨眼过渡；底部标出当前情绪名称、瞳孔形状与整眼风格。

## 设计

- 整颗眼球是纯蓝色发光虹膜，没有眼白、眼睑、睫毛、眉毛或粒子。
- **无眼睑眨眼**：眨眼通过整颗眼球亮度淡出到接近全黑再淡入实现，切换表情
  时也以同样的亮度过渡隐藏虹膜和瞳孔的切换。
- **每种情绪是一整套眼球设计**（不只是换瞳孔）：虹膜渐变、纤维密度、
  断续光环、外圈轨道弧、主次高光、扫光速度、背景光晕、呼吸节奏都随情绪
  改变，并配合专属瞳孔形状。
- 虹膜静态纹理烘焙在极坐标 RGB565 表里，每帧只叠加旋转扫光、瞳孔、
  高光和亮度过渡，保持流畅。

## 10 种情绪（瞳孔 + 整眼设计）

| 编号 | 名称 | 瞳孔形状 | 整眼设计 |
|------|------|----------|----------|
| 0 | NEUTRAL 平静 | 圆形 | 均衡环纹、稳定高光 |
| 1 | HAPPY 开心 | 微笑月牙 | 更亮、宽环、大圆高光、轻快呼吸 |
| 2 | LOVE 心动 | 爱心 | 强内发光、成对柔环、双高光、心跳缩放 |
| 3 | EXCITED 兴奋 | 五角星 | 最亮、锐利双环、快扫光、多重星芒 |
| 4 | SURPRISED 惊讶 | 空心圆环 | 细亮外环、小而锐的瞳孔与高光 |
| 5 | ANGRY 生气 | 竖瞳 | 暗色针状纤维、硬环、窄高光、轻微颤动 |
| 6 | SAD 难过 | 水滴 | 低亮度、宽而柔的环、强底部反光 |
| 7 | SLEEPY 困倦 | 横瞳 | 最暗、大而散的环、缓慢转动、长眨眼 |
| 8 | CONFUSED 困惑 | 菱形 | 稀疏错位环、左右眼反向看 |
| 9 | DIZZY 眩晕 | 旋转螺旋 | 螺旋虹膜持续旋转、反向快速外环 |

## 串口控制协议

协议定义与实现随项目采用 MIT + NO CLAUDE（MITNC-1.0）许可。

板子通过 USB-Serial/JTAG 提供一个面向外用程序的精简文本协议。外部只负责
**切换表情、调整亮度、查询状态**，每条命令都有 `OK` 或 `ERR` 回应；
视线、瞳孔形状、眨眼、光效等全部由每种表情内部自动管理。

- 端口：`/dev/ttyACM0`（Windows 下为 `COMx`，macOS 为 `/dev/cu.usbmodem*`）
- 参数：**115200 8N1**，无流控
- 格式：一行一条命令，以 `\n` 结束（`\r` 会被忽略）；命令大小写不敏感
- 回应：每条命令返回一行 `OK ...` 或 `ERR <code> <reason>`
  - code 1：未知命令；2：参数错误；3：参数越界；4：行太长

命令表：

| 命令 | 说明 | 回应示例 |
|------|------|----------|
| `PING` | 连通性检测（协议心跳） | `OK PONG` |
| `VER` | 查询协议/固件版本 | `OK VER 1 PROTO 1 EYES 10` |
| `HELP` 或 `?` | 打印命令列表 | `OK HELP PING|VER|STATE|...` |
| `STATE` 或 `S` | 查询当前表情、亮度、自动轮播和帧率 | `OK STATE EMO=0 NAME=NEUTRAL AUTO=1 BL=70 FPS=19.5` |
| `EMO <0-9\|名称>` | 切到指定表情并关闭自动轮播 | `OK EMO 3 EXCITED` |
| `NEXT` | 切到下一个表情 | `OK EMO 4 SURPRISED` |
| `AUTO [0\|1]` | 查询/开关自动轮播 | `OK AUTO 1` |
| `BL [0-100]` | 查询/设置屏幕背光亮度（百分比） | `OK BL 80` |

旧版单字符命令仍作为单字符行兼容：`0`–`9`（等同 `EMO`）、`n`（等同
`NEXT`）、`h`/`?`（等同 `HELP`）。

10 种表情编号：`0 NEUTRAL`、`1 HAPPY`、`2 LOVE`、`3 EXCITED`、
`4 SURPRISED`、`5 ANGRY`、`6 SAD`、`7 SLEEPY`、`8 CONFUSED`、`9 DIZZY`。

示例（Python）：

```python
import serial, time
s = serial.Serial('/dev/ttyACM0', 115200, timeout=1)
def cmd(text):
    s.write((text + '\n').encode())
    return s.readline().decode().strip()

print(cmd('STATE'))       # OK STATE EMO=0 NAME=NEUTRAL AUTO=1 BL=70 FPS=19.5
print(cmd('EMO 3'))       # OK EMO 3 EXCITED
print(cmd('BL 60'))       # OK BL 60
```

示例（Linux shell）：

```bash
printf 'EMO 2\n' > /dev/ttyACM0
```

**BOOT 键 (GPIO0)**

- 短按：切换到下一表情
- 长按（>0.7 秒）：开关自动轮播

## 工程结构

```
emotion_eyes/
├── main/
│   ├── eye_core.h       帧状态、接口定义
│   ├── eye_render.c     蓝色眼球渲染器（背景/虹膜/瞳孔/高光/亮度眨眼）
│   ├── emotion.c        表情状态机（虹膜 mood、瞳孔形状、亮度眨眼、扫视）
│   ├── eye_protocol.c   串口文本协议（表情/亮度/状态/回应）
│   ├── eye_display.c    双 GC9A01 驱动（SPI 80MHz、乒乓条带 DMA）
│   └── main.c           主循环（双核渲染）、按键、串口控制
├── tools/
│   ├── preview.c        主机端渲染 10 状态拼图（PPM）
│   └── preview_gif.c    主机端渲染动画（RAW → GIF，支持逐情绪演示模式）
└── docs/
    ├── demo.gif         10 种情绪双眼演示 GIF（README 主图）
    ├── emotions.png     10 种情绪静态拼图
    └── preview.gif      16 秒自动轮播预览
```

## 主机端预览（不需要开发板）

```bash
gcc -O2 -o /tmp/preview tools/preview.c main/eye_render.c main/emotion.c -lm
/tmp/preview /tmp/preview.ppm
gcc -O2 -o /tmp/preview_gif tools/preview_gif.c main/eye_render.c main/emotion.c -lm
/tmp/preview_gif /tmp/anim.raw 16 12 -1
/tmp/preview_gif /tmp/demo.raw 2.2 10 -2   # 逐情绪演示（每种 2.2 秒）
```

渲染器是纯 C、无 ESP-IDF 依赖，主机和设备共用同一份 `eye_render.c` / `emotion.c`。

## 编译与烧录

需要 ESP-IDF ≥ 5.4（本项目在 ESP-IDF v6.1 下构建通过）。

```bash
idf.py set-target esp32s3
idf.py build
idf.py -p /dev/ttyACM0 flash
```

## 性能

- 分辨率 240×240×2 屏，RGB565。
- 每个情绪的静态虹膜（渐变、纤维、环纹、反光）在切换时烘焙为一张极坐标
  RGB565 纹理表；每帧只叠加旋转扫光、瞳孔形状、高光和亮度眨眼。
- 每帧按 16 行条带渲染到内部 RAM 乒乓缓冲，边渲染边 DMA；左眼在主任务
  （core 0），右眼在独立任务（core 1）并行渲染。
- 实测约 **19–20 fps**（frame 50ms），长时间运行稳定。

## 硬件引脚（来自 Waveshare 原理图）

| 功能 | GPIO |
|------|------|
| SPI SCLK / MOSI / MISO | 41 / 42 / 40 |
| LCD1 CS / DC / RST / BL | 47 / 45 / 48 / 46 |
| LCD2 CS / RST / BL | 38 / 8 / 39 |
| BOOT 按键 | 0 |

## License

MIT + NO CLAUDE License (MITNC-1.0). See [LICENSE](LICENSE).
