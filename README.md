# TongueDiagnosis - 舌苔诊断设备

基于 **ESP32-S3-EYE** 开发板的舌苔图像采集系统。最终目标是实现语音控制采集舌苔照片并自动上传至云端。

## 硬件要求

- **开发板**: ESP32-S3-EYE（官方版）
- **摄像头**: OV2640（板载）
- **显示屏**: ST7789 240×240 SPI LCD（板载）
- **存储**: microSD 卡（SDMMC 1-bit 模式）

## 项目结构

```
TongueDiagnosis/
├── CMakeLists.txt                  # 顶层 CMake 构建配置
├── sdkconfig                       # ESP-IDF 项目配置
├── dependencies.lock               # 组件依赖锁定
├── main/
│   ├── CMakeLists.txt              # 组件注册
│   ├── idf_component.yml           # 组件依赖（esp32-camera）
│   ├── main.c                      # 主程序：摄像头/LCD/命令处理
│   ├── sdcard_storage.c/.h         # SD 卡存储模块
│   ├── cloud_upload.c/.h           # 云端上传模块（占位接口）
│   └── xiaozhi_ai_bridge.h         # XiaoZhi AI 语音交互接口
├── managed_components/
│   └── espressif__esp32-camera/    # ESP32 摄像头驱动组件
├── .devcontainer/                  # Dev Container 配置
└── .vscode/                        # VS Code 开发配置
```

## 引脚定义

### LCD（ST7789）

| 功能 | GPIO |
|------|------|
| SCLK | 21   |
| MOSI | 47   |
| CS   | 44   |
| DC   | 43   |
| RST  | -（由 ESP 控制） |
| 背光 | 48（低电平有效） |

### 摄像头（OV2640）

| 功能  | GPIO |
|-------|------|
| XCLK  | 15   |
| SIOD  | 4    |
| SIOC  | 5    |
| D0-D7 | 11,9,8,10,12,18,17,16 |
| VSYNC | 6    |
| HREF  | 7    |
| PCLK  | 13   |

### SD 卡（SDMMC 1-bit）

| 功能 | GPIO |
|------|------|
| CLK  | 39   |
| CMD  | 38   |
| D0   | 40   |

## 完成状态

### ✅ 已完成

| 模块 | 说明 |
|------|------|
| **LCD 显示** | ST7789 240×240 SPI 驱动，支持背光控制、DMA 传输完成回调 |
| **OV2640 摄像头预览** | RGB565 格式实时采集，持续显示到 LCD |
| **JPEG 拍摄** | 切换摄像头至 JPEG 模式拍摄，然后自动恢复预览 |
| **SD 卡存储** | SDMMC 1-bit 模式挂载 FAT 文件系统，自动递增命名保存（`T0000001.JPG`） |
| **命令队列** | FreeRTOS 队列异步处理采集指令，支持 ISR 安全入队 |
| **小智 AI 回调接口** | `xiaozhi_ai_bridge.h` 声明了外部文本回调入口，解析"采集舌苔信息"指令 |
| **云端上传接口（占位）** | `cloud_upload.h` 定义了接口，但未实现实际上传逻辑 |

### ❌ 未完成（到达终点的必经之路）

| 模块 | 缺失内容 |
|------|----------|
| **小智 AI 核心集成** | 当前只有外部回调声明，缺少唤醒词、ASR、NLU 模型在 ESP32-S3 上的实际部署 |
| **Wi-Fi 联网** | 没有任何 Wi-Fi 初始化和配网代码，云上传和小智 AI 都需要网络 |
| **云端上传实现** | `cloud_upload.c` 仅打印日志并返回 `ESP_ERR_NOT_SUPPORTED`，需实现 HTTP/HTTPS 上传 |
| **语音/TTS 反馈** | 拍照完成后没有语音提示用户"拍摄成功/失败" |
| **WebSocket 连接** | 小智 AI 通常通过 WebSocket 连接服务器，尚未实现 |
| **配网机制** | 无 App 配网 / SmartConfig / 蓝牙配网 等交互方式 |

## 快速开始

### 环境准备

1. 安装 [ESP-IDF v5.1.4](https://docs.espressif.com/projects/esp-idf/en/v5.1.4/esp32s3/get-started/index.html)
2. 设置 IDF 环境变量 `IDF_PATH`

### 构建与烧录

```bash
cd TongueDiagnosis
idf.py set-target esp32s3
idf.py build
idf.py -p PORT flash monitor
```

## 工作流程（当前已完成部分）

```
上电 → LCD初始化 → 摄像头初始化(RGB565) → SD卡挂载
       ↓
摄像头实时预览 → LCD持续显示
       ↓
  [外部] xiaozhi_ai_on_text("采集舌苔信息")
       ↓
    命令队列 → app_cmd_task
       ↓
  ① 释放摄像头(deinit)
  ② 重新初始化摄像头(JPEG模式)
  ③ 拍摄一张 JPEG 照片
  ④ 释放摄像头(deinit)
  ⑤ 恢复预览模式(RGB565)
  ⑥ 保存 JPEG 到 SD 卡 (/sdcard/Txxxxxxx.JPG)
  ⑦ (预留) cloud_upload_image() 上传云端
```

## 最终目标流程

```
Wi-Fi配网连接
       ↓
小智AI语音唤醒 (WebSocket连接服务器)
       ↓
用户说"采集舌苔信息" → ASR/NLU 识别
       ↓
触发拍照 + 保存 SD 卡
       ↓
HTTP/HTTPS 上传至云端服务器
       ↓
TTS 语音反馈："采集完成，已上传"

## 许可

本项目基于 ESP-IDF 示例项目模板构建，遵循其原始许可条款。
