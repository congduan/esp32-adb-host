# M4e 实现说明（圆屏视觉打磨）

本轮把 `firmware/components/ui/ui.cpp` 按一套写下来的 480×480 圆屏规范统一：设计 token、圆屏几何校验、触控目标 ≥48×48、字号三档、动效克制、标题/返回位置一致。**只改 UI 视觉与布局，不改交互/业务逻辑**，未触碰 `adb_core`、`app_state.cpp`、`console.cpp`、协议/状态机/队列/触摸回调语义与 `sdkconfig.defaults`（`CONFIG_LV_MEM_SIZE_KILOBYTES=64` 保持不变）。当前没有真机板子/手机，以下均为**软件实现 + 主机测试 + 固件构建验证**，未做任何真机或视觉效果验证。

## 1. 与简报/源码的核对

- 本轮工作起点为 `90695b5`；推送前已把本轮两个提交 rebase 到 `origin/main` `25790a9`（合并 dependabot 的 `softprops/action-gh-release` action 版本升级，仅改 `.github/workflows/release.yml`，与源码无关）之上，历史保持线性。
- 简报写 `ui.cpp` 约 2810 行，实际改动前 2807 行；本轮收尾修复后 2833 行。
- 原 `COL_*` 常量块与 `files_status_color` 位置：`files_status_color` 在 M4e 改动后的位置为 `ui.cpp:262`（改动前为 `:199`）；为了让静态初始化直接使用 `COL_MUTED`，本轮把设计 token 块整体移到文件顶部（`ui.cpp:25-85`，含 `:85` 的 `FONT_MONO` 别名）。
- 原实现有 4 档字号（`small_font` 14 / `body_font` 16 / `subtitle_font` 20 / `title_font` 26）。本轮收敛为 3 档：`FONT_SMALL`=14、`FONT_BODY`=16、`FONT_TITLE`=20（`subtitle_font`），`shell_font`=16 作为等宽字体归入 16px 档；删除 `title_font` 变量与 `lv_font_montserrat_26` 初始化（仅列表标题和数字键盘输入两处使用，改到 20px 档）。附带效果是链接时不再拉入 26px 字体 bitmap，Flash Data 明显下降（`CONFIG_LV_FONT_MONTSERRAT_26=y` 仍留在 `sdkconfig.defaults`，实际靠链接 GC 省掉，后续可清理）。
- 简报提到的 `pkg_row_btn`/`push_row_btn` 实际名为 `kPkgRowBtnH`/`kPushRowBtnH`（原值均为 48，现为 `= kBtnH`）；行高 `kPkgRowH`/`kPushRowH` 原为 52，现为 `kBtnH + kGapXs`（48+4），槽位数仍为 8，未增大。
- 原实现中没有任何 LVGL animation（`grep -n "lv_anim\|LV_ANIM_ON" firmware/components/ui/ui.cpp` 为空）；滚动/进度条本来就用 `LV_ANIM_OFF`，本轮未新增也未改动动效。

## 2. 设计 token 表（`ui.cpp:25-85`）

圆屏几何：480×480 圆形，圆心 `(240,240)`，半径 240；纵坐标 `y` 处的水平可用弦宽为 `2*sqrt(240^2 - (y-240)^2)`。内接居中 320×320 方形（x/y 80..400）完整落在圆内。

> 几何校验口径：水平弦宽条件「内容宽度 + 左右各 8px ≤ 控件纵向区间最小弦宽」只保证**水平**余量，不等于到圆弧的**径向**最短距离。径向距离按 `R - max hypot(|x-240|, |y-240|)`（直角）或 `R - (hypot(|x-240|-r, |y-240|-r) + r)`（带半径 `r` 圆角）核算。按此口径：统一标题 `header`（260×24，y=46..70）顶角径向余量约 **6.5px**（<8px，水平余量 11.3px）；统一返回 `back`（210×52，y=396..448）直角底角径向余量约 **7.0px**，因 `kRadiusCard=12` 圆角实际圆弧外缘径向余量约 **11.1px**。两者均在圆内不裁切，标题顶角径向余量列入接板核对项。

### 2.1 几何 / 间距 / 形状

