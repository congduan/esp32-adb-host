# M4e 实现说明（圆屏视觉打磨）

本轮把 `firmware/components/ui/ui.cpp` 按一套写下来的 480×480 圆屏规范统一：设计 token、圆屏几何校验、触控目标 ≥48×48、字号三档、动效克制、标题/返回位置一致。**只改 UI 视觉与布局，不改交互/业务逻辑**，未触碰 `adb_core`、`app_state.cpp`、`console.cpp`、协议/状态机/队列/触摸回调语义与 `sdkconfig.defaults`（`CONFIG_LV_MEM_SIZE_KILOBYTES=64` 保持不变）。当前没有真机板子/手机，以下均为**软件实现 + 主机测试 + 固件构建验证**，未做任何真机或视觉效果验证。

## 1. 与简报/源码的核对

- 简报写当前 HEAD 为 `0862454`，实际仓库 HEAD 为 `90695b5`（多出两条 docs 提交：`0862454..90695b5`）；本轮基于实际 `90695b5` 工作。
- 简报写 `ui.cpp` 约 2810 行，实际改动前 2807 行（差异仅为行数估计）。
- 简报写旧 `COL_*` 在 `ui.cpp:219-225`，实际确为该位置；但 `files_status_color` 等静态初始化在 `:199`，为了让静态变量也能直接使用 `COL_MUTED`，本轮把设计 token 块整体移到文件顶部（`ui.cpp:25-84`，字体全局声明之后）。
- 原实现有 4 档字号（`small_font` 14 / `body_font` 16 / `subtitle_font` 20 / `title_font` 26）。本轮收敛为 3 档：`FONT_SMALL`=14、`FONT_BODY`=16、`FONT_TITLE`=20（`subtitle_font`），`shell_font`=16 作为等宽字体归入 16px 档；删除 `title_font` 变量与 `lv_font_montserrat_26` 初始化（仅列表标题和数字键盘输入两处使用，改到 20px 档）。附带效果是链接时不再拉入 26px 字体 bitmap，Flash Data 明显下降。
- 简报提到的 `pkg_row_btn`/`push_row_btn` 实际名为 `kPkgRowBtnH`/`kPushRowBtnH`（原值均为 48，现为 `= kBtnH`）；行高 `kPkgRowH`/`kPushRowH` 原为 52，现为 `kBtnH + kGapXs`（48+4），槽位数仍为 8，未增大。
- 原实现中没有任何 LVGL animation（`grep -n "lv_anim\|LV_ANIM_ON" firmware/components/ui/ui.cpp` 为空）；滚动/进度条本来就用 `LV_ANIM_OFF`，本轮未新增也未改动动效。

## 2. 设计 token 表（`ui.cpp:25-84`）

圆屏几何：480×480 圆形，圆心 `(240,240)`，半径 240；距中心竖直偏移 `dy` 处的可用弦宽为 `2*sqrt(240^2 - dy^2)`。内接居中 320×320 方形（x/y 80..400）完整落在圆内（y=80/400 处弦宽约 358px）。所有控件按“内容宽度 + 左右各 8px 边距 ≤ 控件纵向区间最小弦宽”核算。

### 2.1 几何 / 间距 / 形状

