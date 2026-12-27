![app_banner](./docs/assets/drm_app_banner.png)

# 电子通行证播放器程序 Proj0cpy

基于 DRM 和 LVGL 的“方舟通行证”展示程序。视频常驻底层。菜单、触摸反馈和干员 overlay 共享一张 C8 前景缓冲。菜单接管前景时使用 UI 调色板，透明区域露出视频；交还前景后由 overlay 恢复绘制。

Next 的干员播放目录由板端 `epass-operators` 发布到 `/run/epass-operators/catalog.json`。PRTS 从同一份索引读取 NAND/SD 的完整播放配置，在循环播放安全点响应父目录的原子替换。正在使用的循环视频仍为同一个文件时保持解码，文件被替换或移除时再打开新的片源。无有效素材时播放内置 fallback。

PC 预览将同一份索引放在 `pcdata/run/epass-operators/catalog.json`，视频和图片按 `storage`、`dirName` 映射到 `pcdata/assets/` 或 `pcdata/sd/assets/`。修改素材后通过管理包显式重扫，或把新索引先写入临时文件再改名为 `catalog.json`。Linux 可用 `ctest -R operator_index` 验证父目录监听与替换行为。

Next 板端收到 `epassctl app reload_list` 后先应答，应用清单由 `epass-packages try-refresh` 在后台刷新。扫描期间收到的多个请求合并为下一次扫描。扫描结束后主界面重新读取已发布的清单。安装程序需要核对安装结果时应查询安装作业状态。

```mermaid
graph TD
    APP["应用 / IPC"] --> PRTS["PRTS 播放调度"]
    PRTS --> MP["视频解码"]
    PRTS --> OVERLAY["干员信息 / Spine / 转场"]
    UI["LVGL 页面 / 触摸反馈"] --> CONVERT["分块 ARGB8888 绘制<br/>量化或复用已绘制的 C8 行"]
    CONVERT -->|"UI 持有前景"| FG["C8 前景"]
    OVERLAY -->|"overlay 持有前景"| FG
    MP --> VIDEO["NV12 视频底层"]
    FG --> DRM["DRM 显示合成"]
    VIDEO --> DRM
```

主页与七个功能页共用页面切换过渡。旧页整层滑出、淡到透明，显示提交完成后才在隐藏的 C8 缓冲上绘制下一页。首帧完成后新页滑入并淡回全亮，返回主页时方向相反。播放态与 UI 交接也使用前景层的位移和透明度。干员从实际所在位置退场，恢复像素和调色板后再从左侧入场。没有干员前景时，底层视频直接可见。

## 开始使用

### D1s 空素材开场

《外勤来讯》先点亮折线边框并锁定台站，在片内约 2.42 秒开始描绘等高线，5.05 秒接入待机。开场使用单参考帧、无 B 帧的 H.264；生成器对高速描线设置了 VBV 限制，最忙的连续 30 帧约为 4.31 Mbit/s。

换片图使用 32 色索引 PNG，共 30 种实际颜色。C8 播放器可直接使用它的颜色，首次加载也无需写出量化缓存。

冷启动使用内建黑色滑动转场，首次自切时才加载普瑞赛斯图片。再次切回同一份素材会复用已加载的转场图。播放器按实际打开 intro 的时刻安排换片，在图片准备完毕且旧前景退场后再开始新转场。全屏转场图驻留时，D1s 给解码和预存帧合计保留最多 16 MiB 的 NV12 缓冲。


### D1s 视频播放准入

