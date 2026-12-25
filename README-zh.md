# RealMask Source for OBS

[English](README.md) | **简体中文**

本仓库提供 RealMask 核心进程的轻量 OBS 插件，使用 GPL-2.0-or-later 许可证。

这个模块向 OBS 注册一个同步的 `OBS_SOURCE_TYPE_INPUT` 视频源。它会在 `gs_get_device_obj()` 返回的 OBS 当前显卡上打开由 RealMask 核心进程创建的 Direct3D 11 共享纹理，并通过带版本号的命名管道协议与核心进程通信。当命名管道关闭，或者在 400 ms 内没有收到心跳时，插件会改为在本地绘制品牌待机纹理。

插件不包含人脸模型、身份素材、授权台账或商业推理代码。

## 构建

构建插件需要 OBS 33.x 的开发文件，并提供标准的 `OBS::libobs` CMake 目标。推荐走 RealMask 仓库旁的脚本入口：

```powershell
# Windows
powershell -NoProfile -ExecutionPolicy Bypass -File ..\realmask\scripts\build.ps1
```

```bash
# macOS / Ubuntu
../realmask/scripts/build.sh
../realmask/scripts/build.sh --obs-root /Applications/OBS.app   # macOS 示例
../realmask/scripts/build.sh --obs-root /usr                    # Ubuntu PPA 示例
```

本地 SDK / 系统 libobs 已就绪时，也可直接 CMake：

```bash
cmake -S . -B build -DCMAKE_PREFIX_PATH=../.deps/obs-sdk/33.0.3
cmake --build build --config Release
```

只验证协议时，可以不安装 OBS 单独构建并运行测试：

```bash
cmake -S . -B build-tests -DREALMASK_BUILD_PLUGIN=OFF
cmake --build build-tests --config Release
ctest --test-dir build-tests -C Release --output-on-failure
```

命名管道名称固定为 `\\.\pipe\realmask_obs_bridge_v1`，插件源类型 ID 为 `realmask_persona_output`。