| Token | 值 | 用途 |
|---|---|---|
| `kScreenSize` / `kScreenCenter` / `kScreenRadius` | 480 / 240 / 240 | 圆屏几何与遮罩尺寸 |
| `kSafeSquare` | 320 | 内接安全方形边长（注释与 `static_assert`） |
| `kEdgeMargin` | 8 | 左右安全边距 |
| `kHeaderY` / `kHeaderW` | 46 / 260 | 统一标题区：y=46 起，宽 260 |
| `kBackY` / `kBackW` / `kBackH` | 396 / 210 / 52 | 统一底部返回按钮：y=396..448；取 210×52 是为了不缩小任何现有返回/授权按钮（Device 210×48、Auth 180×52 等） |
| `kGapXs` / `kGapSm` / `kGapMd` / `kGapLg` | 4 / 6 / 8 / 12 | 间距档 |
| `kRadiusCard` / `kRadiusDot` | 12 / 6 | 卡片/按钮圆角；状态点圆角（12px 点） |
| `kPadSm` / `kPadMd` | 4 / 8 | 按钮内边距 / 面板内边距 |
| `kBtnH` / `kBtnH52` / `kBtnH56` | 48 / 52 / 56 | 常规按钮 / 主操作按钮 / 大按钮（均 ≥48） |
| `kKeypadKeyH` | 56 | 数字键盘按键高度（宽 64） |
| `kTouchMin` | 48 | 触控目标下限（`static_assert` 校验） |
| `kPanelW` / `kRowW` / `kLabelW` / `kTextBoxW` / `kActionBtnW` | 310 / 300 / 290 / 320 / 286 | 面板宽 / 列表行与滚动区宽 / 面板内标签宽 / 文本框宽 / 快捷操作卡片按钮宽 |
| `kOverlayOpa` | 235 | 遮罩层背景不透明度 |
| `kQrTargetPx` / `kQrMaxPx` / `kQrMaxVersion` / `kQrY` | 205 / 300 / 10 / 74 | 配对二维码目标画布边长 / PSRAM 缓冲区上限 / 最大版本 / 起始纵坐标（`ui.cpp:209-212`） |

### 2.2 颜色

| Token | 值 | 用途 |
|---|---|---|
| `COL_PRIMARY` | `0x4c8dff` | 主色（按下态、进度条、discovered 状态点） |
| `COL_SUCCESS` | `0x34c759` | 成功（connected、挂载、完成 exit=0、配对成功） |
| `COL_WARN` | `0xff9f0a` | 进行中/警告/未知或非零退出码（连接中、认证中、执行中） |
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

## 3. 公共 helper（`ui.cpp:311-424`）

- `style_plain_box` / `style_card_box` / `style_action_button`：统一透明容器、卡片/面板、快捷操作按钮样式，删掉各屏重复的 bg/border/pad/scrollbar 设置。
- `make_header` / `make_back_button`：统一标题区（y=46、宽 260、`FONT_TITLE`、`COL_TEXT`）与返回按钮（y=396、210×52、`FONT_BODY`）。
- `make_overlay`：统一全屏 480×480 遮罩（黑底、`kOverlayOpa`、无滚动、点击背景关闭），数字键盘/确认弹层/文件名键盘共用。
- `make_screen`（`:311`）/ `make_button` / `make_text_box`（`:389`）改用 token；`make_text_box` 复用 `style_plain_box`；`state_color`（`:436-453`）改用 `COL_OFFLINE`。

## 4. 逐屏审计表

弦宽校验按「控件（或并排按钮组合外框）最大宽度 + 左右各 8px ≤ 控件纵向区间内最小弦宽」核算，另给出径向余量抽样（见第 2 节口径）。

