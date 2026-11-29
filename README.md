![app_banner](./docs/assets/drm_app_banner.png)

# 电子通行证播放器程序 Proj0cpy

基于 DRM 和 LVGL 的“方舟通行证”展示程序。视频常驻底层。菜单、触摸反馈和干员 overlay 共享一张 C8 前景缓冲。菜单接管前景时使用 UI 调色板，透明区域露出视频；交还前景后由 overlay 恢复绘制。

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

### D1s 菜单速度配置

720 档默认使用 128 行绘制缓冲（360 KiB）、8,192 槽颜色缓存和主菜单行缓存。屏幕仍共用一张 900 KiB 的 C8 前景。主菜单首次按 LVGL 正常绘制；同一菜单项和选中状态的扫描行收齐后，滚动直接拷贝 C8 像素。行缓存按需分配，上限 256 KiB；离开主菜单释放像素页。上层遮挡或转场时交回 LVGL。可用 `EPASS_MENU_ROW_CACHE=0` 做运行时对照。

两套内置主题使用与完整调色板匹配的精确候选表。C906 用 XTheadVector 扫描同色像素段，当主题没有对应的候选表时也可向量化比较最近色。设备共享的 LVGL 对可处理的纯色填充和透明、双色纹理混合启用 C906 快路径。720 档 UI 接管前景时，刷新、动画与输入定时器使用 17 ms，收起 UI 后恢复默认周期。

在 Buildroot 的 `local.mk` 设置 `EPASS_DRM_APP_DRAW_LINES` 和 `EPASS_DRM_APP_C8_CACHE_BITS` 可覆盖快档；独立 CMake 构建对应 `EPASS_UI_DRAW_LINES`、`EPASS_UI_C8_CACHE_BITS`。720 档每增加 32 行耗费 90 KiB。64 行档使用 180 KiB，128 行档使用 360 KiB。播放器与设备端的 `liblvgl.so.9` 应配套使用。

R0.5 在 1.008 GHz 下单进程回放，以实际 DRM dumb BO 接收 C8 像素。392×496 滚动帧在旧 16 行路径约用 28–30 ms 线程 CPU，其中量化和写入约 3.4–3.5 ms。快档第一次跑完 12 步导航时，滚动帧中位数约 3.3–3.5 ms，第二轮约 2.1 ms。测试覆盖 Sable 和孤星，两主题各 145 帧与旧版输出逐帧一致。使用真实时钟测量时，动画帧完成间隔的中位数由约 33 ms 降到 17.3 ms。这里测到 flush 完成，面板扫描在计时区间外。

### 离线回放菜单

应用页显示 5 项，干员页显示 4 项。两页在可见区上下各预留一个滚动槽，连续滑动时按每轮输入的最终选中项排版。用 `cmake --build build_pc --target check_catalog` 可在两档分辨率和两套主题下复测 64 项应用长列表的首尾、反向和快速连续输入。

Linux PC 构建可用 `cmake --build build_pc --target bench_menu` 生成无显示器回放。
`build_pc/bench_menu 0 16` 以 Sable 主题、16 行缓冲打开 720 菜单，再向下和向上各走六步。
主题参数设为 1 时回放孤星。每个动画采样点打印重绘像素、flush 次数、主机渲染及转换耗时和 C8 校验值。
`build_pc/bench_menu 0 1280 full` 可作整幅重绘参照。所有模式均使用固定的动画时间步长。

D1s 播放器在 UI 线程内执行 LVGL 软件绘制。离线基准默认走同一路径。
用 `build_pc/bench_menu 0 16 threaded` 可以在同一二进制上比较独立 swdraw 线程的耗时。
设备端的 `app_360`、`app_720` 使用 Buildroot 一起构建的 `liblvgl.so.9`。

2026-11-28 在 Ryzen 9 7940HS 上固定一个核，同一程序交替回放 12 轮。
12 步导航累计绘制耗时的中位数，Sable 从独立线程的 73.1 ms 降至同步的 30.5 ms，
孤星从 59.9 ms 降至 26.8 ms。计时覆盖导航事件、动画更新、LVGL 绘制和 C8 转换，
排除帧校验、显示扫描和人为等待。两种线程模式下两套主题逐帧 C8 校验值相同。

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
