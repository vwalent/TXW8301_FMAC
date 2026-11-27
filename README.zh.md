# TXW8301 FMAC SDK

[English](README.md) | 简体中文

本仓库包含泰芯半导体 FMAC SDK 源码及 TXW4002A CK803 工程文件。仓库名称沿用 TXW8301 FMAC 产品线；已提交的 CDK 工程和芯片配置实际标识目标为 `txw4002a`。

## 版本发布

各版本的 SDK 源码快照及中英文发布说明统一发布在
[GitHub Releases](https://github.com/Taixin-Semiconductor/TXW8301_FMAC/releases)。
发布版本以不可变的附注标签为准，不从本 README 判断。标签格式为
`TXW8301_FMAC-v<版本>-<来源版本>`。

- [最新版本](https://github.com/Taixin-Semiconductor/TXW8301_FMAC/releases/latest)
- [全部版本](https://github.com/Taixin-Semiconductor/TXW8301_FMAC/releases)
- 发布历史：[English changelog](CHANGELOG.md) | [简体中文更新日志](CHANGELOG.zh.md)

FMAC 工程使用 `PROJECT_TYPE = 5`。当前检出代码的 SDK、应用及来源版本由
[`sdk/include/version.h`](sdk/include/version.h)、
[`sdk/include/app_version.h`](sdk/include/app_version.h)、
[`sdk/include/svn_version.h`](sdk/include/svn_version.h) 以及对应的发布标签定义，
本 README 不再重复这些随版本变化的信息。

## 开发环境

本 SDK 适用于 Windows 上的玄铁 CDK。请在 CDK 中打开 [`project/txw4002a.cdkproj`](project/txw4002a.cdkproj)，并选择可用的 `Debug` 配置。

工程包含 FMAC 应用源码、SDK 库、编译器支持和打包工具。生成的 `Obj`、`Lst`、固件镜像及临时文件已由 [`.gitignore`](.gitignore) 排除。

仓库内容本身不能证明固件构建成功。请使用配置完整的 Windows CDK 工具链构建当前检出的 SDK，以完成验证。

## 仓库结构

- `project/` — FMAC 应用、CDK 工程、配置及打包脚本
- `sdk/` — 芯片 SDK 头文件、驱动、中间件及库
- `libs/` — 预编译 SDK 库
- `csky/` — C-SKY 内核支持及运行时组件

## 量产使用

产品量产前，请检查并替换演示凭据、私钥、证书以及设备专用配置。

## 相关链接

- [泰芯半导体产品官网](https://taixin-semi.com)
- [玄铁 CDK 与 CDS 开发工具](https://www.xrvm.cn/soft-tools/tools/CDK)

## 许可证

Copyright 2026 Taixin Semiconductor。

本项目采用 [Apache License 2.0](LICENSE) 许可证。第三方组件保留其各自的版权及许可证声明。
