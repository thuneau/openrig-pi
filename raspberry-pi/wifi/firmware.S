    .section .rodata.wifi
    .balign 8
    .global rig_wifi_firmware
rig_wifi_firmware:
    .incbin "wifi/build/firmware.bin"