| Token | 值 | 用途 |
|---|---|---|
| `kScreenSize` / `kScreenCenter` / `kScreenRadius` | 480 / 240 / 240 | 圆屏几何与遮罩尺寸 |
| `kSafeSquare` | 320 | 内接安全方形边长（注释与 `static_assert`） |
| `kEdgeMargin` | 8 | 左右安全边距 |
| `kHeaderY` / `kHeaderW` | 46 / 260 | 统一标题区：y=46 起，宽 260（y=46 弦宽约 283px，260+16=276 通过） |
| `kBackY` / `kBackW` / `kBackH` | 396 / 210 / 52 | 统一底部返回按钮：y=396..448（底边弦宽约 240px，210+16=226 通过）；取 210×52 是为了不缩小任何现有返回/授权按钮（Device 210×48、Auth 180×52 等） |
| `kGapXs` / `kGapSm` / `kGapMd` / `kGapLg` | 4 / 6 / 8 / 12 | 间距档 |
| `kRadiusCard` / `kRadiusDot` | 12 / 6 | 卡片/按钮圆角；状态点圆角（12px 点） |
| `kPadSm` / `kPadMd` | 4 / 8 | 按钮内边距 / 面板内边距 |
| `kBtnH` / `kBtnH52` / `kBtnH56` | 48 / 52 / 56 | 常规按钮 / 主操作按钮 / 大按钮（均 ≥48） |
| `kKeypadKeyH` | 56 | 数字键盘按键高度（宽 64） |
| `kTouchMin` | 48 | 触控目标下限（`static_assert` 校验） |
| `kPanelW` / `kRowW` / `kLabelW` / `kTextBoxW` / `kActionBtnW` | 310 / 300 / 290 / 320 / 286 | 面板宽 / 列表行与滚动区宽 / 面板内标签宽 / 文本框宽 / 快捷操作卡片按钮宽 |
| `kOverlayOpa` | 235 | 遮罩层背景不透明度 |

### 2.2 颜色

| Token | 值 | 用途 |
|---|---|---|
| `COL_PRIMARY` | `0x4c8dff` | 主色（按下态、进度条、discovered 状态点） |
| `COL_SUCCESS` | `0x34c759` | 成功（connected、挂载、完成、配对成功） |
| `COL_WARN` | `0xff9f0a` | 进行中/警告（连接中、认证中、执行中、退出码未知） |
| `COL_ERR` | `0xff453a` | 错误/失败（统一错误文案颜色） |
| `COL_MUTED` | `0x9aa4b2` | 次要/加载中/空态文案 |
| `COL_CARD` | `0x1a2230` | 卡片/按钮背景 |
| `COL_PANEL` | `0x10141a` | 面板/输出框背景 |
| `COL_TEXT` | `0xffffff` | 主文字 |
| `COL_TEXT_SOFT` | `0xe6edf3` | Shell 等宽输出文字 |
| `COL_DISABLED` | `0x11151c` | 禁用按钮背景 |
| `COL_OFFLINE` | `0x8e8e93` | lost/disconnected 状态点 |
| `COL_ACTION_BG` / `COL_ACTION_BORDER` | `0x263246` / `0x3a4a63` | 快捷操作卡片内按钮背景/描边 |
| `COL_DANGER_BG` | `0x6e2020` | 强制停止按钮背景 |

### 2.3 字号档（3 档）

| Token | 来源字体 | 像素档 | 用途 |
|---|---|---|---|
| `FONT_SMALL` | `lv_font_montserrat_14` + `simsun_16_cjk` 回退 | 14 | 辅助说明、计数、按键小字、状态小字 |
| `FONT_BODY` | `lv_font_montserrat_16` + 回退 | 16 | 正文、按钮、状态、列表行 |
| `FONT_TITLE` | `lv_font_montserrat_20` + 回退 | 20 | 页面标题、倒计时、按键数字、当前值 |
| `FONT_MONO` | `lv_font_unscii_16` + 回退 | 16（与 body 同档） | Shell 输出等宽字体 |

## 3. 公共 helper（`ui.cpp:310-424`）

- `style_plain_box` / `style_card_box` / `style_action_button`：统一透明容器、卡片/面板、快捷操作按钮样式，删掉各屏重复的 bg/border/pad/scrollbar 设置。
- `make_header` / `make_back_button`：统一标题区（y=46、宽 260、`FONT_TITLE`、`COL_TEXT`）与返回按钮（y=396、210×52、`FONT_BODY`）。
- `make_overlay`：统一全屏 480×480 遮罩（黑底、`kOverlayOpa`、无滚动、点击背景关闭），数字键盘/确认弹层/文件名键盘共用。
- `make_button` / `make_text_box` 改用 token；`make_text_box` 复用 `style_plain_box`。

## 4. 逐屏审计表

