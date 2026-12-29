# CoS Face Presets

## 登录协同学院

在 Nexus 中安装或更新 `CoSFacePresets.dll`，进入插件设置并点击「登录协同学院」。插件显示设备短码后，点击「打开授权网页」可直接核对短码和账号。同意后返回游戏，插件会自动完成登录。也可以复制短码，在其他浏览器访问 `gw2.org.cn/oauth/consent` 后手动输入。统一登录程序随 DLL 分发并按需启动。

登录用于读取会员昵称和 UID，以及在你点击「一键分享」时公开发布易容作品。已有旧版登录的用户首次分享需要在浏览器确认发布授权。可以在「个人中心 → 账号与安全 → 插件设备」取消这台电脑的授权。导入、复制码和导出 TXT 无需登录。

开发者运行 `./build.ps1 -Test` 可生成并检查 `build/CoSFacePresets.dll`。

## 导入与导出

在 Nexus 中加载 **CoS Face Presets** 后，打开化妆师预览。插件会在游戏原有操作按钮左侧显示 **Import** 和 **Export**。

从 v0.6.3 起，插件默认英文。在 Nexus 的 CoS Face Presets 配置页，通过 **Interface language** 选择 **English** 或 **Simplified Chinese**。插件会保存选择，下次加载时恢复。

Starting with v0.6.3, the addon defaults to English. Open the CoS Face Presets settings in Nexus and choose **English** or **Simplified Chinese** under **Interface language**. The preference is restored when the addon loads.

v0.6.3 uses Nexus signature `0x903C01A2`. When upgrading from v0.6.2 or earlier, close the game and replace the installed DLL. Nexus treats the previous signature as a separate addon.

- 点击 **导出** 后，弹窗默认展示当前预览的完整分享码。也可以在下拉菜单里选择 **角色原始**。
- 点击 **复制码** 将分享码放到剪贴板。点击 **导出 TXT** 将分享码保存到插件目录下的 `exports` 文件夹，弹窗会显示保存路径。

分享码对应打开导出弹窗时读取的外观。v0.6.4 起，插件不再按 EXE 指纹限制客户端。可用性取决于游戏当前外观预览窗口、数据布局和导入调用是否仍能识别。

## v0.6.14 在外观检查中导出捏脸码

升级前完全退出游戏，替换 `addons/CoSFacePresets.dll`，重启后确认 Nexus 中的版本为 **0.6.14**。插件通过 Nexus 的 MinHook 接口监听外观检查窗口接收角色的时机，禁用运行中热卸载。在外观检查窗口中，插件只读取展示角色的外观，不调用导入或分享功能。

选中玩家，右键头像打开 **外观检查**，或选中后输入 `/inspect`。等人物显示后，点击标题栏右侧、关闭按钮左边的 **导出捏脸码**，选择 **复制码** 或 **导出 TXT**。标题栏空间不足时，按钮会移到窗口旁边。导出的 CFP1 码可以在同种族的化妆师预览或创建角色界面导入，仍受客户端可用选项限制。

如果按钮没有出现，请保持外观检查窗口打开，在 Nexus 的 **CoS Face Presets** 设置里点击 **复制外观检查捏脸码**。此入口无需定位按钮坐标。下方会提示是否复制成功，或指出窗口、玩家、角色记录、捏脸数据中哪一步无法确认。

游戏可能在人物模型加载完成后清空窗口中的角色引用。插件在窗口接收玩家时临时保留当前窗口的 45 字节外观快照，换人、隐藏或关闭窗口后失效。入口校验失败或 Nexus 无法监听时，仍会尝试读取窗口中尚未释放的实时数据。

插件加载时会从当前客户端定位外观检查窗口，解析角色和捏脸数据的字段位置。相关代码在函数内移动、字段位置改变时，只要特征仍唯一且相互吻合，就能继续读取。解析只在加载时执行。

客户端若更改通用窗口结构、函数实现或 45 字节外观格式，仍可能需要适配。识别失败时，插件不使用旧位置猜测。仅外观检查的定位失效时，化妆师和创建角色仍可独立使用。