| 屏幕 | 最宽内容（宽） | 纵向范围 (y) | 最小弦宽 | 宽+16 校验 | 最小触控目标 | 字号档 |
|---|---|---|---|---|---|---|
| List（设备列表） | 容器 280 / 卡片 276 | 152..316 | 446.6 | 296 ≤ 446.6 OK | 180×48（刷新；卡片 276×60） | body/title |
| Device（设备详情） | 信息框 310 | 100..176 | 389.9 | 326 ≤ 389.9 OK | 148×48（双列按钮；返回 210×52） | small/body/title |
| Shell | 输出框 300 | 100..256 | 389.9 | 316 ≤ 389.9 OK | 190×48（预设按钮；返回 210×52） | small/body/title/mono |
| Pair（配对） | 密码标签 320 | 282..302 | 459.1 | 336 ≤ 459.1 OK | 130×48（重生成/配对码；返回 210×52） | small/body/title |
| Actions（快捷操作） | 设备名 320 | 74..98 | 346.7 | 336 ≤ 346.7 OK | 286×52（返回 210×52） | small/body/title |
| DeviceInfo | 面板 310 | 80..380 | 357.8 | 326 ≤ 357.8 OK | 210×52（返回；面板滚动） | small/body/title |
| Packages | 计数 320 | 74..92 | 346.7 | 336 ≤ 346.7 OK | 300×48（行按钮；返回 210×52） | small/body/title |
| Package | 名称/状态框 320 | 76..374 | 350.5 | 336 ≤ 350.5 OK | 240×56（强制停止；返回 210×52） | body/title |
| Setting | 标题/文本框 320 | 74..268 | 346.7 | 336 ≤ 346.7 OK | 130×52（修改/删除；返回 210×52） | small/body/title |
| Files | 状态框 320 | 164..244 | 455.3 | 336 ≤ 455.3 OK | 148×48（拉取/推送；返回 210×52） | small/body/title |
| PushList | 副标题 320 | 74..110 | 346.7 | 336 ≤ 346.7 OK | 300×48（行按钮；返回 210×52） | small/body/title |
| AuthPrompt | 状态框 300 | 256..332 | 443.3 | 316 ≤ 443.3 OK | 210×52（取消/返回按钮） | small/body/title |
| Keypad 覆盖层 | 输入标签 340 | 88..112 | 371.5 | 356 ≤ 371.5 OK | 64×56（按键；确认 120×48、取消 90×48） | body/title |
| Confirm 覆盖层 | 消息框 320 | 100..240 | 389.9 | 336 ≤ 389.9 OK | 130×52（确认/取消） | body |
| NamePad 覆盖层 | 键盘网格 374 | 118..322 | 413.4 | 390 ≤ 413.4 OK | 50×48（按键；底行 96/100×48） | small/body/title |

其他关键几何点：

- 标题区：所有顶层页面统一 `y=46`、宽 260、`FONT_TITLE`。
- 返回按钮：Device / Actions / DeviceInfo / Packages / Package / Setting / Files / PushList / Pair / AuthPrompt / Shell 统一 `y=396`、210×52；Packages/PushList 原返回 150×48→210×52，Device 原 210×48→210×52，Auth 原 180×52→210×52，均未缩小。
- **Pair 布局与二维码像素实算**：配对 payload 恒为 `"WIFI:T:ADB;S:studio-<10>;P:<16>;;"` = 51 字节（`firmware/main/pairing_manager.cpp:37-39`）；`qrcodegen_Ecc_MEDIUM` 下 Byte 模式 Version 3 容量 42 字节、Version 4 容量 62 字节 → 恒为 **Version 4（33×33 模块）**；`draw_qr_payload` 的 `total = modules + 8 = 41`（四周 4 模块 quiet zone），`scale = kQrTargetPx / total`，`px = total * scale`。`kQrTargetPx = 205` 时 `scale = 5 → px = 205`（单模块 5px，与 M4e 之前 240 目标时的实际 205px 相同）。本轮一次修复中 `kQrTargetPx` 曾误设为 190，整除断崖导致实际仅 `scale=4 → 164px`（单模块 4px、下方空出 30px），已在评审修复中改回 205。布局：QR `y=74..279`、密码标签 `P: ...` y=282（`FONT_BODY`）、状态框 300×34 `y=304..338`、次级按钮行 268×48 `y=342..390`（2×130 + 间距 8）、返回 210×52 `y=396..448`；配对码模式（二维码隐藏）下密码标签改居中 `y=220`。
- NamePad 重排：标题 y=44、输入框 270×44 y=70..114、键盘网格 374×204 y=118..322、底行 320×48 y=330..378（底行内按钮实占 312px，略左偏 4px，见第 9 节 P3）。
- Keypad：标题宽 300（y=66）、输入标签宽 340（y=88）、网格 value 模式 274×180 / port 模式 204×242、取消 90×48。
- 动效：全文件无 `lv_anim_*` / `LV_ANIM_ON`；现有滚动与进度条保持 `LV_ANIM_OFF`（`ui.cpp:1431,1529,2031,2210,2327,2524` 附近，以 grep 为准）。
- **长文本与单行截断**（评审修复后）：
  - `dev_name`（Device，y=46，260×24，`LV_LABEL_LONG_MODE_DOTS`）、`auth_name`（AuthPrompt，y=74，260×24，`DOTS`）、`act_dev_lbl`（Actions，y=74，320×24，`DOTS`）、`shell_dev_lbl`（Shell，y=74，280×24，`DOTS`）：设备名超长时单行省略，不再折行压住下方控件。
  - `files_tf_lbl`（Files，y=74，280×40，`DOTS`）：TF 状态/错误文案最多两行并省略尾部，不再覆盖 y=120 的进度条。
  - 设备信息、快捷操作结果、包名/状态、设置值/状态、授权状态、文件状态、配对状态、Shell 输出等继续使用 `make_text_box`/可滚动面板 + 换行 label；确认弹层消息从 `make_label` 改为 `make_text_box`（仅临时遮罩内多 1 个容器节点，常驻屏幕节点数未增加；副作用是点击消息区不再穿透关闭弹层，便于滚动长文本）。列表仍保持 8 槽位复用（`kPkgRowSlots=8`、`kPushRowSlots=8`）。
