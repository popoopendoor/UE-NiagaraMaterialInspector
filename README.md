# UE-NiagaraMaterialInspector

[![Unreal Engine](https://img.shields.io/badge/Unreal%20Engine-5.3%20%7C%205.6%20%7C%205.7-blue)](https://www.unrealengine.com/)
[![Platform](https://img.shields.io/badge/Platform-Win64-lightgrey)]()
[![License](https://img.shields.io/badge/License-MIT-green)](LICENSE)

![UE-NiagaraMaterialInspector Cover](Resources/Cover.png)

一个用于 **Unreal Engine 5（Win64 编辑器）** 的 **Niagara 粒子内嵌材质实例参数调节插件**。

在 Niagara 粒子编辑器中选中渲染器时，无需双击打开材质实例编辑器，点击材质槽位右侧的 **`MI`** 按钮即可直接在 Niagara 面板中展开与 UE 原生材质实例编辑器一致的参数分组，实时调整参数并立即在视口预览效果。

---

## 核心特性

- **支持 4 种常用 Niagara 渲染器**：
  - `Sprite Renderer`（`Material`）
  - `Ribbon Renderer`（`Material`）
  - `Decal Renderer`（`Material`）
  - `Mesh Renderer`（`OverrideMaterials` 数组的每个材质槽位均可独立展开）
- **100% UE 原生材质实例参数 UI**：
  - 直接基于官方 `UMaterialEditorInstanceConstant` 与 `FMaterialPropertyHelpers`，将材质分组与参数作为原生 `IDetailGroup` / `IDetailPropertyRow` 注入 Niagara Stack。
  - 原生支持 Scalar（含 Slider Min/Max）、Vector（原生拾色器 + 可展开 R/G/B/A 通道及自定义通道名）、Texture（含缩略图与 VT 采样过滤）、Static Switch、覆写勾选与未覆写置灰、重置为父级默认值、Ctrl+Z / Ctrl+Y 撤销重做。
  - 每个参数为 Niagara 虚拟化列表中的独立原生行，支持流畅滚轮滚动以及 Niagara 顶部自带搜索框过滤。
- **懒加载与展开状态持久化**：
  - 默认收起，未展开时不创建任何参数对象与控件，零额外开销。
  - 按 `(粒子资产 + 渲染器 MergeId + 材质槽位索引)` 记录展开状态到本地 `GEditorPerProjectIni`，再次选中或重新打开粒子时自动保持展开，**不会标脏 Niagara 资产**。
- **保存粒子时自动同步保存未保存的材质**：
  - 保存 Niagara System（`NS`）或 Niagara Emitter（`NE`）时，会自动检测并保存该粒子下所有渲染器（Sprite / Ribbon / Decal / Mesh 及其覆写槽位等）与暴露参数中仍处于未保存（Dirty）状态的材质及材质实例资产。
  - 展开状态下材质行右侧仍保留 `Save*` 按钮，支持单独保存某个材质实例；Cooking、命令行任务及引擎自动备份（AutoSave）不会触发连带保存。

---

## 环境要求

- **预编译包直接支持（官方 Epic Launcher Win64 Editor）**：
  - `UE 5.3.x`（通用 5.3.0 ~ 5.3.2）
  - `UE 5.6.x`（通用 5.6.0 ~ 5.6.1）
  - `UE 5.7.x`（通用 5.7.0 ~ 5.7.4）
- **其他 UE5 版本（如 5.4 / 5.5 / 源码版引擎）**：同一份 C++ 源码直接兼容，拉源码用 `RunUAT BuildPlugin` 或工程编译即可。

---

## 安装方式

### 方式一：直接使用预编译包（推荐蓝图项目）
1. 前往 [Releases](https://github.com/popoopendoor/UE-NiagaraMaterialInspector/releases) 按你的引擎版本下载对应压缩包：
   - `NiagaraMaterialInspector-UE5.3.x-Win64-v1.1.0.zip`
   - `NiagaraMaterialInspector-UE5.6.x-Win64-v1.1.0.zip`
   - `NiagaraMaterialInspector-UE5.7.x-Win64-v1.1.0.zip`
2. 解压到项目 `Plugins/` 目录下，确保路径结构为：
   ```text
   <YourProject>/Plugins/NiagaraMaterialInspector/NiagaraMaterialInspector.uplugin
   ```
3. 启动 Unreal Editor 即可自动启用插件。

### 方式二：从源码编译（C++ 项目或其他 UE5 版本）
1. 将本仓库克隆到项目插件目录：
   ```bash
   git clone https://github.com/popoopendoor/UE-NiagaraMaterialInspector.git Plugins/NiagaraMaterialInspector
   ```
2. 重新生成工程文件并编译，或使用 UE 自带的 `RunUAT BuildPlugin` 编译：
   ```powershell
   & "<UE_DIR>\Engine\Build\BatchFiles\RunUAT.bat" BuildPlugin `
     -Plugin="<ProjectDir>\Plugins\NiagaraMaterialInspector\NiagaraMaterialInspector.uplugin" `
     -Package="<OutputDir>" -TargetPlatforms=Win64 -Rocket
   ```

---

## 使用方法

1. 打开任意 Niagara System 资产并选中 `Sprite` / `Ribbon` / `Mesh` / `Decal` 渲染器。
2. 确保渲染器材质槽位引用的是材质实例（`MaterialInstanceConstant`）。
3. 点击材质行右侧的 **`MI`** 按钮展开或收起原生参数列表；修改参数后 Niagara 预览视口会实时更新。保存当前 Niagara 粒子（`Ctrl+S`）时会自动一并保存粒子中所有未保存的材质，也可点击材质行右侧 **`Save*`** 单独保存。

---

## 许可证

本项目采用 [MIT License](LICENSE) 开源。
