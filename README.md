# TXW8301 FMAC SDK

English | [简体中文](README.zh.md)

This repository contains the Taixin Semiconductor FMAC SDK source and project files for the TXW4002A CK803 target. The repository name follows the TXW8301 FMAC product line; the checked-in CDK project and chip configuration identify the target as `txw4002a`.

## Releases

Versioned SDK source snapshots and bilingual release notes are published on
[GitHub Releases](https://github.com/Taixin-Semiconductor/TXW8301_FMAC/releases).
Use the immutable annotated tag, rather than this README, as the release
identity. Tags follow the format `TXW8301_FMAC-v<version>-<source-revision>`.

- [Latest release](https://github.com/Taixin-Semiconductor/TXW8301_FMAC/releases/latest)
- [All releases](https://github.com/Taixin-Semiconductor/TXW8301_FMAC/releases)
- Release history: [English changelog](CHANGELOG.md) | [简体中文更新日志](CHANGELOG.zh.md)

The FMAC project uses `PROJECT_TYPE = 5`. The checked-out SDK, application, and
source versions are defined by [`sdk/include/version.h`](sdk/include/version.h),
[`sdk/include/app_version.h`](sdk/include/app_version.h),
[`sdk/include/svn_version.h`](sdk/include/svn_version.h), and the corresponding
release tag. They are intentionally not duplicated in this README.

## Development environment

This SDK is intended to be opened and built with XuanTie CDK on Windows. Open [`project/txw4002a.cdkproj`](project/txw4002a.cdkproj) in CDK and select the available `Debug` configuration.

The project includes the FMAC application sources, SDK libraries, compiler support, and packaging utilities. Generated `Obj`, `Lst`, firmware images, and temporary files are excluded by [`.gitignore`](.gitignore).

Repository contents alone do not prove a successful firmware build. Run a CDK build on a configured Windows toolchain to validate the checked-out SDK.

## Repository layout

- `project/` — FMAC application, CDK project, configuration, and packaging scripts
- `sdk/` — chip SDK headers, drivers, middleware, and libraries
- `libs/` — prebuilt SDK libraries
- `csky/` — C-SKY core support and runtime components

## Production use

Review and replace demonstration credentials, private keys, certificates, and device-specific settings before shipping a product.

## Links

- [Taixin Semiconductor product website](https://taixin-semi.com)
- [XuanTie CDK and CDS development tools](https://www.xrvm.cn/soft-tools/tools/CDK)

## License

Copyright 2026 Taixin Semiconductor.

Licensed under the [Apache License 2.0](LICENSE). Third-party components retain their respective copyright and license notices.
