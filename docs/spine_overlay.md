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
  -DCMAKE_TOOLCHAIN_FILE="${BUILDROOT_DIR:?set BUILDROOT_DIR}"/output/host/share/buildroot/toolchainfile.cmake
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
`scale=1` 完整容纳整个动画，取 1.8 时接近全屏，会裁切横向构图；不降低实际绘制分辨率。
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