弦宽校验统一按“控件最大宽度 + 左右各 8px（即 +16） ≤ 控件纵向区间内最小弦宽”核算；下表“纵向范围”取该屏最宽控件的区间（其余控件均已按同一脚本核算，`bad=0`）。

| 屏幕 | 最宽内容（宽） | 纵向范围 (y) | 最小弦宽 | 宽+16 校验 | 最小触控目标 | 字号档 |
|---|---|---|---|---|---|---|
| List（设备列表） | 容器 280 / 卡片 276 | 152..316 | 446.6 | 296 ≤ 446.6 OK | 180×48（刷新；卡片 276×60） | small/body/title |
| Device（设备详情） | 信息框 310 | 100..176 | 389.9 | 326 ≤ 389.9 OK | 148×48（双列按钮；返回 210×52） | small/body/title |
| Shell | 输出框 300 | 100..256 | 389.9 | 316 ≤ 389.9 OK | 190×48（预设按钮；返回 210×52） | small/body/title/mono |
| Pair（配对） | 密码标签 320 | 268..288 | 470.3 | 336 ≤ 470.3 OK | 130×48（重生成/配对码；返回 210×52） | small/body/title |
| Actions（快捷操作） | 设备名 320 | 74..94 | 346.7 | 336 ≤ 346.7 OK | 286×52（返回 210×52） | small/body/title |
| DeviceInfo | 面板 310 | 80..380 | 357.8 | 326 ≤ 357.8 OK | 210×52（返回；面板滚动） | small/body/title |
| Packages | 计数 320 | 74..92 | 346.7 | 336 ≤ 346.7 OK | 300×48（行按钮；返回 210×52） | small/body/title |
| Package | 名称/状态框 320 | 76..374 | 350.5 | 336 ≤ 350.5 OK | 240×56（强制停止；返回 210×52） | small/body/title |
| Setting | 标题/文本框 320 | 74..268 | 346.7 | 336 ≤ 346.7 OK | 130×52（修改/删除；返回 210×52） | small/body/title |
| Files | 状态框 320 | 164..244 | 455.3 | 336 ≤ 455.3 OK | 148×48（拉取/推送；返回 210×52） | small/body/title |
| PushList | 副标题 320 | 74..110 | 346.7 | 336 ≤ 346.7 OK | 300×48（行按钮；返回 210×52） | small/body/title |
| AuthPrompt | 状态框 300 | 256..332 | 443.3 | 316 ≤ 443.3 OK | 210×52（取消/返回按钮） | small/body/title |
| Keypad 覆盖层 | 输入标签 340 | 88..112 | 371.5 | 356 ≤ 371.5 OK | 64×56（按键；确认 120×48、取消 90×48） | body/title |
| Confirm 覆盖层 | 消息框 320 | 100..240 | 389.9 | 336 ≤ 389.9 OK | 130×52（确认/取消） | body |
| NamePad 覆盖层 | 键盘网格 374 | 118..322 | 413.4 | 390 ≤ 413.4 OK | 50×48（按键；底行 96/100×48） | small/body/title |

其他关键几何点：

