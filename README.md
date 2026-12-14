# cos-face-presets

协同学院为《激战2》Windows x64 客户端开发的 Nexus 插件。

- [使用说明](nexus-addon/CoSFacePresets/README.md)
- [正式版下载](https://github.com/bruceli0305/cos-face-presets/releases)

## 从源码构建

当前源码版本为 **v0.6.10**。构建需要 Visual Studio 的 v145 x64 C++ 工具链、Windows SDK 和 PowerShell。从仓库根目录运行：

    ./nexus-addon/CoSFacePresets/build.ps1 -Test

DLL 和第三方许可说明生成在 nexus-addon/CoSFacePresets/build/。脚本会获取固定版本的 Nexus API 头文件和许可，Dear ImGui 1.80 源码及其 MIT 许可已随仓库提供。

仓库内含协同学院插件登录助手，以及本插件编译所需的共享字体、显示设置和截图组件。原生回归使用合成外观样本。