- **Shell 状态颜色**（评审修复）：`update_shell_screen`（`ui.cpp:2528-2543`）中 busy→`COL_WARN`、`seq==0`→「就绪」`COL_MUTED`、`failed`→`COL_ERR`、完成且 `exit_known && exit_code==0`→`COL_SUCCESS`、**非零退出码或退出码未知→`COL_WARN`**（与 Package/Setting 屏对未知退出码的约定一致，避免把 `exit=1` 或「退出码未知」显示成成功绿；判断在 `:2542`）。

## 5. 改动清单（`firmware/components/ui/ui.cpp`）

- `:25-85` 设计 token 块：圆屏几何/间距/圆角/按钮高度/宽度/触控下限/状态色/3 档字号；删除 `title_font`；`FONT_MONO` 别名在 `:85`。
- `:262` `files_status_color` 初始化改用 `COL_MUTED`。
- `:311-424` 样式与结构 helper：`make_screen`、`make_button`、`make_text_box`、`make_overlay`、`style_plain_box`/`style_card_box`/`style_action_button`、`make_header`/`make_back_button`；`state_color` 在 `:436-453` 改用 `COL_OFFLINE`。
- `:591-656` List：统一 header，圆角/颜色 token 化。
- `:661-710` Keypad：`make_overlay` 复用、标题 300、输入 340、按键字体 token。
- `:892-901` Confirm：`make_overlay` 复用、消息框改 `make_text_box`、按钮高度 token。
- `:1027-1075` Device：统一 header（`make_header` `:1038`，260 y=46）、返回统一 210×52 y=396（`:1073`）、按钮高度/字体 token；评审修复加 `dev_name` 单行 `DOTS` + 高 24（`:1041-1042`）。
- `:1159-1218` Actions：统一 header（`:1171`）、设备名 y=74、滚动区 310×276 y=104、卡片与按钮 token；评审修复加 `act_dev_lbl` 单行 `DOTS` + 高 24（`:1173-1174`）。
- `:1241-1330` DeviceInfo：统一 header（`:1254`）、面板 token、标签宽 290、返回（`:1264`）。
- `:1369-1470` Packages：统一 header（`:1392`）、计数 y=74、列表 y=100、行宽 300、返回统一（`:1420`）。
- `:1540-1615` Package：统一 header（`:1554`）、名称框 y=76、状态框 y=244、危险按钮 token、返回统一（`:1565`）。
- `:1643-1680` Setting：统一 header（`:1661`）、标题/ns/值/状态/按钮重排（y=74/98/122/198/278）、返回统一（`:1673`）。
- `:1930-1960` AuthPrompt：统一 header（`:1942`）、名称 y=74（`DOTS` 高 24，`:1943-1945`）、指纹 y=102、按钮 210×52 y=396。
- `:2117-2150` NamePad：`make_overlay` 复用、标题/输入/网格/底行重排（y=44/70/118/330）、字体 token。
- `:2292-2345` Files：统一 header（`:2315`）、TF/进度/状态/按钮重排（y=74/120/140/164/252/308）、返回统一（`:2337`）；评审修复加 `files_tf_lbl` `DOTS` + 高 40（`:2317-2318`）。
- `:2400-2455` PushList：统一 header（`:2413`）、副标题 y=74 宽 320、列表 y=110 高 246、返回统一（`:2452`）。
- `:2528-2543` Shell 状态颜色 token 化（含评审修复：非零/未知退出码改 `COL_WARN`，`:2542`）。
- `:2560-2606` Shell：统一 header（`:2572`）、设备名 `DOTS` 高 24（`:2574-2575`）、输出/预设行/状态/返回重排（`:2605`）、等宽字体 token。
- `:2616-2666` `draw_qr_payload`：`kQrTargetPx=205`（`:209`）、`kQrY=74`（`:212`）；`:2668-2725` `update_pair_screen`（密码标签 y=282，`:2693`）；`:2728-2760` `show_pair`（QR 205 `:2736-2737`、密码 y=282 `:2738`、状态框 300×34 y=304 `:2739-2740`、按钮行 y=342、返回 y=396 `:2752`）。
- `:2764-2773` 字体初始化删除 `title_font`（`lv_font_montserrat_26`），保留 14/16/20/16 等宽。