- 标题区：所有顶层页面统一 `y=46`、宽 260、`FONT_TITLE`；`y=46` 弦宽 282.6，260+16=276。
- 返回按钮：Device / Actions / DeviceInfo / Packages / Package / Setting / Files / PushList / Pair / AuthPrompt / Shell 统一 `y=396`、210×52；底边 `y=448` 弦宽 239.5，210+16=226。Packages/PushList 原返回 150×48→210×52，Device 原 210×48→210×52，Auth 原 180×52→210×52，均未缩小。
- Pair 重排：标题回到 y=46 后，QR 画布从 240px 调到 190px（`kQrTargetPx`，y=74..264），密码标签 y=268、状态框 300×44 y=292..336、两枚次级按钮 130×48 y=342..390、返回 210×52 y=396..448。QR 实际像素按模块数整数缩放（版本约 5、45 模块时 190/45=4 → 180px），扫描距离需真机核对。
- NamePad 重排：标题 y=44、输入框 270×44 y=70..114、键盘网格 374×204 y=118..322、底行 320×48 y=330..378；原网格 y=94 时 374+16=390 > 弦宽 381，已下移并收紧。
- Keypad：标题宽 320→300（y=66 弦宽 330.6），输入标签宽 360→340（y=88 弦宽 371.5），其余按键/网格位置不变。
- 动效：全文件无 `lv_anim_*` / `LV_ANIM_ON`；现有滚动与进度条保持 `LV_ANIM_OFF`（`ui.cpp:1421,1519,2021,2200,2317,2519`），本轮未新增动效。
- 长文本：设备信息、快捷操作结果、包名/状态、设置值/状态、授权状态、文件状态、配对状态、Shell 输出等继续使用 `make_text_box`/可滚动面板 + 换行 label；确认弹层消息从 `make_label` 改为 `make_text_box`（仅临时遮罩内多一个容器节点，常驻屏幕控件节点数未增加）。列表仍保持 8 槽位复用（`kPkgRowSlots=8`、`kPushRowSlots=8`）。

## 5. 改动清单（`firmware/components/ui/ui.cpp`）

- `:23-84` 设计 token 块：圆屏几何/间距/圆角/按钮高度/宽度/触控下限/状态色/3 档字号；删除 `title_font`。
- `:310-424` 样式与结构 helper：`style_plain_box`、`style_card_box`、`style_action_button`、`make_header`、`make_back_button`、`make_overlay`；`make_screen`/`make_button`/`make_text_box` 改用 token。
- `:400-417` `state_color` 改用 `COL_OFFLINE`；`:199` `files_status_color` 初始化改用 `COL_MUTED`。
- `:591-655` List：统一 header，圆角/颜色 token 化。
- `:661-710` Keypad：`make_overlay` 复用、标题 300、输入 340、按键字体 token。
- `:892-902` Confirm：`make_overlay` 复用、消息框改 `make_text_box`、按钮高度 token。
- `:1027-1071` Device：统一 header（260 y=46）、返回改为统一 210×52 y=396、按钮高度/字体 token。
- `:1157-1212` Actions：统一 header、设备名/滚动区下移（y=74/104，高 276）、卡片样式与按钮宽度 token。
- `:1237-1320` DeviceInfo：统一 header、面板 token、标签宽 290。
- `:1365-1450` Packages：统一 header、计数 y=74、列表 y=100、行宽 300、返回统一。
- `:1536-1561` Package：统一 header、名称框 y=76、状态框/返回位置、危险按钮颜色 token。
- `:1639-1669` Setting：统一 header、标题/ns/值/状态/按钮整体重排（y=74/98/122/198/278）、返回统一。
- `:1926-1952` AuthPrompt：统一 header、名称 y=74、指纹 y=102、按钮统一 210×52 y=396。
- `:2113-2142` NamePad：`make_overlay` 复用、标题/输入/网格/底行重排（y=44/70/118/330）、字体 token。
- `:2288-2331` Files：统一 header、TF/进度/状态/按钮重排（y=74/120/140/164/252/308）、返回统一。
- `:2394-2446` PushList：统一 header、副标题 y=74 宽 320、列表 y=110 高 246、返回统一。
- `:2476-2530` Shell 状态颜色 token 化（busy=WARN、失败=ERR、成功=SUCCESS、就绪=MUTED）。
- `:2554-2597` Shell：统一 header、输出/预设行/状态/返回重排、等宽字体 token。
- `:2630-2744` Pair：统一 header、QR 190 y=74、密码/状态/次级按钮/返回重排；`kQrTargetPx=190`、`kQrY=74`（`:212-215` 附近）。
- `:2755-2764` 字体初始化删除 `title_font`（`lv_font_montserrat_26`），保留 14/16/20/16 等宽。

## 6. 验证结果（软件/构建）