只切换场景中的选中目标时，窗口可能仍在展示上一位玩家。请对新目标重新打开外观检查。窗口关闭、展示角色或外观发生变化时，原导出弹窗会关闭。无法核对窗口、角色和外观记录时不提供该角色的码。

此窗口只支持本地导出，不提供导入、截图和一键分享。捏脸码不含角色名、账号、装备皮肤或染料。TXT 文件保存在插件的 `exports` 目录，文件名以 `CoSFacePresets-inspection-` 开头。

Restart the game after replacing the DLL. Select a player and open **Inspect Cosmetics** or type `/inspect`. Click **Export preset** to the left of the close button to copy a CFP1 code or save a TXT file. If the title bar is too narrow, the button moves beside the panel. If the button is missing, keep the panel open and choose **Copy inspected preset** in the addon settings. Reopen Inspect Cosmetics to inspect a different player. This panel only supports local export.

本地验证覆盖两份国际服客户端的离线定位、模拟字段移动、位置冲突和模拟窗口的导出流程。国际服已完成游戏内试用，国服实机效果待验证。核对时可请同一位玩家在化妆师处导出「角色原始」，和外观检查导出的码比较，确认 45 字节是否一致。游戏客户端可能未同步其他玩家的全部滑杆数据。

## v0.6.10 动态定位

国服与美服使用同一份 DLL。加载时从当前客户端的 x64 函数表查找界面和导入特征，按相对引用解析位置。普通地址移动无需更换地址表。若界面结构、函数实现或编译方式改变，仍可能需要更新插件。没有唯一匹配时不回退到旧地址。设置页会提示界面识别失败，导入函数单独失效时仍可导出。导入前再次核对本次加载的函数入口，保留目标客户端的种族和选项校验。

构建并运行原生测试后，可用 `build/CoSFacePresetsTests.exe --image "路径/Gw2-64.exe"` 只读映射本地客户端，不启动游戏。对照历史夹具时用 `--baseline` 代替 `--image`，额外逐项检查全部地址。离线检查不能验证实际按钮位置、导入后的模型刷新或创建角色流程。

2026-12-14 美服旧版安装文件与新版游戏文件通过离线验证。国服已有界面和分享码夹具通过，新版国服 EXE 和两服游戏内操作待验证。

## 国服客户端适配历史

同一份 DLL 支持已核对的国服和外服客户端，按原生函数绑定自动选择地址，无需手动切换地区。化妆师预览、创建角色、按钮位置及分享截图区域均使用对应客户端的地址；分享码继续使用 CFP1 格式。导入仍须通过对应函数入口校验、种族和选项检查。

2026-11-24 本地构建和原生测试通过，读取、窗口关闭/失效、创建角色、按钮和截图区域的夹具分别覆盖国服与外服。只读验证使用 `CoSFacePresetsTests.exe --live <PID> <image-base>`；工具只申请查询和读取权限，不执行导入。国服实进程只读验证已识别 `CLIENT=CN`，化妆师与创建角色导入函数均为 `bound`。打开化妆师后返回 `READY editor=makeover bytes=45 differingFields=0`，控件、导入函数、按钮位置和截图区域均为 `bound`，当前预览与角色原始外观一致。国服游戏内实际导入、模型刷新及创建流程仍须实机确认。

v0.6.5 修复重启游戏后按钮不显示：实测国服界面注册表有 38,230 个槽位，超过原来的 32,768 上限。读取上限调整为 262,144（地址表最多 2 MiB），继续拒绝空表及超限表。双地区回归覆盖大表末尾的预览句柄、关闭窗口和异常大小；同一国服实进程只读复测恢复 `READY`，控件、导入函数、按钮位置及截图区域均为 `bound`。修复 DLL 已替换到国服 addons；替换后实际加载与按钮显示仍待确认。

## v0.6.7 国服分享码导入修复