## 6. 验证结果（软件/构建）

- 主机测试：`ctest` 6/6 全绿（`protocol/crypto/connection/pairing/actions/sync`）。
- 固件构建：`BUILD_EXIT=0`、`SIZE_EXIT=0`，编译警告 0 条（`grep -c "warning:" /tmp/cad-build.log` = 0），未 fullclean，同一时间仅一个编译。
- `idf.py size`（评审修复后最终版）：
  - `esp32_adb_host.bin` `0x1e8020`（2,000,928 B，分区余 52%）；
  - Flash Code 1,385,022 B，Flash Data 480,376 B，DIRAM 210,159 / 341,760 B（61.49%，余 131,601 B），IRAM 16,384 / 16,384 B（100%）。
  - 相对 M4d 基线（`0x1f0400` / Flash Code 1,386,002 / Flash Data 513,148 / DIRAM 210,199）bin 减少 32,864 B，Flash Data 减少 32,772 B（与移除 26px 字体 bitmap 一致），DIRAM 减少 40 B；相对 M4e 首版（`0x1e7fa0`）评审修复增加 128 B（Shell 颜色分支与 4 处 `DOTS`/高度设置）。
- 静态审计：
  - `grep -n "lv_anim\|LV_ANIM_ON" firmware/components/ui/ui.cpp` 无输出（退出码 1）。
  - 所有 `make_button` 调用点宽高均 ≥48（最小为 NamePad 按键 50×48，高度最小 48；返回统一 210×52）。
  - 逐屏弦宽与径向余量核算见第 4 节；无控件超出圆屏、无 <48×48 触控目标。

## 7. 诚实边界

- **无真机板子/手机，无截图**：以上仅为软件实现、代码/几何审计、主机测试与固件构建验证；圆屏实际显示效果、字体回退渲染、触摸命中手感、长文本换行、二维码实际扫描距离均**未上板验证**。
- 视觉结论只能靠构建与代码审计，不能据此宣称真机视觉通过；接板后需按第 8 节实拍核对。
- 统一标题 `header` 顶角径向余量约 6.5px（水平弦宽校验通过，但在 8px 边距口径下偏紧）；若真机圆角遮罩比几何圆更小，可能出现标题贴近边缘，接板时实拍核对。
- 配对二维码：`kQrTargetPx=205`、payload 恒为 Version 4（41 格含 quiet zone）、实际画布 205px、单模块 5px；真机扫码距离与成功率未验证（修复后已回到 M4e 之前 240 目标时的实际 205px 尺寸）。
- 长文本：`dev_name`/`auth_name`/`act_dev_lbl`/`shell_dev_lbl` 改为单行 `DOTS`，超长设备名会被省略；`files_tf_lbl` 限高 40px（约两行）超出省略——被省略的内容无法在界面内查看（只影响超长 mDNS 名称/极长 TF 错误文案）。Keypad 设置值输入最多 64 位数字，长输入在 340px 宽标签内换行后仍可能与键盘网格视觉重叠（沿用原行为，未改输入逻辑）。
- 确认弹层改用 `make_text_box` 临时增加 1 个容器节点（仅弹层存在期间），且点击消息区不再穿透关闭弹层；常驻页面与列表槽位节点数未增加。
- `CONFIG_LV_FONT_MONTSERRAT_26=y` 仍留在 `sdkconfig.defaults`，仅靠链接 GC 省 Flash，未清理；各屏坐标没有编译期约束，`static_assert` 只校验常量自洽。
- Shell 状态：无 `shell_v2` 的设备无法获得退出码，完成状态显示「完成（退出码未知）」并以 `COL_WARN` 着色。

## 8. 接板核对清单

