# BL616CL LVGL 9 和 LCD 兼容接口

在 SDK 应用目标调用 `esp_compat_attach` 后，包含 [display.cmake](../../display.cmake) 并调用 `esp_compat_attach_display(app)`。须启用 LVGL 9、PSRAM 和 FreeRTOS 递归互斥量，由应用提供具体的面板初始化、方向、引脚及同步绘制回调。此模块没有业务、字体或 UI 布局依赖。

1. 初始化硬件并提供生命周期覆盖整个应用的 [esp_lcd_panel](../../include/display/bl_lcd_panel.h)。坐标右下边界为开区间。设置横向对齐粒度，draw 返回前必须确保 DMA 已停止读取该缓冲区。
2. 使用 `ESP_LVGL_PORT_INIT_CONFIG()` 和 `lvgl_port_init` 初始化时钟及锁。添加一个 RGB565 局部刷新显示，`lvgl_port_add_disp` 成功后启动调度任务。内部非缓存 RAM 默认最多 960 像素，可用 `BL_LVGL_TILE_PIXELS` 调整。PSRAM 为静态任务栈预留 16 KiB。
3. 在其他任务操作 LVGL 时使用 `lvgl_port_lock` 和 `lvgl_port_unlock`。零超时表示一直等待。递归锁覆盖刷新和 LVGL 事件处理。初始化期间可以从锁外的单一调用者执行 `bl_lvgl_port_refresh`，等待整帧刷新并检查驱动错误。
4. 本版限定单屏、固定生命周期、同步绘制。RGB/DSI 总线、单独的 ESP I/O 句柄、旋转、字节交换、双缓冲及全帧直出等模式未支持，注册会返回空指针。未实现的面板电源和释放操作返回错误。固定时钟配置下 PM 锁返回 `ESP_ERR_NOT_SUPPORTED`。兼容头只提供已使用的功能子集。
