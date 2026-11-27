# Ark-Models 动态立绘全量调查

调查时间：2026-09-24。用于 drm_app_neo 的 Spine 动画调度与 C8 导入设计。

## 范围和取证

- 仓库：[isHarryh/Ark-Models](https://github.com/isHarryh/Ark-Models)。本次读取 main 时固定到 `3745e5c6e10b5252b2a5e1f1841ebef62b7ef15b`。
- 仅调查该提交的 `models_illust`，目录树 SHA 为 `b35fbb8ac5a40ce9cbfb53c44486008b33adc30d`，GitHub API 返回 `truncated: false`。
- 仓库元数据自述生成日期为 2026-08-02。这是当前仓库快照，不代表截至调查日游戏中的全部立绘。
- 共 96 套模型，对应 57 个干员中文名；26 套默认立绘、70 套时装。目录和元数据 96 项完全对应。
- 未克隆 Git 历史，未下载 PNG。下载 96 个骨骼和 96 个 atlas，共 140,333,552 字节（约 133.83 MiB），另取目录树及约 1.89 MB 的根元数据。跳过的 102 张 PNG 共 464,886,263 字节。
- 每个下载文件校验长度和 Git blob SHA-1；192/192 通过。复用现有 Spine 3.8 C runtime 解析结构，96/96 成功，未读取纹理像素、未逐帧渲染。
- 本地完整结果：`build/ark-models-survey/catalog.json`；下载凭据：`download-manifest.json`、`tree.json`；名称映射：`models_data.json`。
- 复现工具：同目录的 `download.py`、`catalog.c`、`catalog-build.sh`、`survey.py`。源码和工具不依赖新增生产代码。

## 动画约定

总计 298 条动画，名字大小写在此快照中完全一致：

- `Idle`：96 套都有，时长 3–21.467 秒，中位数 8 秒。
- `Interact`：92 套，时长 2.5–43.667 秒，中位数 14 秒。实际名字是 `Interact`，不是 `Interactive`。
- `Special`：92 套，时长 6–30.667 秒，中位数约 12.617 秒。
- `Start`：15 套，时长 1.667–8.5 秒，中位数 4.2 秒。
- `Default`：2 套，时长均为 0。
- `exLayer_1`：1 套，时长 16 秒。

96 套按动画组合分布：

- 75 套：`Idle / Interact / Special`。
- 15 套：上述三条再加 `Start`。
- 3 套：只有 `Idle`，分别是凯尔希 `003_kalts_sale#14`、新约能天使 `1041_angel2_iteration#6`、克洛丝 `124_kroos_sale#14`。
- 1 套：阿米娅 `1001_amiya2_sale#16`，只有 `Default / Idle`。
- 1 套：老鲤 `322_lmlee_witch#3`，标准三条加 `Default`。
- 1 套：遥 `4202_haruka_iteration#6`，标准三条加 `exLayer_1`。

特别注意：本次板上新约能天使是默认立绘 `1041_angel2`，有 Idle 9 秒、Interact 与 Special 各 17.333334 秒；同角色的 `iteration#6` 时装只有一条 Idle 21.466667 秒，不能按干员名字复用动作清单。

`Default` 是零时长姿态动画，不应作为随机动作。遥的 `exLayer_1` 仅 38 条时间轴（其 Idle 为 1083 条），更像局部附加控制；仅据名称和结构不能确定游戏中的混合轨道和用途，应保留为显式配置项。

有 `Start` 的 15 套（省略共同前缀 `dyn_illust_`）：

- 凯尔希 `003_kalts_boc#6`
- 浊心斯卡蒂 `1012_skadi2_iteration#2`
- 纯烬艾雅法拉 `1016_agoat2_epoque#34`、`1016_agoat2_epoque#57`
- 圣约送葬人 `1032_excu2_sale#12`
- 维什戴尔 `1035_wisdel_sale#14`
- 荒芜拉普兰德 `1038_whitw2_sale#15`
- W `113_cqbw_epoque#7`
- 令 `2023_ling_nian#12`
- 重岳 `2024_chyue_cfa#1`
- 塑心 `245_cello_sale#12`
- 缪尔赛思 `249_mlyss_boc#8`
- 玛恩纳 `4064_mlynar_epoque#28`
- 魔王 `4134_cetsyr_epoque#50`
- 异客 `472_pasngr_epoque#17`

骨骼导出的是动作、时长、时间轴与事件；本次目录和元数据没有提供 Idle 到 Special 的随机概率、间隔、点击映射或播放状态机。因此，下面的规则是结合用户游戏观察提出的播放器设计，不是从素材中还原出的游戏实现。

建议默认调度：进入素材时可播放一次 `Start`，然后循环 `Idle`；在 Idle 完整周期结束且满足可配置冷却、概率条件时播放一次 `Special`，结束返回 Idle；点按触发一次 `Interact`，结束返回 Idle。缺少某动作就禁用对应行为。点击打断、排队和混合过渡策略须在播放器中明确规定，避免每次点按都将 10–40 秒动作从头重启。

保留原动画名，导入时生成显式绑定，允许素材覆盖。`Default` 和 `exLayer_1` 不自动加入随机池；不使用“最长动画”代替 Idle。所有动作共用视口和缩放，避免切动作时因包围盒变化造成角色跳变。

## 骨骼和图集格式

- 96 套全部声明 Spine **3.8.99**；92 个 binary、4 个 JSON。96 套各只有一个运行时 skin，时装差异来自不同模型目录。
- 4 个 JSON 骨骼均无文件扩展名：纯烬艾雅法拉 `1016_agoat2_epoque#34`、焰影苇草 `1020_reed2_summer#17`、佩佩 `4058_pepe` 和 `4058_pepe_sightseer#2`。
- 使用元数据 `assetList[".skel"]` 获取骨骼文件名，再按内容识别 binary/JSON；不能只匹配 `*.skel`。
- 年默认的骨骼文件为 `dyn_illust_char_2014_nian2.skel`，与 atlas 不同 stem。另有 7 个目录用小写 `ambiencesynesthesia`，文件名却用 `ambienceSynesthesia`。69 个目录名含 `#`，下载 URL 必须编码。
- 90 套单页 atlas，6 套双页，共 102 页；全部声明 `RGBA8888`、`Linear,Linear`、`repeat: none`。页面最大 2602×2602，全部在当前 4096 上限内。
- 双页模型：假日威龙陈 `1013_chen2_boc#6`、年 `2014_nian`、夕 `2015_dusk_nian#7`、令 `2023_ling`、傀影 `250_phatom_sale#4`、澄闪 `377_gdglow_summer#12`。

[固定提交 README](https://raw.githubusercontent.com/isHarryh/Ark-Models/3745e5c6e10b5252b2a5e1f1841ebef62b7ef15b/README.md) 明确说明 2025-03 起全部纹理强制为 Premultiplied Alpha（PMA）。102 个 atlas 都没有 `pma:` 标记，因此 alpha 模式必须由来源约定或显式配置指定。本次未下载图片，未对 PNG 像素作独立验证。

现有 `prepare.py` 将输入视作 straight RGBA 后再乘 alpha。如果直接输入这些按 README 声明为 PMA 的图片，会重复乘 alpha、使半透明部分变暗。应在 PC 端显式处理输入 alpha 模式，并统一到打包器需要的表示。

元数据 `sortTags` 中的 `Special` 表示异格干员，35 套带该标签；它与动画名 `Special` 完全是两回事。

## 当前 C8 实现需要处理的差异

- 37 套定义非 normal 混合槽位：33 套含 additive、9 套含 multiply、1 套含 screen；这些分类相互重叠。
- 26 套定义双色染色槽位；与非 normal 合并去重为 53 套。
- 附件类型有 mesh、region、path、clipping。path 为骨骼路径约束数据，不能简单当作需要直接绘制的图片附件。
- 现有 `spine_c8_visit()` 遇到实际活动的非 normal 或双色绘制槽位会报不支持。上述 53 套是静态结构标记，不能据此断言所有动画、所有帧都会遇到它们；完整兼容仍需逐动画验证。
- 当前 binary + 单页包格式直接挡住 4 套 JSON 和 6 套双页，两组互不重叠。可在 PC 预处理增加 JSON 支持及图集重排，或扩展运行时包格式。
- 将 binary、单页、无非 normal / 双色声明三项合并筛选，仅 35 套通过这一保守静态筛选。这不是 35 套已经通过画面、速度或内存验证；PMA 处理仍需统一。
- 现有加载器只保留选定的单条动画，其余时间轴被释放。实现 Idle/Special/Interact 需要修改动画保留策略，并重新测试 H.265 最大压力场景。
- 3 套声明骨骼事件：维什戴尔 `1035_wisdel_sale#14`、重岳 `2024_chyue_cfa#1`、缪尔赛思 `249_mlyss_boc#8`。实际动画事件时间轴仅在前者发现 `Boom`：Start 的 0 秒与 Interact 的 12.5 秒。后两者有音频路径声明，但下载目录没有音频资源；不能认为骨骼包能自动播放完整语音。

## D1s 成本边界

只按 atlas 声明尺寸、每像素一个 C8 字节计算，各套纹理需 **3.05–8 MiB**，中位数约 **4.98 MiB**；还没有计入调色板、混合查找表、骨骼、时间轴、画布、视频缓冲和加载峰值。

年默认和傀影 `sale#4` 都是两页 2048×2048，仅 C8 纹理即 8 MiB。新约能天使默认是 1964×1964，约 3.68 MiB；不能用它的板测结果代表整个目录。

骨骼数量范围 289–1683，中位数 706；槽位数量 129–745，中位数 331。玛恩纳 `4064_mlynar_epoque#28` 达 1683 根骨骼，约为当前新约能天使 849 根的两倍；但骨骼数不能直接换算帧率，网格、约束、可见像素与混合模式都会影响耗时。

建议先完成新约能天使单图集的多动画状态机和内存回归，再逐项补 PMA、JSON、多图集、混合模式、双色染色。导入器应输出能力检查和预计常驻开销，避免把“能解析”误当成“板上能稳定播放”。