R0.5 内置 64 MiB DDR2。播放器接受横屏和竖屏，编码长边上限为 1920，短边为 1088，容纳 1080 行图像的宏块对齐。芯片标称 H.264、H.265 都可到 1080p60。实际帧率还取决于素材、存储和 UI 负载。[全志 D1s 规格](https://docs.aw-ol.com/d1s/)

文件路径使用逐行、8-bit 4:2:0、每幅图像一个切片。H.264 支持 Baseline、Main、High，拒绝隔行、FMO 和多切片。HEVC 允许单切片 WPP，拒绝 Main10 的 10-bit 图像、scaling list 和多切片。MP4 最大压缩样本限 H.264 512 KiB、HEVC 1 MiB。首幅图像在打开 Cedrus 前检查，后续样本逐个检查；驱动报告的解码错误也会结束这次播放。

解码和显示共用 IOMMU 与普通物理页。播放器根据当前 `MemAvailable` 为系统和 UI 预留 4 MiB，再计算参考图像、重排、运动矢量表、驱动工作区、压缩队列及翻转缓冲。空间不足时先减平滑队列，再把基础池减至此码流的下限。全屏转场或 Spine 启用的 16 MiB 上限只计 NV12 画面池。

宿主机准入回归用 x264、x265 生成 MP4，运行生产代码，仅替换 V4L2 硬件调用。以下取解封装后 32 MiB 可用、16 MiB NV12 上限、直出、关闭平滑时的结果，单位为估算的总 DMA 空间。

- 720×1280，H.264 `ref=4:bframes=2` 为 12.95 MiB，HEVC `ref=3:bframes=2:wpp=1` 为 12.12 MiB，两者通过。
- 1920×1080，H.264 和 HEVC 均设 `ref=1:bframes=0`，分别为 17.43 和 16.38 MiB，两者通过。其中参考图像池之外还包含压缩队列、工作区和运动矢量表。
- 同为 1920×1080，H.264 `ref=8:bframes=2` 的最低配置约 36.86 MiB，HEVC `ref=6:bframes=4` 约 28.66 MiB。两者均在打开硬件前被以上预算拒绝。x265 的 `ref` 与 SPS 中声明的 DPB 深度可能不同，播放器读取 SPS 决定用量。

在同级有 srgnvdec 源码的工作区运行 `python3 tests/test_d1s_video_admission.py` 可以复测。分片回归通过 srgnvdec 的 `SRGNVDEC_BUILD_TESTS=ON` 启用，双编码都要测时同时设置 `SRGNVDEC_WITH_H265=ON`。

干员的入场或循环视频遭拒播，或播放途中发生解码错误时，PRTS 将该干员移出当前列表，按列表顺序尝试下一项。列表耗尽时播放内置默认素材。告警显示干员名和失败类型，素材文件保留，重新扫描或重启后可重试。片源读取中断仍挂起播放并等待素材重扫。

### D1s 菜单速度配置

720 档默认使用 128 行绘制缓冲（360 KiB）、8,192 槽颜色缓存和主菜单行缓存。屏幕仍共用一张 900 KiB 的 C8 前景。主菜单首次按 LVGL 正常绘制；同一菜单项和选中状态的扫描行收齐后，滚动直接拷贝 C8 像素。行缓存按需分配，上限 256 KiB；离开主菜单释放像素页。上层遮挡或转场时交回 LVGL。可用 `EPASS_MENU_ROW_CACHE=0` 做运行时对照。

两套内置主题使用与完整调色板匹配的精确候选表。C906 用 XTheadVector 扫描同色像素段，当主题没有对应的候选表时也可向量化比较最近色。设备共享的 LVGL 对可处理的纯色填充和透明、双色纹理混合启用 C906 快路径。720 档 UI 接管前景时，刷新、动画与输入定时器使用 17 ms，收起 UI 后恢复默认周期。

在 Buildroot 的 `local.mk` 设置 `EPASS_DRM_APP_DRAW_LINES` 和 `EPASS_DRM_APP_C8_CACHE_BITS` 可覆盖快档；独立 CMake 构建对应 `EPASS_UI_DRAW_LINES`、`EPASS_UI_C8_CACHE_BITS`。720 档每增加 32 行耗费 90 KiB。64 行档使用 180 KiB，128 行档使用 360 KiB。播放器与设备端的 `liblvgl.so.9` 应配套使用。

### 离线回放菜单

应用页显示 5 项，干员页显示 4 项。两页在可见区上下各预留一个滚动槽，连续滑动时按每轮输入的最终选中项排版。用 `cmake --build build_pc --target check_catalog` 可在两档分辨率和两套主题下复测 64 项应用长列表的首尾、反向和快速连续输入。

Linux PC 构建可用 `cmake --build build_pc --target bench_menu` 生成无显示器回放。
`build_pc/bench_menu 0 16` 以 Sable 主题、16 行缓冲打开 720 菜单，再向下和向上各走六步。
主题参数设为 1 时回放孤星。每个动画采样点打印重绘像素、flush 次数、主机渲染及转换耗时和 C8 校验值。
`build_pc/bench_menu 0 1280 full` 可作整幅重绘参照。所有模式均使用固定的动画时间步长。

D1s 播放器在 UI 线程内执行 LVGL 软件绘制。离线基准默认走同一路径。
用 `build_pc/bench_menu 0 16 threaded` 可以在同一二进制上比较独立 swdraw 线程的耗时。
D1s 设备端只构建 `app_720`，与 `res/` 一起作为 `epass-drm-app` 发行。F1C 保留两档分辨率。设备程序使用 Buildroot 一起构建的 `liblvgl.so.9`。

要单测 ARGB→C8，可在 PC 记录两套主题的真实 LVGL 分块，再将同一回放交给 PC 或 D1s 的 `bench_c8`。

```sh
cmake --build build_pc --target capture_menu_c8 bench_c8
C8_TRACE=/tmp/sable.c8 build_pc/capture_menu_c8 0 16
C8_TRACE=/tmp/lone.c8 build_pc/capture_menu_c8 1 16
build_pc/bench_c8 /tmp/sable.c8 /tmp/lone.c8 --rounds 11 --exact
```

设备端可在已配置的播放器交叉构建目录显式构建 `bench_menu` 和 `bench_c8` 两个目标。
`bench_c8` 默认写普通内存，加 `--drm /dev/dri/card0` 时写入独立的 8 bpp dumb BO。
它记录清空颜色缓存后的首次全屏、同一全屏重复绘制、选框和列表滚动的线程 CPU 与墙钟时间。
每次只解压一个 LVGL 分块，解压、像素验证和调色板初始化均在计时区间外。
`--exact` 要求输出索引与录制时逐字节一致。`--nearest` 会在首次验证时额外对照穷举加权最近色。

### 电源键和触摸输入

电源键（Linux `KEY_0`，SDL `End`）在播放态单击打开菜单，在其他页面单击返回播放态；双击打开扩列图，按住 1.5 秒打开关机确认。
双击窗口为第一次松开后350 ms；单击等待窗口结束再执行，避免双击时先切换页面。第二次按住达到1.5秒仍打开关机确认。
关机框只接受真实 CH32 触摸下滑或物理按键3（SDL `Enter`）确认，以及新一次电源键按下取消；其他输入全部忽略。
进入前已经按住的键或触摸必须先释放。关机入口统一显示对应设备的操作提示。

播放态轻触会请求当前 Spine 干员交互，滑动与长按保持在播放态，前景始终由干员 overlay 持有。
菜单或弹窗可见时，屏幕右缘才显示触点和长按进度；收起 UI 时一起清除。
菜单中上下滑动逐项导航，轻触确认，长按返回或取消编辑。物理按键 1/2 导航、3 确认、4 返回。
干员列表有至少两名干员时，右侧进度条填满（600 ms）后松手返回主菜单。继续按住，同一条进度条会从底部换色，再次填满（共 1.2 秒）时进入当前干员的排序模式。
松手后上下滑动可移动该干员，轻触或普通长按保存顺序并留在列表。排序中直接离开列表也会保存已移动的顺序。
普通确认和 USB 用途选择都在右侧触摸条旁纵向排列。确认框默认选中“取消”，USB 只显示当前可用的功能。
上下滑动在首尾停住，轻触提交当前选择，长按向发起方返回拒绝。

触摸驱动须提供 `BTN_TOUCH`、`ABS_X` 和 `ABS_MISC`，后者 bit0=位置有效、bit1=多点、bit2=取消。
正常松手可以没有有效位置标志；异常释放、多点、丢帧、断连和动画期间输入会丢弃整次手势。
按设备名 `CH32 touch slider` 与能力识别，每秒重新发现设备，不依赖 event 编号；旧驱动缺少状态扩展时禁用触摸，不影响按钮。
默认 X 增大对应下滑/下一项，反向安装可设置 `EPASS_TOUCH_INVERT=1`。

导航每 160/1023 距离一步；轻触 30～350 ms、偏移小于32；长按600 ms。
关机下滑须净位移至少256、反向累计不超过32，正常松手后才确认。

手势回放测试（不需要实板）：

```sh
tests/run_spine_input_tests.sh build_pc
```

实板仍须核验 PG10 上拉/电平、实际滑动方向和关机流程。构建与回放通过不代表已完成实板验证。

播放程序与电子通行证固件一起分发，可在[https://github.com/rhodesepass/buildroot/releases](https://github.com/rhodesepass/buildroot/releases)下载最新固件。

### USB 模式插件

ePass Next 的管理 APP、FIDO 密钥、文件 / MTP 和仅充电由 USB 服务提供。要增加其他模式，先配套更新主界面和支持[插件协议](docs/ipc_reference.md#uix-子模块外部交互会话usb_aio_handler-用)的 `usb_aio_handler`，再安装相应的 `.eppk` 应用包。连接电脑后，在插线选单或「设置 → 连接与设备 → USB 模式」中选择插件。超过六项可继续上下滑动。插件只在本次连接生效，不改变下次插线的首选模式。旧服务仅显示内置项。

- **蓝牙适配器**需要配套的 BMC 固件和提供 `/dev/epass-bmc-hci` 的 D1s 内核驱动。连接 Linux 电脑前请关闭飞行模式，断开手机蓝牙连接，等待蓝牙空闲。若出现「蓝牙接管失败」，请核对这些条件再重试。
- 接管期间，状态栏的蓝牙图标旁显示 USB，手机蓝牙管理和擦身通信暂停。选择其他 USB 模式或拔下数据线后恢复。长按返回只关闭选单。启动其他前台应用会使主界面退出并结束后台插件。
- **USB 副屏**在前台运行。退出副屏后返回主界面。
- 插件可以隐藏普通应用列表入口。要卸载，先退出该模式，在「设置 → 系统维护 → 系统与应用更新」选中系统盘或 SD 卡上安装的应用，再轻触两次确认移除。应用目录重载时，已打开的 USB 选单也会更新。

在版本 2 的 `appconfig.json` 顶层添加 `usb_mode` 对象。以下字段用于一个前台应用，仍需保留普通应用的 `version`、`uuid` 等字段。

```json
{
  "type": "fg",
  "executable": {"file": "usb_display"},
  "usb_mode": {
    "id": "display",
    "name": "USB 副屏",
    "description": "显示电脑画面，支持触摸条操控鼠标和输入字符。",
    "exclusive": true,
    "requires_host": true,
    "remember": false,
    "hide_from_apps": true
  }
}
```

每个应用声明一种模式。`id` 必须匹配 `[a-z][a-z0-9_-]{0,30}`，保留 `greeter`、`epass`、`mtp`、`fido`、`charge` 和 `none`。若多个已选用的应用注册同一 ID，冲突项全部隐藏。`name` 为单行文本，`description` 为选中时的说明，两者均非空，UTF-8 长度上限分别为 39 和 383 字节。请用简短说明，避免超出屏幕。

`exclusive`、`requires_host` 和 `remember` 必须取示例中的布尔值。`hide_from_apps` 和 `requires_bmc_hci` 可省略，默认均为 `false`。前者同时禁用普通应用入口、文件关联和开机自启动。后者要求本机 HCI 设备可读写，并在飞行模式开启时阻止启动。

主界面使用包内可执行文件的相对路径，工作目录为应用目录，固定传入一个参数 `--usb`。`type` 为 `fg` 时沿用前台启动流程，为 `bg` 时由主界面管理后台进程组。应用自行取得 USB 控制权并处理退出。安装、卸载或换卡后，由应用目录重扫更新注册信息。

Linux PC 构建可运行 `ctest --test-dir build_pc -R 'usb_control|usb_plugins|usbselect' --output-on-failure`。也可将一个或多个已解包的插件目录传给 `build_pc/test_usbselect`，检查两套主题中的菜单及选择结果。该测试模拟 HCI 可用和 USB 控制回复，检查到启动边界为止，不运行包内程序。电脑端识别和实际断连恢复仍需实机验证。

## 编译方法

### 直接编译

需要提前准备的其他源码：

* 本项目的buildroot https://github.com/rhodesepass/buildroot

构建:

1. 拉取上文提到的buildroot,按repo中readme编译一次 编译工具链及依赖库
2. 运行source ./output/host/environment-setup 将生成的工具链和依赖设置为默认工具链和依赖
3. 在本repo目录下:
```bash
mkdir build
cd build
cmake .. # 以release模式编译，或
cmake -DCMAKE_BUILD_TYPE=Debug .. # 以debug模式编译
make
```

若正常则终端显示此日志且build目录中出现epass_drm_app二进制文件

```
[100%] Built target epass_drm_app
```

### 跟随buildroot一起生成

直接拉取上文提到的buildroot,按repo中readme编译一次，生成的镜像里就有了。编译目录在output/build/epass_drm_app-xxxxx/下

## 开发指引

* [程序结构](docs/application_structure.md)
* [overlay层开发指南](docs/overlay_dev_note.md)

## 直接嵌入的开源代码

* [log](https://github.com/rxi/log.c) A minimal but powerful logging facility for C.
* [stb](https://github.com/nothings/stb) single-file public domain libraries for C/C++
* [code128](https://github.com/fhunleth/code128) barcode generator
* [lvgl](https://github.com/lvgl/lvgl) Embedded graphics library to create beautiful UIs for any MCU, MPU and display type.
* [cJSON](https://github.com/DaveGamble/cJSON) Ultralightweight JSON parser in ANSI C