2026-11-26 用户反馈的国服分享码长度及 CRC32 正常，但脸型变体字节（索引 13）为 `0x51`。插件此前将所有大于 15 的值判为无效。本地国服和外服客户端的该字段校验均将变体左移 60 位构造键，只保留低四位；`0x51` 与变体 `1` 使用相同的键。v0.6.7 取消对该字段的提前拒绝，仍由游戏完整校验外观和选项可用性。其他字段的已有保护继续生效，45 字节和原 CFP1 码原样保留。

原生回归使用具有相同变体字节的合成样本，覆盖解码、提前检查、导入计划、逐字节往返及游戏校验失败时继续拒绝。两服客户端仅完成本地函数逻辑核对，修复版在欧服的实际导入和模型效果仍待实机确认。

## v0.6.8 全插件与两服复查

删除剩余的插件变体字节范围限制，将选项可用性统一交给目标客户端的完整校验；创建角色部分导入也沿用同一规则。增加读取端原始/预览性别检查。公开源码的回归使用两组合成分享码，覆盖两套地址和四个变体字段的全部字节值。两服地区可用标记不同，不能保证所有外观选项跨服互通。

## v0.6.9 不可用选项提示与部分导入

整套外观未通过游戏校验时，插件在当前种族和性别下计算兼容方案。弹窗逐项显示「分享码值 → 保留的当前预览值」；脸型和其他关联预设连同变体整组处理，颜色及其他独立选项按目标客户端的单字段校验处理。能够确认的脸型使用明确名称，其余预设、颜色及外观选项使用稳定编号，不猜测未经核对的游戏名称。

首次点击「确定」只展示方案，不写入被拒绝的整套外观。确认详情后点击「仅导入可用项」，才会应用整套通过游戏校验的兼容方案。原分享码保持不变，最终应用外观仍通过游戏自己的确认流程完成。如果没有可导入的变更，弹窗保留可核验的详情并只提供取消；没有安全组合时停止导入。

失败可能涉及地区可用性、易容包限制或预设组合，原生校验返回值不能证明具体原因，因此提示不将所有失败归为地区差异。部分导入要求先在游戏里选择分享码对应的性别，不混用不同种族或性别的预设 ID。创建角色仍使用普通选项校验，化妆师使用易容选项校验；确认时重新检查窗口和完整预览，预览变化后要求重新核对。

本地测试覆盖不可用脸型、颜色与独立选项同时出现、支持的颜色/滑杆保留、预设关联、易容与创建模式差异、全部舍弃、原码不变以及种族/性别和当前预览校验。真实两服提示与部分导入效果仍待实机验收。

## 一键分享 / One-click sharing

登录协同学院后，在化妆师的 **当前预览** 导出中点击 **一键分享**。插件自动截取完整预览、上半部和特写三张图，公开发布到外观设计站。标题按账号生成，如「艾琳的分享1」。发布成功后可以复制作品链接。

Sign in to CoS, open **Export** for the **Current preview** at an Aesthetician, and select **Share now**. The plugin publishes three images of the current preview to the public gallery. You can copy the work link after publication. Existing accounts may need to approve the new sharing permission in the browser once.

## 创建角色 / Character creation

从 v0.5.2 起，在创建新角色的外观编辑步骤，**导入**和**导出**位于游戏继续按钮上方。可以复制当前角色草稿的分享码或导出 TXT，也可以导入化妆师分享码。插件会核对种族和创建阶段可用的选项。核对预览后，通过游戏原有流程完成创建。

Starting with v0.5.2, **Import** and **Export** appear above the game's continue button on the appearance step of character creation. Copy the current draft's share code or save it as TXT. You can also import Aesthetician codes. Imported appearance options must match the draft's race and pass the game's creation validation.

从 v0.5.3 起，如果同种族同预览性别的分享码含「百变易容包」专属选项，点击 **确定** 后会显示将保留的颜色项和关联预设组数量。再点击 **仅导入可用项** 才会更新预览，受限的选项沿用当前草稿。部分导入前请先在创建流程中选中分享码对应的性别。原分享码仍可在化妆师处完整导入。

Starting with v0.5.3, if a code for the draft's race and sex includes Total Makeover Kit options, **Confirm** shows how many color choices and related preset groups will keep their current values. Select **Import available options only** to apply the reviewed preview. For a partial import, first select the preset's sex in character creation. The original code can still be imported in full at an Aesthetician.