1. 逐屏实拍 480×480 圆屏：确认标题、返回按钮、列表卡片、按钮行、键盘行不贴圆角/不被裁切；重点看 List 卡片滚动、Pair QR（205px）与底部密码/状态/按钮、NamePad 7 列键盘、Keypad 数字键、Files/Packages/PushList 列表滚动、统一标题顶角是否贴边。
2. 核对标题/返回一致性：Device/Actions/DeviceInfo/Packages/Package/Setting/Files/PushList/Pair/AuthPrompt（及 Shell）标题 y 与返回 y=396 的视觉位置。
3. 触摸命中：逐个点按返回、列表行、快捷操作按钮、配对页三按钮、授权页按钮、确认弹层、数字键盘、字符键盘、Files 四个按钮；确认 ≥48×48 区域手感与不误触。
4. 字号与换行：确认 14/16/20 三档可读，中文回退（SimSun 16）与 Montserrat 混排无截断；长设备名在 Device/Actions/Shell 上单行省略不压住副标题；TF 长错误文案在 Files 页最多两行并省略、不盖住进度条；长设置值/Shell 输出在滚动容器内正常换行滚动。
5. 动效与性能：确认列表滚动、进度条、Shell 自动滚底无动画卡顿；观察 64KB LVGL 堆余量与多屏切换无内存增长。
6. 状态色：核对成功绿、警告橙、错误红、次要灰在真机上的对比度与一致性；特别核对 Shell 命令 `exit=1` 与非 `shell_v2` 设备的「退出码未知」显示为橙色而非绿色。
7. QR 扫描：核对 Pair 页 205px（Version 4，单模块 5px）画布在手机相机下的识别距离与成功率；记录实际表现。

## 9. 独立只读评审与修复记录

评审对象 `25790a9..HEAD`（两个提交），结论 `CHANGES REQUIRED`（P0 0 / P1 3 / P2 3 / P3 2），九项发现全部主控逐条核实后处置：

| 编号 | 发现 | 核实结论 | 处置 |
|---|---|---|---|
| P1-1 | 本文档多处行号/审计表字号档/基线 commit 与源码不符；QR 像素应为 164px 非 180px | 属实（`files_status_color` 在 `:262`、`FONT_MONO` 在 `:85`、`make_screen` 在 `:311`、Shell 颜色块 `:2528-2541`、`kQrTargetPx/kQrY` 在 `:209-212`；List/Package 不含 `FONT_SMALL`；payload 51 字节 → Version 4，41 格，190/41=4 → 164px） | 已按实测算术与行号全面校正本文档与第 4/5 节 |
| P1-2 | 本文档第 7 节漏记 TF 标签折行与 Device 长名重叠风险 | 属实（原只写在仓库外报告） | 已补入（并经 P2-3 修复改为 `DOTS` 截断），第 7/8 节同步说明 |
| P1-3 | Shell 非零退出码与退出码未知显示 `COL_SUCCESS` 绿 | 属实（`app_state.cpp` 的 `ShellStatus::failed` 仅取 `!shell.error.empty()`，Package/Setting 对未知退出码用 `COL_WARN`） | 已修 `ui.cpp:2542`：仅 `exit_known && exit_code==0` 用 `COL_SUCCESS`，其余完成态用 `COL_WARN` |
| P2-1 | `kQrTargetPx=190` 整除断崖实际 164px、下方空 30px；建议 205 保住 scale=5 | 属实（240 → scale 5 → 205px；190 → scale 4 → 164px） | 已改 `kQrTargetPx=205`，重排密码 y=282、状态框 300×34 y=304、按钮行 y=342、返回 y=396，核对弦宽均通过 |
| P2-2 | 安全边距模型混用水平弦宽与径向距离；双列按钮应按组合跨度核算 | 属实（双列 304/274 均仍在安全区，结论不变） | 已在第 2 节说明径向口径，第 4 节按组合跨度核算 |
| P2-3 | `dev_name`/`act_dev_lbl`/`shell_dev_lbl`/`files_tf_lbl` 长文本折行压住下方控件 | 属实 | 已改 4 处 label 为 `LV_LABEL_LONG_MODE_DOTS` + 固定高度（24/24/24/40） |
| P3-1 | NamePad 底行与 Actions 卡片 4–5px 左偏 | 属实，不影响圆屏边界 | 未改（既有布局，保持改动面小），记录于第 4 节 |
| P3-2 | `sdkconfig.defaults` 残留 `MONTSERRAT_26`；几何 `static_assert` 只校验常量自洽 | 属实 | 未改（配置与字幕清理留后续），记录于第 7 节 |

评审「假设置疑」5 条均已在代码与本文档中核对采纳（径向边距、QR 像素实算、`static_assert` 覆盖范围、Shell 状态语义、Confirm 消息区点击穿透变化）。
