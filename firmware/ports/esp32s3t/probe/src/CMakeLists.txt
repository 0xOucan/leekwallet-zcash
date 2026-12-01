set(D ${CMAKE_CURRENT_LIST_DIR}/../../drivers)
set(RP ${CMAKE_CURRENT_LIST_DIR}/../../../rp2350/drivers)
idf_component_register(
    SRCS probe.c ${D}/s3t-i2c.c ${D}/st7796-idf.c ${D}/touch-ft6336-idf.c
    INCLUDE_DIRS . ${D} ${RP}
    REQUIRES esp_driver_i2c esp_driver_spi esp_driver_gpio esp_driver_ledc)
