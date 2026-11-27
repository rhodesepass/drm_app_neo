# Spine C8 overlay

支持 Spine 3.8 单图集骨骼素材。D1s 和 PC 默认开启，F1C 默认关闭；可用
`-DEPASS_ENABLE_SPINE=OFF` 关闭。开启时要求 `OVERLAY_USE_C8=1`。
核心为 spine-c 3.8 + CPU 纹理三角形光栅化 + C8 混合查表，不使用 GPU 或 G2D。

## 当前实现

- 电脑端预处理为一个 `.spc8` 包，板端不加载 PNG、不运行量化器。
- 调色板固定为透明项 0、角色颜色 1～254；255 保留。最近邻采样，不抖动。
- 保留一张可缓存 C8 工作缓冲，混合在这里完成，再按 pitch 写入 DRM C8 脏区。
- region、mesh、加权顶点、deform、draw order、附件切换、slot/attachment tint/alpha
  和 runtime clipping 已接入。首版只接受 normal blending，不支持双色 tint、多图集和运行时换 skin。
- 骨骼姿态按单调时钟推进；来不及绘制就跳帧，不积累过期绘制任务。
- Spine 独占当前 overlay 的调色板；切换到 image/custom/arknights 时由下一 owner 恢复。
- 资源在 overlay worker 内加载、绘制及释放。非循环动画停在最后一帧，切换或退出时释放。
- 每 5 秒输出实际 FPS、pose/draw/copy 的均值和 P95、跳帧、三角形与采样量。
- 光栅器使用增量边步进、共享边方程校正、恒等颜色映射及合法跨度快速路径；worker 至多保留一次最新更新。
- `spine detail` 额外拆分清屏、顶点/裁剪、光栅耗时。默认使用标量核；`EPASS_SPINE_RVV=ON`
  可编译仅针对 C906 的 XTheadVector 行核，运行时同时检查内核 hwprobe 与线程向量许可，失败自动用标量。
  `EPASS_SPINE_SCALAR=1` 可用于强制标量对照。PC/F1C 不使用该向量目标。

PK01 包只保留一种选定动画；PK02 包保留清单指定的动画，共用骨骼、纹理、调色板和画布。
加载时会解析源骨骼中的全部动画，随后释放未保留动画的时间轴，因此加载峰值可能高于常驻值。

## 构建和准备素材

以下命令从本仓库根目录执行。电脑端需要 CMake、C 编译器、zlib、Python 的 numpy/Pillow/scipy。

```bash
cmake -S tools/spine -B build/spine-host -DCMAKE_BUILD_TYPE=Release
cmake --build build/spine-host -j8
python3 tools/spine/prepare.py \
  ../spine-test/dyn_illust_char_1041_angel2.skel \
  ../spine-test/dyn_illust_char_1041_angel2.atlas \
  build/spine-assets/angel2-idle.spc8 \
  --probe build/spine-host/spine_probe --animation Idle
```

不指定动画时优先匹配 idle（不区分大小写），否则使用最长动画。工具按 60 Hz 采样全部动画，
在旁边输出 `.json`，记录统计、选定动画包围盒和源文件 SHA-256。
包中的固定变换由完整循环包围盒决定，不随帧缩放。

