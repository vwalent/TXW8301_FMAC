# Changelog

English | [简体中文](CHANGELOG.zh.md)

This changelog covers the FMAC SDK. The SDK can build firmware for SDIO, USB,
and UART interfaces; the SPI and SDIO interfaces use the same firmware.

## 2026-07-24 — SVN revision 43933

1. Fixed frequency switching support in relay mode.
2. Improved FMAC interface efficiency.
3. Fixed a potential wake-up failure when using IOB as the wake-up GPIO.
4. Added `sysfcg` parameters to support multiple custom parameter regions.
5. Added support for scan mode 2.
6. Added reporting information for abnormal restarts.
7. Reduced FMAC firmware startup time on modules without attached flash.
8. Set `tx_mcs_min=2` for 1 MHz operation to avoid requiring an MTU change.

## 2026-04-24 — SVN revision 42011

1. Added network bridge and transparent serial transmission support to the WNB project.
2. Added `AT+SET_WMM` support to the WNB project to facilitate testing the effects of different EDCA parameters. Settings made on the AP can be synchronized to the STA.
3. Added error checking when setting a 900PNR module to 866 MHz.
4. Added 32-bit address access for SPI NOR flash.
5. Added support for changing the dual-antenna control pins.
6. Fixed abnormal routing table information.
7. Fixed an issue where OTA required two attempts to succeed.

## 2026-03-05 — SVN revision 40938

1. In AP mode, multicast packets are converted to unicast when only one STA is connected.
2. During WNB project initialization, DHCPD starts only in AP mode, avoiding an HDCPD conflict when connected to a router.
3. Fixed the RSSI indicator not lighting during connection in the WNB project.
4. Fixed a communication failure caused by network changes conflicting with the original route.
5. Added support for FMAC AP and STA modes to enter sleep simultaneously.
6. Fixed SDK and application version values remaining unchanged through the host driver interface after modifying the SDK during secondary development.

## 2026-01-06 — SVN revision 39777

1. Added frequency-setting validation based on the module type.
2. Fixed the transmit power being incorrect briefly after `rf-reboot`.
3. Changed invalid frequency handling to run `rf-reboot` immediately, preventing disconnection.
