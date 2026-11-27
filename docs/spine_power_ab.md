# Spine 播放功耗 A/B

`EPASS_SPINE_FPS` 控制 Spine 的绘制定时器，取值为 1～60 的整数。
未设置或值非法时保留原来的 33000 微秒间隔，约 30.30 FPS。
该变量不改变动画时间、背景视频速度、屏幕扫描刷新率和其他 overlay 的定时器。
实际绘制速度不足时仍沿用最新帧调度，合并过期绘制任务。

变量在每次加载 Spine overlay 时读取。父进程的环境变化不会传入已运行的进程，
测量时应结束原应用、确认退出，再用目标环境重新启动；由现有启动服务管理的
应用要先暂停服务的自动重启，避免同时运行两个 DRM master。

```sh
EPASS_SPINE_FPS=12 /root/app_720 >/tmp/app-power.log 2>&1 &
EPASS_SPINE_FPS=20 /root/app_720 >/tmp/app-power.log 2>&1 &
EPASS_SPINE_FPS=30 /root/app_720 >/tmp/app-power.log 2>&1 &
```

以上三条是各档独立启动示例，不能连续执行。恢复默认时去掉该变量并重启。

每档保持相同素材、亮度和 CPU 策略，稳定后测电池端平均功率。同步记录日志中的
`spine: target_fps`、每 5 秒一次的 `spine: fps`、`spine detail`，以及视频每
400 次上屏输出的 `vstat`。比较功率时同时比较实际 FPS，避免把性能下降当作等效优化。

现有 IPC `SPINE_STATUS` 只返回动画状态、动画时间和交互计数，不提供实际 FPS。
仅降低 Spine FPS 不会降低背景视频解码频率；两条路径需要分别衡量。

## 分离视频链路

`EPASS_VIDEO_DISABLE=1` 是实验开关：跳过视频流、解码器、音频和视频 plane 的
启动，仍按素材的原有时间安排显示 Spine。背景变为黑色。未设置、空值或其他值
均保留正常视频播放。设备和 PC 后端保持相同语义。

```sh
EPASS_SPINE_FPS=12 EPASS_VIDEO_DISABLE=1 /root/app_720 >/tmp/app-power.log 2>&1 &
```

日志应有 `video disabled by EPASS_VIDEO_DISABLE=1`，同时继续出现 Spine FPS。
素材解析仍要求原视频文件存在；本开关不改变素材有效性规则。
此档与正常档的功率差包含视频硬解码、音频及视频层扫描开销，不能仅标成硬解码功耗。
它也不同于冻结最后一帧：冻结并保留 V4L2 STREAMON 时 Cedrus 仍持有 runtime PM，
VE 时钟不一定关闭。测量结束后去掉 `EPASS_VIDEO_DISABLE` 再重启，恢复完整播放。