runtime 固定使用 3.8 分支提交 `8b4844bd4b193ba9e54487ed397a777993cbad56`。
已有源码时可传 `-DFETCHCONTENT_SOURCE_DIR_SPINE38=/absolute/path/to/spine-runtimes`，
避免重新下载整个上游仓库。上游许可证随应用复制到 `res/licenses/spine-runtime.txt`，
使用及分发遵循 [Spine Runtimes 许可](https://github.com/EsotericSoftware/spine-runtimes/blob/3.8/LICENSE)。

D1s 使用当前 Buildroot 工具链：

```bash
cmake -S . -B build/spine-d1s -DCMAKE_BUILD_TYPE=Release -DEPASS_PLATFORM=d1s \
  -DCMAKE_TOOLCHAIN_FILE=/home/shirogane/epass/eprv/buildroot-2026.05.1/output/host/share/buildroot/toolchainfile.cmake
cmake --build build/spine-d1s -j8
```

生成 `app_360` 和 `app_720`。这只是应用构建，不更新 Buildroot 的远程源版本，不刷写板子。
测量工具也可以用相同工具链构建 `tools/spine`。

当前 Buildroot 将 `-O2` 放在 `CMAKE_C_FLAGS` 而非 `CMAKE_C_FLAGS_RELEASE`。
开启 `MP_TIMING_DEBUG` 时不要用单独的 `-DCMAKE_C_FLAGS=-DMP_TIMING_DEBUG` 覆盖它，
否则虽名为 Release，实际会丢失优化。应保留工具链原参数并追加宏，且核对
`CMakeFiles/epass_spine.dir/flags.make` 与 runtime 的 flags 文件。

## 素材配置

完整示例见 `testdata/spine_angel2/epconfig.json`。在现有素材包放入 `.spc8`，背景视频仍由原有 `loop` 字段指定：

```json
"overlay": {
  "type": "spine",
  "options": {
    "asset": "angel2-idle.spc8",
    "animation": "Idle",
    "appear_time": 100000,
    "duration": 500000,
    "loop": true,
    "speed": 1,
    "scale": 1.8,
    "x": 0,
    "y": 0
  }
}
```

`asset` 是相对当前素材目录的路径。可省略 `animation`，填写时必须与预处理包一致。
`appear_time`、`duration` 单位为微秒；默认分别为 1 和 1000000。
`loop` 默认 true，`speed`、`scale` 默认 1，有效范围 `(0,10]`。
`x/y` 为相对居中位置的 360 基准位移，默认 0，有效范围 ±8192；720 屏乘二。
`scale=1` 完整容纳整个动画，1.8 为本次近全屏实验值，会裁切横向构图；不降低实际绘制分辨率。
错误或缺失包只会跳过 Spine 并记录错误，背景视频继续播放。

`.spc8` 是预处理工具生成的自包含格式，并非 Spine 官方格式：144 字节头包含
magic `SPC8PK01`、骨骼/atlas/动画名长度、纹理宽高、四个包围盒 float、三个源 SHA-256 和 CRC32。
后面依次为 1024 字节 ARGB 调色板、64 KiB 混合表、64 KiB 调色查表、C8 纹理、骨骼、atlas 文本和动画名。
整数及 float 按 little-endian 编码；CRC32 覆盖前 140 字节及全部载荷。
板端验证长度和完整性，不需要携带源 PNG。修改原始资源后须重新执行 prepare；不会在设备上自动重建。
只加载由本工具从已确认素材生成的包；CRC 是损坏检测，不是安全签名或不可信骨骼解析沙箱。

### 多动画与触控

使用 `--behavior arknights` 生成 PK02 包，自动保留存在且时长大于零的 Idle、Interact、Special、Start。
PK02 复用 PK01 的头布局，magic 改为 `SPC8PK02`，末尾名称段用换行分隔保留动作，第一个为默认动作；
最多 8 项、每项 1～127 UTF-8 字节，不带末尾换行。旧 PK01 仍可加载。

```bash
python3 tools/spine/prepare.py \
  ../spine-test/dyn_illust_char_1041_angel2.skel \
  ../spine-test/dyn_illust_char_1041_angel2.atlas \
  build/spine-multi/angel2-behavior.spc8 \
  --probe build/spine-host/spine_probe --behavior arknights --bounds-animation Idle
```

默认视口为保留动作的联合包围盒。`--bounds-animation Idle` 固定使用 Idle 的包围盒，
适合保留已有画面构图；所有动作使用同一变换，超出 Idle 构图的部分可能被屏幕裁切。
本次新约能天使包采用该选项，图集、调色板、视口与原 Idle 包逐字节一致。

交互模式需在 `overlay.options` 显式启用；未设置 behavior 时仍执行原来的单动作 loop/定格规则：

```json
{
  "asset": "angel2-behavior.spc8",
  "behavior": "arknights",
  "animation": "Idle",
  "start_animation": "Start",
  "interact_animation": "Interact",
  "special_animation": "Special",
  "special_cooldown": 30,
  "special_probability": 0.25,
  "appear_time": 100000,
  "duration": 500000,
  "speed": 1,
  "scale": 1.8
}
```

- `animation` 为必需的待机动作，缺省 `Idle`，必须在包中保留且时长大于零。
- 其他三个名称缺省分别为 `Start`、`Interact`、`Special`；空字符串禁用，包中缺失则跳过对应行为。
- 进入时播一次 Start（存在时），结束回 Idle；在 Start 期间最多保留一次点按，入场结束后再播 Interact。
- Idle 始终循环。回到 Idle 后冷却 `special_cooldown` 墙钟秒，在之后每个 Idle 周期结束时以
  `special_probability` 的概率播一次 Special，结束回 Idle。默认 30 秒、25%；范围分别 0～3600 和 0～1。
- 点按立即从 Idle 或 Special 切至 Interact；Interact 期间的重复点按忽略，不排队、不重启。
- 切换使用约 200 ms 的姿态混合；只混合骨骼姿态，仍只光栅化一个当前骨架，不新增 RGBA 中间画布。
- 触控仅在播放页将短按交给 Spine；菜单确认、滑动、长按、电源和关机手势维持原路径。
- 输入和 IPC 只提交请求；骨骼切换、绘制、释放均在 overlay worker 执行。状态查询读取受锁保护的快照。
- `loop` 在 behavior 模式中不参与调度。没有 behavior 却填写专属调度参数会明确报配置错误。

`Start`/`Idle`/`Special`/`Interact` 调度为本应用约定，不宣称复刻游戏中的概率和中断策略。
JSON 骨骼、多页图集、PMA 输入转换、特殊混合和双色染色仍属于后续全素材兼容范围。

调试命令（需要配套新版 epassctl）：

```bash
epassctl json spine status
epassctl spine interact
build/spine-host/spine_probe list build/spine-multi/angel2-behavior.spc8
build/spine-host/spine_probe switch-cycle build/spine-multi/angel2-behavior.spc8 10 1.8
python3 tests/test_spine_multi.py build/spine-host/spine_probe \
  build/spine-assets/angel2-idle.spc8 build/spine-multi/angel2-behavior.spc8
```

`spine status` 返回 active、interactive、pending、animation、time、duration、transitions 和 interactions。
`spine interact` 成功只表示请求已递交；动作正在 Interact 时仍按上述去重规则处理。
Spine 切出或没有交互入口时请求失败。IPC 请求测试不替代人手点按验证。
CLI 源码位于独立仓库 `../f1c_epass/epassctl`（相对于 eprv），此次新增请求编号为 21/22，旧请求编号不变。
与该仓库修改前 HEAD `3fb8a167298b4d050e5446eba0997ef2e5467006` 对比，旧请求 0～20 的
请求/响应长度逐项一致，结构体大小及负载偏移保持不变。

### 多动画验证记录

2026-09-24 完成以下本机验证：

- D1s app_360/app_720、PC 两档应用及配套 epassctl 交叉/本机构建成功。
- 状态机测试覆盖 Start 期间暂存一次点按、重复点按不重启、Special 冷却与周期边界、缺少动作、
  跳帧跨多个周期和 speed。Idle 传给 runtime 的时间保持单调，避免取模后重新激活已过期混合。
- `tests/run_spine_input_tests.sh build/spine-pc` 验证真实配置解析与手势识别/路由，仍不代表人手触控验证。
- PK01 与 PK02 均通过原有双分辨率、循环首尾、损坏包及 50 次载入/释放；新增 CRC 正确但动作清单非法的拒绝测试。
- 单实例多动作往返后回到 Idle 的画面逐字节一致，纹理/画布地址和可见缓冲大小稳定。runtime 时间轴不计入 buffer_bytes。
- ASan/UBSan 的光栅、视频预算、状态机和多动画测试通过，未关闭 LeakSanitizer。
- 完整 PC 应用通过自动 Special、点击打断、连续 12 次点击不重播、返回 Idle、切到 custom、
  PK01、缺失可选动作、重新加载计数清零及正常退出。原 PC 调色板/缺失包/单次播放回归也通过。

完整 PC 行为回归入口为 `tools/spine/verify_interaction_pc.py`，记录位于
`build/spine-interaction-pc-2/events.json` 与 `app.log`；旧功能回归在 `build/spine-interaction-pc-legacy/`。

本轮生成的 `angel2-behavior.spc8` SHA-256 为
`c99293d57d7aa93b8b77995fcfe3305d9f028046a4414c296974ed33e0104bff`，大小 5,469,137 字节，
仅比原单动画包增加 17 字节。独立素材 ZIP 为 `../spine-test/output/新约能天使_Spine_触控交互_HEVC720.zip`，
原 intro 字节不变；背景仍为此前测试的 HEVC720/ref8 素材，默认冷却 30 秒、概率 0.25。

新版本实板验证尚未完成：部署前设备 USB 通道消失，板端 UDC 显示 `not attached`；
尝试蓝牙串口恢复传输时随后也无法发现设备。没有成功上传新应用或素材，因此既有单动作板测数据
不能作为多动作版本的性能和内存结论。待连接恢复后部署并重新采样 H.265、动作切换、RSS/Swap/CMA/OOM。

## 验证与测量

```bash
python3 tests/test_spine.py build/spine-host/spine_probe build/spine-assets/angel2-idle.spc8
build/spine-host/spine_probe bench build/spine-assets/angel2-idle.spc8 720 1280 1800 1.8
python3 tools/spine/reference.py \
  ../spine-test/dyn_illust_char_1041_angel2.skel \
  ../spine-test/dyn_illust_char_1041_angel2.atlas \
  build/spine-assets/angel2-idle.spc8 --probe build/spine-host/spine_probe \
  --time 2 --scale 1.8 --output build/spine-assets/reference.png
```

`bench` 离线尽快绘制，时间轴每帧前进 1/30 秒；它的帧数不代表实际运行墙钟时长。
`buffer_bytes` 不含 runtime 内部分配、显示缓冲或视频缓冲；`rss_kib/hwm_kib` 是整个测试进程的 Linux 指标。
reference 使用同一骨骼 runtime，但独立的 Python 重心坐标光栅化及 RGBA 原纹理混合，
用于区分 C8 量化误差和网格/UV 错误；两者均为最近邻，不代表游戏原版的双线性最终效果。

完整 PC 应用测试：构建 `-DTARGET_PC=ON`，准备符合项目视频尺寸约束的测试视频，执行：

```bash
python3 tools/spine/verify_pc.py build/spine-pc/app_pc_720 \
  build/spine-assets/angel2-idle.spc8 /absolute/path/to/loop.mp4 build/spine-integration-new
```

输出目录必须全新。脚本在该目录创建独立 pcdata，通过现有 IPC 顺序切换
Spine、custom、缺失包和非循环 Spine，再回 Spine，保存日志及退出截图。
不要与其他使用 `/tmp/epass_drm_app.sock` 的应用同时运行。

ASan/UBSan 可用于独立测试工具；仅第三方 runtime 屏蔽 `shift` 检查，因为 3.8
读取器用有符号移位拼接浮点位模式；自有绘制代码保持完整检查。

板端辅助工具：`board_monitor.sh PID OUTPUT.csv SECONDS` 每秒采集 `/proc` 指标；
`analyze_board.py OUTPUT.csv --skip 15` 排除加载阶段后计算进程 CPU 和内存区间。
有 libdrm 时，工具构建还生成 `drm_snapshot CARD OUTPUT_PREFIX`，读取各 plane 的 framebuffer
并保存 raw 与 JSON 元数据。另行保存 mixer 的 palette 后，`decode_snapshot.py PREFIX`
在电脑端重建画面。此图来自实际板端缓冲，但各 plane 非同步读取，不等于面板光学拍摄或撕裂测试。

`ctest --test-dir build/spine-host --output-on-failure` 包含独立 top-left 光栅测试和视频内存预算测试。
测试目标显式保留断言，Release 下也执行边界检查。

本次素材：849 bones、410 slots、3 IK；Idle 为 9 秒、4657 timelines，最多 223 个绘制部件、2992 个三角形。
1964² 索引纹理约 3.68 MiB。720 工作缓冲 0.879 MiB，现有显示缓冲另占 0.879 MiB，
两个查表合计 0.125 MiB，slot 映射约 0.102 MiB。核心已分配缓冲统计约 4.79 MiB，runtime 另计。

本地 PC 已完成 2 秒、4.5 秒的独立 RGBA 对照，前景 RGB 平均绝对误差约 4.55/255、P95 为 11/255。
完整应用与 736×1280 H.264 测试视频并行时约 30 fps，且通过 Spine/custom 调色板切换、缺失包、
非循环结束及正常退出检查。两档分辨率、循环边界、损坏包和 50 次加载/绘制/释放通过 ASan/UBSan。
PC Release 独立工具连续计算 1800 帧（时间轴 60 秒），pose 平均约 0.22 ms、draw 约 4.92 ms，
进程 RSS 约 14.1 MiB；这些只是该主机当次结果。D1s 360/720 可执行已交叉编译。
PC 的 FPS、耗时、RSS 都不能替代板端结论。

### 2026-09-24 D1s 实测

测试板为 ePass Next n0.2，C906 1.008 GHz，Linux 7.1.6，MemTotal 56808 KiB、
CMA 36 MiB、zram swap 24 MiB。使用上述 Crystal Dream 2 素材包：背景视频编码为
384×640、30 fps、AAC-LC，显示与 Spine 绘制均为 720×1280，Spine scale=1.8。
部署时补入旧 rootfs 缺失的 libfaad.so.2；未重新刷写内核或文件系统。

- 独立 720 光栅器：600 帧，pose 平均 7.11 ms、draw 58.23 ms，约 65.34 ms/帧。
  不含视频、DRM 显示拷贝及调度，可连续计算约 15.3 fps；RSS 8092 KiB，加载 HWM 12904 KiB。
- 仅播放相同视频：采样 63 秒，应用 CPU 17.85%，RSS 3328 KiB，稳态无换页；视频约 30 fps。
- 视频与 Spine 并行：采样 644 秒，排除前 30 秒后的稳态为 614 秒。
  Spine 五秒窗口平均 9.09 fps、中位数 9.18、范围 6.48～9.46；pose/draw/copy
  窗口均值分别约 10.56/84.76/3.94 ms。单靠 C8 不能达到原生近全屏 30 fps。
- 并行时应用 CPU 86.78%，整机忙碌 93.42%；RSS 稳定在 12732～12740 KiB，
  进程 HWM 17436 KiB，系统可用内存约 20.1～20.3 MiB，CmaFree 约 5.5～5.9 MiB。
  进程保留约 492 KiB 已换出页，稳态全系统仅 3 页换入、0 页新增换出，没有交换抖动。
- 视频稳态 47 个统计窗口共 18803 个队列帧、3 次跳过；平均提交间隔约 33.42 ms。
  音频 PCM 处于 RUNNING。用户确认画面正常，但动作明显卡顿。
- 十分钟后温度约 60.9°C，频率仍为 1.008 GHz；无新内核错误、崩溃或持续 RSS 增长。
  切出 Spine 后 RSS 回落到约 3300 KiB，切到原 720 素材再切回也成功。
- 板端独立 50 次加载/绘制/释放全部完成，HWM 固定在 12968 KiB，最后释放后 RSS 688 KiB。
- 另测 360×640 离屏绘制：pose 6.66 ms、draw 24.74 ms，合计约 31.41 ms/帧。
  这还没有包含视频、软件放大和显示拷贝，只能作为后续方案依据；当前应用仍是原生 720 绘制。

有效原始数据位于本地 `build/spine-board-20260924/`：`video-o2.csv`、`combined-o2.csv`、
`combined-o2-app.log`、`spine-only.log`、`spine-360.log`、`cycle.log`、`switch.log` 和 `metadata.json`。
`spine-final.png` 是实际板端 framebuffer 重建图。最初覆盖 CFLAGS 丢失 O2 的诊断数据已标为 discarded，
不用于以上结论。板端应用与主机 SHA-256 已核对，正常启动管理已恢复，测试素材保留。

### 2026-09-24 原生720优化与HEVC压力复测

保持原图集、调色板、720×1280绘制和scale=1.8。独立D1对照的draw阶段由56.69降至43.39ms；
H.264 384×640背景并行时约12.9fps，先前版本约9.1fps，仍未达到30fps。
旧/新八个时间点画面对照每帧仅3～7个边缘像素不同；独立RGBA参考误差未扩大。
1,222次三角形、156,314项检查在主机ASan/UBSan及D1实机通过，另通过完整PC切换、50次加载释放测试。

RVV行核在板上通过5万次逐字节对照，但实际动画draw约43.53ms；不透明块快速路径约42.76ms，
收益较小，因此正式构建默认关闭。独立16×16纹理分块实验反而由43.24变为46.13ms，未合入生产格式。
当前素材包仍是SPC8PK01，实验格式SPC8T016只存在于build目录。

**旧分配策略确实会OOM。** 普通720×1280 HEVC Main8、ref4/B8与Spine并行时，17个capture加两个
1MiB压缩输入缓冲，在加载Spine后发生剧烈换页，内核明确杀死app_720。
原始证据是`build/spine-opt-20260924/hevc720-oom-kernel.txt`；这与另外发生的疑似供电/重插中断分开记录。

修复策略：PRTS根据目标素材是否为Spine，给D1s视频设置16MiB NV12捕获池预算。
减少的是额外平滑储备；HEVC不得低于SPS推导的capture_floor，H.264保留原先选定的base。
参考集本身超过预算时在申请前明确失败，不少分参考槽。普通非Spine素材不施加该捕获池限制。
HEVC压缩输入缓冲按已知最大AU加64KiB余量、64KiB对齐、至少128KiB，原1MiB上限及stream检查保留。
本批码流最大AU约19KiB，所以实际请求每槽128KiB。

修后板测：

- 720/ref4：11 capture、smooth2，完成约101秒；稳态可用内存约11.5MiB，没有新增OOM。
- 720/ref8：SPS DPB9、实际RPS参考8，11 capture、smooth0，完成多次30秒回绕，没有新增OOM。
- 720/ref8并保留原intro、两段转场和PNG：采样约167秒，稳态136秒，Spine窗口平均11.84fps；
  进程RSS约9.0MiB、VmSwap约3.05MiB，系统可用内存约12MiB。
  稳态0页新增换出、8页换入；内核OOM计数仍为修复前的1，没有新增杀进程。
  这里的RSS不能当作总内存占用，另有CMA帧缓冲、内核以及zram物理内存。

ref9/ref12/ref16配合本次B8设置均被x265以NumPocTotalCurr不合规拒绝，未使用allow-non-conformance。
因此ref8是这组编码设置已验证的最高合法档，不代表所有HEVC流或任意大小Spine都已覆盖。
预算也不是不受限素材的完整OOM沙箱；更大图集、更多动画或其他并发应用需要另测。
压力素材及完整源码估算位于`build/spine-hevc-stress/`，有效测量及画面对照位于`build/spine-opt-20260924/`。

## 回滚基线

本轮开始前已把既有改动提交为 `61807ebd33765b5cb444e4441f3c2302e76dbd86`，当时工作区干净。
本轮 Spine 修改保持未提交；原始素材在仓库外，构建及生成包位于已忽略的 `build/`。

仅当要丢弃本轮实现且没有新增需保留的改动时，从本仓库根目录执行：

```bash
git restore --source=61807ebd33765b5cb444e4441f3c2302e76dbd86 --staged --worktree -- \
  CMakeLists.txt src/config.h src/main.c src/overlay/opinfo.h src/overlay/overlay.c src/overlay/overlay.h \
  src/prts/operators.c src/prts/prts.c src/render/mediaplayer.c src/render/mediaplayer.h src/render/mediaplayer_ffmpeg.c
git clean -nd -- cmake/Spine.cmake src/overlay/spine.c src/overlay/spine.h src/spine \
  src/render/video_memory_budget.c src/render/video_memory_budget.h \
  testdata/spine_angel2 tests/test_spine.py tests/test_spine_raster.c tests/test_video_memory_budget.c \
  tools/spine docs/spine_overlay.md
```

确认预览只包含本轮文件后，把第二条命令的 `-nd` 改为 `-fd`，再用 `git status --short` 核对。
这样恢复 Git 干净状态，保留原本已存在的忽略文件和构建产物；不执行全目录 `clean -fdx`。
