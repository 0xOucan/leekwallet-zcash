# The ESP32-P4 board's camera stack (Espressif's esp_video: MIPI-CSI, the
# ISP and the OV5647 driver), fetched by the component manager. Only the P4
# build adds this directory (top-level CMakeLists.txt, LEEK_P4), so no
# PlatformIO build ever resolves it.
idf_component_register(REQUIRES esp_video)
