# TXW8301 FMAC SDK

English | [简体中文](README.zh.md)

This repository contains the Taixin Semiconductor FMAC SDK source and project files for the TXW4002A CK803 target. The repository name follows the TXW8301 FMAC product line; the checked-in CDK project and chip configuration identify the target as `txw4002a`.

## Release information

- Version: `v2.4.1.5-47054`
- SDK version: `2.4.1`
- Project type: FMAC (`PROJECT_TYPE = 5`)
- Source revision: SVN `47054`
- Application version: `0`

Release history: [English changelog](CHANGELOG.md) | [简体中文更新日志](CHANGELOG.zh.md)

## Development environment

This SDK is intended to be opened and built with XuanTie CDK on Windows. Open [`project/txw4002a.cdkproj`](project/txw4002a.cdkproj) in CDK and select the available `Debug` configuration.

The project includes the FMAC application sources, SDK libraries, compiler support, and packaging utilities. Generated `Obj`, `Lst`, firmware images, and temporary files are excluded by [`.gitignore`](.gitignore).

No firmware build is claimed by this source release until a CDK build is run on a configured Windows toolchain.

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