## 导入预览

点击 **导入**，在多行文本框中粘贴分享码并点击 **确定**。文本框会折行展示完整分享码。导入先检查分享码格式、校验和及角色种族。种族不同或预览中途关闭时，导入停止。

默认导入同种族分享码的 45 字节外观数据，包含性别、滑杆和预设。插件先使用客户端的外观校验函数检查完整组合。选中 **保留当前预览的性别** 时，跨性别分享码只应用已核验的眼睛前两根滑杆。特殊脸型、体型和颜色可能需要「百变易容包」（Total Makeover Kit）。当完整外观通过易容预览校验、但超出普通创建选项时，插件会提示易容包。

在化妆师处，导入会更新预览模型和控件。要保留外观，由玩家在游戏里确认应用。关闭化妆师预览可丢弃调整。

## 更新插件 / Updating

从 v0.5.1 起，Nexus 会通过 [GitHub Releases](https://github.com/bruceli0305/cos-face-presets/releases) 检查更新。也可以在 Nexus 的插件页面手动检查。v0.5.0 及更早版本需要先退出游戏，用 Releases 中的 `CoSFacePresets.dll` 替换 `addons` 下的同名文件。导出的 TXT 保存在插件数据目录。

Starting with v0.5.1, Nexus checks GitHub Releases for updates. You can also check from the Nexus Addons page. To upgrade from v0.5.0 or earlier, close the game and replace `CoSFacePresets.dll` in the game's `addons` folder. Exported TXT files are stored separately in the addon's data folder.

发布时将 DLL 中的版本与 Release 标签保持一致，每个正式 Release 只上传一份独立的 `CoSFacePresets.dll` 附件。

## 本地构建

```powershell
./nexus-addon/CoSFacePresets/build.ps1 -Test
```

输出为 `build/CoSFacePresets.dll`、测试宿主和第三方许可。编译使用现有项目固定的 Nexus API 6、Dear ImGui 1.80 和 MSVC x64。DLL 可以从已有 Nexus 安装的本地插件入口载入。

## 分享码

`CFP1-` 后面是无填充 Base64url。解码得到 81 字节，顺序是 32 字节历史兼容字段、45 字节外观数据和 4 字节小端 IEEE CRC32。CRC32 覆盖前 77 字节，用来发现复制损坏。v0.6.4 保持导出格式兼容，导入时允许历史字段不同。角色名、账号、进程地址和窗口编号均不在分享码中。

插件通过界面注册表识别外观窗口和预览对象。导出时核对两次读取和窗口绑定，用来排除关闭后仍留在内存的旧对象。导入前还会核对本次需要调用的原生函数。游戏更新改变这些绑定后，需要适配新的布局或函数。

2026-11-23 外服实测使用与 DLL 相同的读取器。调整眼睛第一根滑杆时，原始数据保持 `140`，预览变为 `0`，其余 44 字节一致。关闭预览后读取器返回无预览，重开后两份 45 字节恢复一致。DLL 加载和卸载通过本地 Nexus 模拟宿主验证。

同日，用户确认 v0.4 的游戏内导入、导出、TXT 导出、同种族跨性别导入，以及客户端重启后的表现均通过实机验证。眼睛前两根滑杆导入后均生效。

v0.5 已实测导出当前预览、关闭并重新打开预览、再导入同种族同预览性别的分享码。只读工具确认预览由与角色原始数据一致变为 10 个字段不同，导入后的 45 字节逐项与分享码一致。

用户随后确认 v0.5 的同种族跨性别完整还原通过实机验证，并确认导入时出现了「百变易容包」提示。

v0.5.2 的创建角色流程已通过本地原生测试，覆盖外观步骤识别、分享码往返、种族校验和易容包选项限制。游戏内按钮布局和预览更新仍待实机验证。

v0.5.3 的部分导入方案已通过本地测试，覆盖多个专属颜色、关联预设、无可用变更和完整外观校验失败。游戏内确认流程仍待实机验证。
