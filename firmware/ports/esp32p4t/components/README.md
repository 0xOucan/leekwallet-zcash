# P4-only ESP-IDF components

Added to the build only for the ESP32-P4 (`-DLEEK_P4=1`, top-level
`CMakeLists.txt`).

- `p4-video`: pulls Espressif's `esp_video` (MIPI-CSI, ISP, OV5647) from the
  component manager. Its lock file is `firmware/dependencies.p4.lock`.

The `esp_video` version must match ESP-IDF. Waveshare's demo pins 0.8.* for
IDF 5.x, but 0.8 and 1.x predate two IDF 5.5.6 changes, and with them
STREAMON fails:
- the reworked MIPI-CSI driver: "failed to configure format conversion",
  handled from esp_video 2.4.1 (`ESP_VIDEO_CSI_DEVICE_CONV_FORMAT`);
- white balance on P4 rev v3, staged until the next frame: "failed to update
  wbg shadow register", handled from 2.0.0 (`ESP_VIDEO_ISP_DEVICE_ONCE_CONFIG`).
So this board uses esp_video 2.6.x on IDF 5.5.6.
