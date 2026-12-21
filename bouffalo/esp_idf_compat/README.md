# ESP-IDF 基础接口兼容层

面向 BL616CL 与 Bouffalo SDK。这里不引用任何应用业务头文件。基础、网络与音频模块均只实现所需的接口子集，不是完整 ESP-IDF。

## 使用方式

SDK 工程调用 `find_package(bouffalo_sdk ...)` 后用 `sdk_set_main_file` 选择 `src/entry.c`，再调用 SDK 的 `project(...)`。引入 `compat.cmake`，对调用 ESP 接口的目标使用 `esp_compat_attach(app)`，为入口所属的 ELF 目标单独添加 `include` 私有目录。应用提供一个 C 链接的 `void app_main(void)`。入口用 12 KiB 栈创建该任务并从 main 返回，SYSINIT 负责初始化调度器、C++ 构造函数和 PSM。

启用 SYSINIT、FreeRTOS、POSIX、LittleFS、LITTLEFS_KV_EASYFLASH、分区表和 TLS 指针。参考本次集成工程中的 defconfig。C++ 代码使用 C++17 和 SDK 的 pthread 实现，没有 pthread 断言占位函数。

## 当前范围

- `esp_err.h` 和 `esp_log.h` 提供常用错误码、错误名、ESP_ERROR_CHECK 和 E/W/I/D/V 宏。错误检查失败打印上下文并终止。默认日志级别为 3，可用 BL_ESP_LOG_LEVEL 调整。
- `freertos/` 转接原生头文件。通过 `freertos/task.h` 调用的动态任务创建和栈余量查询使用字节。SDK 自己使用 `task.h`，栈单位仍是 StackType_t。尚未覆盖多核绑定、静态任务字节换算等扩展。
- `esp_timer.h` 使用 mtimer 读取单调时间，独占 timer1 比较器和中断。适用 40 MHz 晶振。片内 RAM 中的 4 KiB 工作栈调度最多 24 个定时器，支持单次、周期、重启、停止、删除和漏期合并。仅提供任务回调，ISR 模式明确返回 ESP_ERR_NOT_SUPPORTED。请保持回调简短。
- `nvs_flash.h` 和 `nvs.h` 支持默认存储、只读和读写句柄、字符串、i32、u8、删除键和清空命名空间。16 个并发句柄，命名空间和键最长 15 字节，字符串含结尾零最多 4000 字节。所有记录共用一个最多 8192 字节的版本化 KV 值，每条记录有 35 字节头，命名空间也占一条记录。此格式和原生 ESP Flash 镜像、旧工程的配置文件不互通。
- 存储使用互斥锁串行化，在每次更改时同步写入，重复写相同值会跳过 Flash 写入。commit 校验句柄，写入错误已经在 set 或 erase 返回。每次读写需要最多 8 KiB 的临时缓冲。适用于低频配置，避免在音频回调或中断里调用。清除默认存储只删除兼容层自己的一条 KV，不调用 lfs_kv_clear。损坏的记录会返回错误。
- 基础构建不加入网络、音频或设备业务。兼容头只对需要它们的目标生效，避免污染 SDK。
- `src/cxx_guard.c` 对接 GCC RV32 的 8 字节局部静态守卫，避免预编译 libsupc++ 使用 4 字节 pthread 互斥量去承载 SDK 的 92 字节对象。仅针对本目标链接三个 guard 包装函数。不能从 ISR 初始化局部静态对象。

## 可选网络层

在 `esp_compat_attach(app)` 之后引入 `network.cmake`，再调用 `esp_compat_attach_network(app)`。目标同时定义字符串 `BL_APP_NAME`、`BL_APP_VERSION`。网络构建使用 GCC 14.3 / C++23。需要 SYSINIT、默认 FreeRTOS、POSIX、WL80211、lwIP、校验时间的 mbedTLS 3、HTTP URL parser 和最小剩余堆统计。应用自己提供可信根证书、设备策略与上层协议，不在兼容层中存放密钥或业务地址。

