include(${CMAKE_CURRENT_LIST_DIR}/../../../../cmake/SupLanSources.cmake)
set(sdk_src "${SUPLA_DEVICE_ROOT_DIR}/src")
idf_component_register(
  SRCS button.cpp pairing.cpp
    "${sdk_src}/supla/crypto.cpp"
    "${sdk_src}/supla/sha256.cpp"
    ${SUPLAN_CORE_SRCS}
  INCLUDE_DIRS "${sdk_src}"
  PRIV_REQUIRES esp_driver_gpio esp_driver_rmt esp_driver_uart esp_driver_usb_serial_jtag
                esp_event esp_netif
                esp_timer esp_wifi mbedtls nvs_flash)
target_compile_definitions(${COMPONENT_LIB} PRIVATE
  SUPLA_DEVICE SUPLA_DEVICE_ESP32 SUPLA_DISABLE_LOGS)
if(SUPLAN_ESPNOW_FAULT_INJECTION)
  target_compile_definitions(${COMPONENT_LIB} PRIVATE SUPLAN_ESPNOW_FAULT_INJECTION)
endif()