- 主机测试：`ctest` 6/6 全绿（`protocol/crypto/connection/pairing/actions/sync`）。
- 固件构建：`BUILD_EXIT=0`、`SIZE_EXIT=0`，编译警告 0 条（`grep -c "warning:" /tmp/m4e-build.log` = 0），未 fullclean，同一时间仅一个编译。
- `idf.py size`：
  - `esp32_adb_host.bin` `0x1e7fa0`（1,998,752 B，分区余 52%）；
  - Flash Code 1,384,894 B，Flash Data 480,376 B，DIRAM 210,159 / 341,760 B（61.49%），IRAM 16,384 / 16,384 B（100%）。
  - 相对 M4d 基线（`0x1f0400` / Flash Code 1,386,002 / Flash Data 513,148 / DIRAM 210,199）bin 减少 33,888 B，Flash Data 减少 32,772 B（与移除 26px 字体 bitmap 一致），DIRAM 减少 40 B。
- 静态审计：
  - `grep -n "lv_anim\|LV_ANIM_ON" firmware/components/ui/ui.cpp` 无输出（退出码 1）。
  - 所有 `make_button` 调用点宽高均 ≥48（最小为 NamePad 按键 50×48，高度最小 48；返回统一 210×52）。
  - 逐屏弦宽脚本核算 57 项全部通过（`bad=0`）。

## 7. 诚实边界

- **无真机板子/手机，无截图**：以上仅为软件实现、代码/几何审计、主机测试与固件构建验证；圆屏实际显示效果、字体回退渲染、触摸命中手感、长文本换行、二维码实际扫描距离均**未上板验证**。
- 视觉结论只能靠构建与代码审计，不能据此宣称真机视觉通过；接板后需按第 8 节实拍核对。
- QR 画布由 240px 缩小到 190px（实际像素按模块整数缩放可能约 180px），是为统一标题区与返回按钮让出的纵向空间；真机扫码是否足够清晰需重点核对，必要时可改为更紧凑的配对页布局或放宽标题区规范。
- Keypad 设置值输入最多 64 位数字，长输入在 340px 宽标签内换行后仍可能与键盘网格视觉重叠（沿用原行为，未改输入逻辑）；长文本滚动容器在 64KB LVGL 堆下的实际余量需上板观察。
- 确认弹层改用 `make_text_box` 临时增加 1 个容器节点（仅弹层存在期间），常驻页面与列表槽位节点数未增加。
- Shell 输出/文件状态等长文本使用 `make_text_box` 滚动，未新增字体或动画；`CONFIG_LV_MEM_SIZE_KILOBYTES=64` 未改。

## 8. 接板核对清单

1. 逐屏实拍 480×480 圆屏：确认标题、返回按钮、列表卡片、按钮行、键盘行不贴圆角/不被裁切；重点看 List 卡片滚动、Pair QR 与底部按钮、NamePad 7 列键盘、Keypad 数字键、Files/Packages/PushList 列表滚动。
2. 核对标题/返回一致性：Device/Actions/DeviceInfo/Packages/Package/Setting/Files/PushList/Pair/AuthPrompt（及 Shell）标题 y 与返回 y=396 的视觉位置。
3. 触摸命中：逐个点按返回、列表行、快捷操作按钮、配对页三按钮、授权页按钮、确认弹层、数字键盘、字符键盘、Files 四个按钮；确认 ≥48×48 区域手感与不误触。
4. 字号与换行：确认 14/16/20 三档可读，中文回退（SimSun 16）与 Montserrat 混排无截断；长设备名/包名/错误文本/设置值/Shell 输出在滚动容器内正常换行与滚动。
5. 动效与性能：确认列表滚动、进度条、Shell 自动滚底无动画卡顿；观察 64KB LVGL 堆余量与多屏切换无内存增长。
6. 状态色：核对成功绿、警告橙、错误红、次要灰、进行中/未知退出码在真机上的对比度与一致性。
7. QR 扫描：核对 Pair 页 190px 画布在手机相机下的识别距离与成功率；若不足，记录实际版本/模块数与像素并调整布局。