- **STA**：SDK 先启动无线系统。应用按 `esp_netif_init`、`esp_event_loop_create_default`、`esp_netif_create_default_wifi_sta`、`esp_wifi_init`、STA 模式、RAM 存储、配置、注册回调、`esp_wifi_start` 的顺序接入。收到 STA_START 后调用 connect；成功提交不代表已联网，等待 IP_EVENT_STA_GOT_IP。由应用决定重试。仅一个默认 STA，不提供 AP、扫描、持久化 Wi-Fi 或完整 IDF 事件循环。事件任务栈 4096 B，最多 16 个注册，重复通知合并，回调不应阻塞。
- **底层**：硬件 TRNG、STA MAC、Flash 容量、可用堆、芯片信息、Boot2 只读分区枚举和应用描述。只投影本机活动区，不支持用 ESP 固件升级或写分区。预置的 ELF 哈希字段为全零表示不可用。SDK 的最小剩余堆统计是全局量，查询单堆历史最小值返回 0。GPIO 和 eFuse 相关头只为类型声明和能力条件提供编译边界。
- **TLS**：IPv4 客户端；安全连接需要可信 CA、正确主机名和有效 UTC，校验失败不降级。从可信源取得 UTC 后，可在开启会话前调用 `bl_net_time_set_utc()`；它补偿保留的 RTC 计数并通过 mbedTLS 的时钟读回验证。`bl_net_time_sync()` 优先使用已验证时钟，否则采用有时限的未认证 SNTP 引导；仅支持 2024 至有符号 32 位 Unix 时间上限。非阻塞读可能返回 `ESP_TLS_ERR_SSL_WANT_READ`；调用者负责总期限与销毁前停止并发读写。
- **HTTP**：同步 GET/POST，支持流式读写、Content-Length、chunked 和正常 EOF；单请求，不提供重定向、连接池或 `perform`。通用客户端仅在显式传入 HTTP URL 时可用明文。上层需要自行决定允许的协议。

## 可选音频接口

在基础兼容层之后引入 `audio.cmake`。`esp_compat_attach_audio(app)` 接入音频组件兼容接口，`esp_compat_attach_i2s(app)` 接入通用 I2S0。启用 `MULTIMEDIA`、`OPUS` 和 `SPEEXDSP`。PSRAM 模式下，Opus 状态依赖 `src/system/system.c` 的 `heap_caps_malloc` 和 `heap_caps_free`；使用网络层时它已被引入，单独使用时需要显式加入，并开启最小堆统计。GPIO 路由、时钟选择和 Codec 管理由调用方提供参数或在板级实现。

- `esp_opus_enc_*` / `esp_opus_dec_*`：基于 SDK 的定点 libopus；有符号 16 位交错 PCM，编码入参和解码出参按字节计。每次提交一帧，解码一个完整包，拒绝短缓冲、非法帧长、自分隔包和未实现的丢包恢复模式。不要把 ESP 组件头理解为任意版本的二进制 ABI 兼容。
- `esp_ae_rate_cvt_*`：SDK SpeexDSP 状态滤波。连续流不能逐包重开；样本数和容量按每通道计算，交错一或两声道。输入率、输出率 8–48 kHz；等速直拷，变速使用独立对齐缓冲。Q2 时 24→16 kHz 初始延时约 1 ms。
- `driver/i2s_std.h`：只支持 BL616CL 主机、标称 16 kHz、16 位双槽、一位延迟、8×160 帧。每个立体声帧 4 字节。单总线半双工，调用方必须串行化，RX/TX 不可同时启用。RX 通过 10 位 LLI 计数器读取已完成块；TX 在 DMA 完成中断推进，不循环播放旧数据。`i2s_channel_write()` 仅表示入队，静音前须执行 `bl_i2s_wait_tx_done()`；直接 disable 表示取消。超时单位毫秒，超时也要看实际字节计数。DMA0 通道 0/1 需独占，应用需核实板级复用、时钟误差及物理槽位。
- 不依赖 ESP-SR，不含业务协议、录音时长或扬声器音量策略。第三方协议工厂与硬件验收工具不在本仓库。`esp_idf_version.h` 只选择 IDF 6 源码条件分支，并不表示所有 IDF 6 接口已经实现。

## 参考实现与许可

I2S0 时钟及传输配置参考 SDK LHAL 示例和前一轮 BL616CL 音频工程，原 MIT 许可见 `LICENSE.timer`。ES8388 具体配置不属于本兼容层。

## 定时器来源

`include/esp_timer.h` 和 `src/timer/` 基于本地旧移植仓库提交 `2945788` 中的 `ports/bouffalo/compat/esp_timer.h`、`ports/bouffalo/timer/esp_timer_bouffalo.c` 与 `timer_platform.*`。保留原仓库许可文本 `LICENSE.timer`。本次改用片内栈，增加中断注册失败处理与比较值过期复查。
