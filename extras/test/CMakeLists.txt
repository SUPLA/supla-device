cmake_minimum_required(VERSION 3.20)

project(supladevice LANGUAGES C CXX)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR})
set(CMAKE_BUILD_TYPE Debug)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

find_program(CCACHE_FOUND ccache)
# set(CMAKE_CXX_INCLUDE_WHAT_YOU_USE include-what-you-use)
if(CCACHE_FOUND)
  set(CMAKE_CXX_COMPILER_LAUNCHER ccache)
  set(CMAKE_C_COMPILER_LAUNCHER ccache)
endif(CCACHE_FOUND)

enable_testing()

# Actual Linux socket/OpenSSL transport, isolated from SDK network doubles.
find_package(OpenSSL REQUIRED)
find_package(Threads REQUIRED)


include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/SuplaDeviceSources.cmake)
include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/SuplaTools.cmake)

mark_as_advanced(
  BUILD_GMOCK
  BUILD_GTEST
)

include(FetchContent)

FetchContent_Declare(
  json
  GIT_REPOSITORY https://github.com/nlohmann/json.git
  GIT_TAG        v3.12.0
  GIT_SHALLOW TRUE
)

FetchContent_Declare(
  googletest
  GIT_REPOSITORY https://github.com/google/googletest.git
  GIT_TAG        v1.17.0
  GIT_SHALLOW TRUE
  )

set(ENABLE_CJSON_TEST OFF CACHE BOOL "" FORCE)
set(ENABLE_CJSON_UTILS OFF CACHE BOOL "" FORCE)
set(ENABLE_TARGET_EXPORT OFF CACHE BOOL "" FORCE)
FetchContent_Declare(
  cjson
  GIT_REPOSITORY https://github.com/DaveGamble/cJSON.git
  GIT_TAG        v1.7.19
  GIT_SHALLOW TRUE
)

FetchContent_MakeAvailable(json googletest cjson)

FetchContent_Declare(mqttc
  GIT_REPOSITORY https://github.com/LiamBindle/MQTT-C.git
  GIT_TAG v1.1.6
  GIT_SHALLOW TRUE)
set(MQTT_C_EXAMPLES OFF CACHE BOOL "Build MQTT-C examples?" FORCE)
FetchContent_MakeAvailable(mqttc)

option(SUPLA_TEST_ENABLE_CURL_HTTP
  "Enable sd4linux HTTP source tests when CURL is available" ON)
option(SUPLA_TEST_REQUIRE_CURL
  "Fail test configuration when CURL is missing" OFF)
option(SUPLA_TEST_ENABLE_HTTP_INTEGRATION
  "Build and register HTTP integration tests requiring TCP loopback" OFF)

find_package(CURL QUIET)
find_package(OpenSSL REQUIRED)
set(SUPLA_TEST_CURL_HTTP_ENABLED OFF)
if(CURL_FOUND AND SUPLA_TEST_ENABLE_CURL_HTTP)
  set(SUPLA_TEST_CURL_HTTP_ENABLED ON)
elseif(SUPLA_TEST_REQUIRE_CURL)
  message(FATAL_ERROR
    "CURL is required for sd4linux HTTP source tests. "
    "Install libcurl development package or disable SUPLA_TEST_REQUIRE_CURL.")
endif()

if(SUPLA_TEST_ENABLE_HTTP_INTEGRATION AND NOT SUPLA_TEST_CURL_HTTP_ENABLED)
  message(FATAL_ERROR
    "HTTP integration tests require CURL and SUPLA_TEST_ENABLE_CURL_HTTP=ON.")
endif()

file(GLOB TEST_SRC CONFIGURE_DEPENDS
  UptimeTests/*.cpp
  ChannelTests/*.cpp
  IoTests/*.cpp
  ElementTests/*.cpp
  LocalActionTests/*.cpp
  SensorTests/*.cpp
  ChannelElementTests/*.cpp
  InternalPinOutputTests/*.cpp
  InputNoiseGuardTests/*.cpp
  InterruptAcToDcIoTests/*.cpp
  BlinkingLedTests/*.cpp
  PinStatusLedTests/*.cpp
  ConditionTests/*.cpp
  RgbwDimmerTests/*.cpp
  ButtonTests/*.cpp
  StorageTests/*.cpp
  SuplaDeviceTests/*.cpp
  CorrectionTests/*.cpp
  ActionTriggerTests/*.cpp
  ElectricityMeterTests/*.cpp
  ToolsTests/*.cpp
  Mqtt/*.cpp
  Html/*.cpp
  HvacTests/*.cpp
  RollerShutterTests/*.cpp
  NotifTests/*.cpp
  RelayTests/*.cpp
  GpmTests/*.cpp
  SwUpdateTests/*.cpp
  ModbusTests/*.cpp
  MCP23008Tests/*.cpp
  SupletTests/*.cpp
  DebugTests/*.cpp
  SpiTests/*.cpp
  SupLanTests/*.cpp
  )
list(APPEND TEST_SRC
  ../porting/linux/suplan_crypto_openssl.cpp
)

file(GLOB SD4LINUX_TEST_SRC CONFIGURE_DEPENDS
  LinuxPortTests/*.cpp
  )

if(NOT SUPLA_TEST_CURL_HTTP_ENABLED)
  list(REMOVE_ITEM SD4LINUX_TEST_SRC
    ${CMAKE_CURRENT_SOURCE_DIR}/LinuxPortTests/sd4linux_http_source_tests.cpp)
endif()

list(APPEND TEST_SRC ../../src/supla-common/proto_check.cpp)
list(APPEND TEST_SRC ../../src/supla/storage/littlefs_config.cpp)
list(APPEND TEST_SRC
  ../esp-idf/supla-interrupt-ac-to-dc-io/interrupt_ac_to_dc_io.cpp
  ../esp-idf/supla-mcp23008/supla_mcp23008.cpp
  ../porting/esp-idf/esp_idf_ota.cpp
  ../esp-idf/supla-spi-driver/esp_spi_driver.cpp
  ../../src/supla/sensor/HC_SR04.cpp)

set_source_files_properties(
  ${CMAKE_CURRENT_SOURCE_DIR}/../esp-idf/supla-mcp23008/supla_mcp23008.cpp
  PROPERTIES COMPILE_OPTIONS "-Wno-unused-parameter")

file(GLOB DOUBLE_SRC CONFIGURE_DEPENDS doubles/*.cpp)
list(FILTER DOUBLE_SRC EXCLUDE REGEX "/crypto_test_hooks.cpp$")
set(ESP_IDF_OTA_DOUBLE_SRC
  ${CMAKE_CURRENT_SOURCE_DIR}/doubles/esp_idf_ota_mock.cpp)
list(REMOVE_ITEM DOUBLE_SRC ${ESP_IDF_OTA_DOUBLE_SRC})
set(ESP_IDF_SPI_DOUBLE_SRC
  ${CMAKE_CURRENT_SOURCE_DIR}/doubles/esp_idf_spi_mock.cpp)
list(REMOVE_ITEM DOUBLE_SRC ${ESP_IDF_SPI_DOUBLE_SRC})

set(SD4LINUX_PORT_SRC
  ../porting/linux/linux_process.cpp
  ../porting/linux/linux_yaml_config.cpp
  ../porting/linux/linux_mqtt_client.cpp
  ../porting/linux/supla/source/mqtt_src.cpp
  ../porting/linux/linux_secure_file.cpp
  ../porting/linux/linux_file_state_logger.cpp
  ../porting/linux/linux_file_storage.cpp
  ../porting/linux/linux_channel_factory.cpp
  ../porting/linux/supla/control/cmd_relay.cpp
  ../porting/linux/supla/control/control_payload.cpp
  ../porting/linux/supla/control/custom_relay.cpp
  ../porting/linux/supla/control/cmd_roller_shutter.cpp
  ../porting/linux/supla/control/custom_hvac.cpp
  ../porting/linux/supla/control/hvac_parsed.cpp
  ../porting/linux/supla/control/hvac_remote.cpp
  ../porting/linux/supla/control/rgbcct_parsed.cpp
  ../porting/linux/supla/control/rgbcct_remote.cpp
  ../porting/linux/supla/control/cmd_valve.cpp
  ../porting/linux/supla/control/action_trigger_parsed.cpp
  ../porting/linux/supla/control/button_parsed.cpp
  ../porting/linux/supla/custom_channel.cpp
  ../porting/linux/supla/linux_command.cpp
  ../porting/linux/supla/parser/json.cpp
  ../porting/linux/supla/parser/parser.cpp
  ../porting/linux/supla/parser/simple.cpp
  ../porting/linux/supla/output/file.cpp
  ../porting/linux/supla/output/mqtt.cpp
  ../porting/linux/supla/payload/json.cpp
  ../porting/linux/supla/payload/simple.cpp
  ../porting/linux/supla/source/cmd.cpp
  ../porting/linux/supla/source/file.cpp
  ../porting/linux/supla/sensor/sensor_parsed.cpp
  ../porting/linux/supla/sensor/binary_parsed.cpp
  ../porting/linux/supla/sensor/container_parsed.cpp
  ../porting/linux/supla/sensor/distance_parsed.cpp
  ../porting/linux/supla/sensor/electricity_meter_parsed.cpp
  ../porting/linux/supla/sensor/general_purpose_measurement_parsed.cpp
  ../porting/linux/supla/sensor/general_purpose_meter_parsed.cpp
  ../porting/linux/supla/sensor/general_purpose_text_parsed.cpp
  ../porting/linux/supla/sensor/humidity_parsed.cpp
  ../porting/linux/supla/sensor/impulse_counter_parsed.cpp
  ../porting/linux/supla/sensor/pressure_parsed.cpp
  ../porting/linux/supla/sensor/rain_parsed.cpp
  ../porting/linux/supla/sensor/thermometer_parsed.cpp
  ../porting/linux/supla/sensor/therm_hygro_meter_parsed.cpp
  ../porting/linux/supla/sensor/weight_parsed.cpp
  ../porting/linux/supla/sensor/wind_parsed.cpp
  ../porting/linux/supla/payload/payload.cpp
  ../porting/linux/supla/output/cmd.cpp
  ../../src/supla/pv/afore.cpp
  ../../src/supla/pv/fronius.cpp
  )

if(SUPLA_TEST_CURL_HTTP_ENABLED)
  list(APPEND SD4LINUX_PORT_SRC ../porting/linux/supla/source/http.cpp)
endif()

add_library(supladevicelib SHARED)
supla_device(supladevicelib)
target_sources(supladevicelib PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/doubles/fill_random_stub.cpp
  ${SUPLA_DEVICE_SRC_DIR}/supla/pv/solaredge.cpp
)

target_include_directories(supladevicelib PUBLIC
  ${SUPLA_DEVICE_SRC_DIR}
  ${CMAKE_CURRENT_SOURCE_DIR}/doubles
)

add_executable(supladevicetests
  ${TEST_SRC}
  ${DOUBLE_SRC}
  ${ESP_IDF_OTA_DOUBLE_SRC}
  ${ESP_IDF_SPI_DOUBLE_SRC}
)

add_executable(sd4linuxtests
  ${SD4LINUX_TEST_SRC}
  ${DOUBLE_SRC}
  ${SD4LINUX_PORT_SRC}
  )

add_executable(arduinoesp8266_client_factory_tests
  ArduinoEspPlatformTests/arduino_esp_client_factory_tests.cpp
  ../../src/supla/network/async_client.cpp
  ../../src/supla/network/client.cpp
  ../../src/supla/network/ip_address.cpp
)
target_include_directories(arduinoesp8266_client_factory_tests BEFORE PRIVATE
  ArduinoEspPlatformTests/fakes
)
target_include_directories(arduinoesp8266_client_factory_tests PRIVATE
  ../../src
)
target_compile_definitions(arduinoesp8266_client_factory_tests PRIVATE
  ARDUINO_ARCH_ESP8266
)
target_link_libraries(arduinoesp8266_client_factory_tests PRIVATE
  gtest
  gtest_main
)

# Exercise the real ESP32 client and TCP abort helper with shared lwIP doubles.
# Exercise the asynchronous ESP32 client and the real abort helper together.
add_executable(esp32_tcp_abort_tests
  ArduinoEsp32PlatformTests/arduino_esp32_tcp_abort_tests.cpp
  ArduinoEsp32PlatformTests/log_indent_tests.cpp
  Esp32TcpAbortTests/esp32_tcp_abort_tests.cpp
  Esp32TcpAbortTests/fake_lwip.c
  ../../src/supla/network/async_client.cpp
  ../../src/supla/network/esp_async_client.cpp
  ../../src/supla/network/client.cpp
  ../../src/supla/network/ip_address.cpp
  ../../src/supla/network/esp32_tcp_abort.cpp
)
target_include_directories(esp32_tcp_abort_tests BEFORE PRIVATE
  Esp32TcpAbortTests/fakes
  ArduinoEsp32PlatformTests/fakes
  ArduinoEspPlatformTests/fakes
)
target_include_directories(esp32_tcp_abort_tests PRIVATE ../../src)
target_compile_definitions(esp32_tcp_abort_tests PRIVATE
  ARDUINO_ARCH_ESP32 LWIP_SOCKET_OFFSET=0)
target_link_libraries(esp32_tcp_abort_tests PRIVATE gtest gtest_main)
foreach(wrapper socket fcntl connect select getsockopt getsockname recv send close)
  target_link_options(esp32_tcp_abort_tests PRIVATE "-Wl,--wrap=${wrapper}")
endforeach()
supla_apply_warnings(esp32_tcp_abort_tests)
add_test(NAME esp32_tcp_abort_tests COMMAND esp32_tcp_abort_tests)

# Compile the real helper against C lwIP doubles in both synchronization modes.
# The ordinary host library still compiles this source as an empty translation
# unit; only these isolated tests impersonate the ESP32 platform.
foreach(core_locking IN ITEMS 0 1)
  foreach(socket_offset IN ITEMS 0 4)
    set(abort_test esp32_tcp_abort_tests_core_locking_${core_locking}_offset_${socket_offset})
    add_executable(${abort_test}
      Esp32TcpAbortTests/esp32_tcp_abort_tests.cpp
      Esp32TcpAbortTests/fake_lwip.c
      ../../src/supla/network/esp32_tcp_abort.cpp
    )
    target_include_directories(${abort_test} BEFORE PRIVATE
      Esp32TcpAbortTests/fakes
      ArduinoEspPlatformTests/fakes
    )
    target_include_directories(${abort_test} PRIVATE ../../src)
    target_compile_definitions(${abort_test} PRIVATE
      ARDUINO_ARCH_ESP32 LWIP_TCPIP_CORE_LOCKING=${core_locking}
      LWIP_SOCKET_OFFSET=${socket_offset})
    target_link_libraries(${abort_test} PRIVATE gtest gtest_main)
    supla_apply_warnings(${abort_test})
    add_test(NAME ${abort_test} COMMAND ${abort_test})
  endforeach()
endforeach()

target_include_directories(supladevicetests BEFORE PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/MCP23008Tests
  ${CMAKE_CURRENT_SOURCE_DIR}/doubles/esp_idf
)

target_include_directories(supladevicetests PRIVATE
  ${SUPLA_DEVICE_SRC_DIR}
  ${CMAKE_CURRENT_SOURCE_DIR}/doubles
  ${CMAKE_CURRENT_SOURCE_DIR}/../esp-idf/supla-interrupt-ac-to-dc-io
  ${CMAKE_CURRENT_SOURCE_DIR}/../esp-idf/supla-mcp23008
  ${CMAKE_CURRENT_SOURCE_DIR}/../esp-idf/supla-spi-driver
  ${CMAKE_CURRENT_SOURCE_DIR}/../porting/esp-idf
  ${CMAKE_CURRENT_SOURCE_DIR}/../porting/linux
  ${CMAKE_CURRENT_SOURCE_DIR}/../examples/suplan_poc1_common
  ${cjson_SOURCE_DIR}
)

target_include_directories(sd4linuxtests PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/doubles
  ${CMAKE_CURRENT_SOURCE_DIR}/../porting/linux
)

target_link_libraries(supladevicelib PRIVATE OpenSSL::Crypto)

target_link_libraries(supladevicetests
  PRIVATE
    supladevicelib
    cjson
    nlohmann_json::nlohmann_json
    gtest
    gmock
    gtest_main
    OpenSSL::Crypto
  )

target_link_libraries(sd4linuxtests
  PRIVATE
    supladevicelib
    nlohmann_json::nlohmann_json
    yaml-cpp
    mqttc
    gtest
    gmock
    gtest_main
  )

if(SUPLA_TEST_CURL_HTTP_ENABLED)
  target_link_libraries(sd4linuxtests PRIVATE CURL::libcurl)
  target_compile_definitions(sd4linuxtests
    PRIVATE SUPLA_LINUX_HTTP_SOURCE_ENABLED)
endif()

if(SUPLA_TEST_ENABLE_HTTP_INTEGRATION)
  find_package(Threads REQUIRED)
  add_executable(sd4linux_http_integration_tests
    LinuxPortIntegrationTests/sd4linux_http_redirect_tests.cpp
    ../../src/supla/log_wrapper.cpp
    ../porting/linux/supla/source/http.cpp
    doubles/arduino_mock.cpp
    doubles/log.cpp
  )
  target_include_directories(sd4linux_http_integration_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/doubles
    ${CMAKE_CURRENT_SOURCE_DIR}/../porting/linux
    ${SUPLA_DEVICE_SRC_DIR}
  )
  target_compile_definitions(sd4linux_http_integration_tests PRIVATE SUPLA_TEST)
  target_link_libraries(sd4linux_http_integration_tests PRIVATE
    CURL::libcurl Threads::Threads gmock gtest_main
  )
  supla_apply_warnings(sd4linux_http_integration_tests)
  add_test(NAME sd4linux_http_integration_tests
    COMMAND sd4linux_http_integration_tests)
  set_tests_properties(sd4linux_http_integration_tests PROPERTIES
    LABELS "integration;network")
endif()

add_test(NAME supladevicetests COMMAND supladevicetests)
add_test(NAME sd4linuxtests COMMAND sd4linuxtests)
find_package(Python3 COMPONENTS Interpreter QUIET)
if(Python3_Interpreter_FOUND)
  add_test(NAME suplan_acceptance_runner_tests
    COMMAND ${Python3_EXECUTABLE} -B -m unittest discover
      -s ${CMAKE_CURRENT_SOURCE_DIR}/../examples/suplan_poc1_linux
      -p test_run_acceptance.py)
endif()
add_test(NAME arduinoesp8266_client_factory_tests
  COMMAND arduinoesp8266_client_factory_tests)


supla_apply_warnings(supladevicetests)
supla_apply_warnings(sd4linuxtests)
supla_apply_warnings(arduinoesp8266_client_factory_tests)
supla_apply_warnings(supladevicelib)

target_compile_definitions(supladevicetests PRIVATE
  SUPLA_TEST
  SUPLA_INSECURE_DEBUG_INTERFACE=1
)
target_compile_definitions(sd4linuxtests PRIVATE
  SUPLA_TEST
  SUPLA_INSECURE_DEBUG_INTERFACE=1
)
target_compile_definitions(supladevicelib PRIVATE
  SUPLA_TEST
  SUPLA_INSECURE_DEBUG_INTERFACE=1
)

# Compile the actual ESP-IDF UDP implementation with deterministic socket and
# netif doubles. This checks port/membership routing without ESP hardware.
add_executable(suplanespudptests
  SupLanEspUdpTests/suplan_esp_udp_tests.cpp
  ../porting/esp-idf/suplan_udp_espidf.cpp)
target_include_directories(suplanespudptests PRIVATE
  SupLanEspUdpTests/fakes ../../src ../porting/esp-idf)
target_link_libraries(suplanespudptests PRIVATE gtest_main)
supla_apply_warnings(suplanespudptests)
add_test(NAME suplanespudptests COMMAND suplanespudptests)

# Compile a larger local RX/TX profile without changing PoC1/PoC2 defaults.
# A scripted authenticated peer advertises 1024, 2048 or 4096 independently.
include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/SupLanSources.cmake)
add_executable(suplandirectionaltests
  SupLanDirectionalTests/suplan_directional_tests.cpp
  SupLanDirectionalTests/suplan_espnow_pairing_tests.cpp
  ../examples/suplan_espnow_button/main/pairing.cpp
  ../porting/linux/suplan_crypto_openssl.cpp ../../src/supla/sha256.cpp
  ../../src/supla/crypto.cpp ../../src/supla/tools.cpp
  ${SUPLAN_CORE_SRCS})
target_include_directories(suplandirectionaltests PRIVATE
  ../../src ../porting/linux ../examples/suplan_espnow_button/main)
target_compile_definitions(suplandirectionaltests PRIVATE
  SUPLA_LINUX SUPLA_DISABLE_LOGS SUPLAN_RX_MAX_REASSEMBLED_FRAME=2048
  SUPLAN_MAX_APPLICATION_BYTES=1536)
target_link_libraries(suplandirectionaltests PRIVATE gtest_main OpenSSL::Crypto)
supla_apply_warnings(suplandirectionaltests)
add_test(NAME suplandirectionaltests COMMAND suplandirectionaltests)

# Exercise the actual NVS Config commit implementation with SDK API doubles.
add_executable(nvsconfigtests
  ${DOUBLE_SRC}
  NvsConfigTests/nvs_config_tests.cpp
  ../porting/esp-idf/nvs_config.cpp)
target_include_directories(nvsconfigtests BEFORE PRIVATE
  NvsConfigTests/fakes doubles ../porting/esp-idf ../../src)
target_link_libraries(nvsconfigtests PRIVATE
  supladevicelib nlohmann_json::nlohmann_json gmock gtest_main)
target_compile_definitions(nvsconfigtests PRIVATE SUPLA_TEST)
supla_apply_warnings(nvsconfigtests)
add_test(NAME nvsconfigtests COMMAND nvsconfigtests)

# Compile the real Config backend through its ESP32 branch, separately from
# the ordinary SUPLA_TEST/ESP8266 path. Only the platform API is doubled.
add_library(littlefsesp32config OBJECT ../../src/supla/storage/littlefs_config.cpp)
target_include_directories(littlefsesp32config BEFORE PRIVATE
  LittleFsEsp32Tests/fakes doubles ../../src Esp32TcpAbortTests/fakes)
target_compile_definitions(littlefsesp32config PRIVATE
  SUPLA_TEST ARDUINO_ARCH_ESP32)
supla_apply_warnings(littlefsesp32config)
add_executable(littlefsesp32tests
  ${DOUBLE_SRC}
  LittleFsEsp32Tests/littlefs_esp32_tests.cpp
  $<TARGET_OBJECTS:littlefsesp32config>)
target_include_directories(littlefsesp32tests BEFORE PRIVATE
  LittleFsEsp32Tests/fakes doubles ../../src)
target_compile_definitions(littlefsesp32tests PRIVATE SUPLA_TEST)
target_link_libraries(littlefsesp32tests PRIVATE
  supladevicelib nlohmann_json::nlohmann_json gmock gtest_main)
supla_apply_warnings(littlefsesp32tests)
add_test(NAME littlefsesp32tests COMMAND littlefsesp32tests)

# Verify explicit Linux UDP interface selection without host socket access.
add_executable(suplanlinuxudptests
  SupLanLinuxUdpTests/suplan_linux_udp_tests.cpp
  ../porting/linux/suplan_udp_linux.cpp)
target_include_directories(suplanlinuxudptests PRIVATE
  ../../src ../porting/linux)
target_link_libraries(suplanlinuxudptests PRIVATE gtest_main)
foreach(wrapper socket bind fcntl close getifaddrs freeifaddrs
                if_nametoindex setsockopt)
  target_link_options(suplanlinuxudptests PRIVATE "-Wl,--wrap=${wrapper}")
endforeach()
supla_apply_warnings(suplanlinuxudptests)
add_test(NAME suplanlinuxudptests COMMAND suplanlinuxudptests)

# A separate core build proves normal headers and object code have no fault,
# packet-capture or legacy fixture APIs. Do not link the SUPLA_TEST SDK library.
add_executable(suplanproductiontests
  SupLanProductionTests/suplan_production_tests.cpp
  ../../src/supla/crypto.cpp ../../src/supla/sha256.cpp
  ../../src/supla/tools.cpp ${SUPLAN_CORE_SRCS})
target_include_directories(suplanproductiontests PRIVATE
  ../../src ../porting/linux)
target_compile_definitions(suplanproductiontests PRIVATE
  SUPLA_LINUX SUPLA_DISABLE_LOGS)
target_link_libraries(suplanproductiontests PRIVATE gtest_main OpenSSL::Crypto)
supla_apply_warnings(suplanproductiontests)
add_test(NAME suplanproductiontests COMMAND suplanproductiontests)

# Only host test builds intercept provider calls; production uses the SDK API.
target_link_options(supladevicelib PRIVATE
  -Wl,--wrap=RAND_bytes -Wl,--wrap=EVP_DigestInit_ex -Wl,--wrap=HMAC)
foreach(crypto_test_target supladevicetests sd4linuxtests nvsconfigtests
                          littlefsesp32tests suplandirectionaltests)
  target_sources(${crypto_test_target} PRIVATE doubles/crypto_test_hooks.cpp)
  target_link_libraries(${crypto_test_target} PRIVATE OpenSSL::Crypto)
  target_link_options(${crypto_test_target} PRIVATE
    -Wl,--wrap=RAND_bytes -Wl,--wrap=EVP_DigestInit_ex -Wl,--wrap=HMAC)
endforeach()
target_include_directories(suplandirectionaltests PRIVATE doubles)

# Focused provisioning/dependency coverage for alternate capacity profiles.
# Configure a separate build with -DCMAKE_CXX_FLAGS=-DSUPLAN_PROFILE=2 (or 3).
option(SUPLAN_ASSOCIATION_PROFILE_TESTS "Build focused M2/M3 profile tests" OFF)
if(SUPLAN_ASSOCIATION_PROFILE_TESTS)
  add_executable(suplanassociationprofiletests
    SupLanTests/peer_store_tests.cpp
    SupLanTests/server_migration_tests.cpp
    SupLanTests/server_association_tests.cpp
    SupLanTests/m4b_device_tests.cpp
    SupLanTests/channel_dependency_tests.cpp ${DOUBLE_SRC}
    SupLanTests/suplan_runtime_tests.cpp SupLanTests/m5b_sdk_tests.cpp
    SupLanTests/suplan_read_sim_tests.cpp
    SupLanTests/remote_channel_manager_tests.cpp
    SupLanTests/server_stream_tests.cpp
    ../porting/linux/suplan_crypto_openssl.cpp
    doubles/crypto_test_hooks.cpp)
  target_include_directories(suplanassociationprofiletests PRIVATE
    ../../src doubles ../porting/linux)
  target_compile_definitions(suplanassociationprofiletests PRIVATE SUPLA_TEST)
  target_link_libraries(suplanassociationprofiletests PRIVATE
    supladevicelib nlohmann_json::nlohmann_json gmock gtest_main OpenSSL::Crypto)
  target_link_options(suplanassociationprofiletests PRIVATE
    -Wl,--wrap=RAND_bytes -Wl,--wrap=EVP_DigestInit_ex -Wl,--wrap=HMAC)
  supla_apply_warnings(suplanassociationprofiletests)
endif()

# Exercise both real Arduino UDP adapter branches without radio/network access.
foreach(arduino_platform IN ITEMS ESP8266 ESP32)
  string(TOLOWER ${arduino_platform} arduino_target)
  set(arduino_target "suplan${arduino_target}arduinoudptests")
  add_executable(${arduino_target}
    SupLanArduinoUdpTests/arduino_udp_tests.cpp
    ../../src/supla/log_wrapper.cpp
    doubles/log.cpp
    ../../src/supla/suplan/arduino_udp.cpp
    ../../src/supla/suplan/network_transport.cpp)
  target_include_directories(${arduino_target} BEFORE PRIVATE
    SupLanArduinoUdpTests/fakes ../../src Esp32TcpAbortTests/fakes)
  target_compile_definitions(${arduino_target} PRIVATE
    SUPLA_DEVICE ARDUINO_ARCH_${arduino_platform})
  target_link_libraries(${arduino_target} PRIVATE gtest_main)
  supla_apply_warnings(${arduino_target})
  add_test(NAME ${arduino_target} COMMAND ${arduino_target})
endforeach()

# Safety-only higher overrides; shipped profile minima/defaults stay unchanged.
foreach(interest_limit IN ITEMS 255 256 257)
  set(boundary_target "suplanboundstests${interest_limit}")
  add_executable(${boundary_target}
    SupLanDirectionalTests/suplan_directional_tests.cpp
    ../porting/linux/suplan_crypto_openssl.cpp ../../src/supla/sha256.cpp
    ../../src/supla/crypto.cpp ../../src/supla/tools.cpp
    doubles/crypto_test_hooks.cpp ${SUPLAN_CORE_SRCS})
  target_include_directories(${boundary_target} PRIVATE
    ../../src doubles ../porting/linux)
  target_compile_definitions(${boundary_target} PRIVATE
    SUPLA_LINUX SUPLA_DISABLE_LOGS SUPLAN_BOUNDARY_TESTS
    SUPLAN_MAX_RUNTIME_INTERESTS=${interest_limit}
    SUPLAN_MAX_BINDINGS_PER_PEER=64)
  target_link_libraries(${boundary_target} PRIVATE gtest_main OpenSSL::Crypto)
  target_link_options(${boundary_target} PRIVATE
    -Wl,--wrap=RAND_bytes -Wl,--wrap=EVP_DigestInit_ex -Wl,--wrap=HMAC)
  supla_apply_warnings(${boundary_target})
  add_test(NAME ${boundary_target} COMMAND ${boundary_target})
  set_tests_properties(${boundary_target} PROPERTIES TIMEOUT 10)
endforeach()

# Optional host execution of the actual platform crypto backends, not mocks.
set(SUPLAN_TEST_PSA_SOURCE "" CACHE PATH "TF-PSA-Crypto source for host tests")
set(SUPLAN_TEST_BEARSSL_SOURCE "" CACHE PATH "ESP8266 BearSSL source for host tests")
if(SUPLAN_TEST_PSA_SOURCE)
  set(TF_PSA_CRYPTO_CONFIG_FILE
    "${CMAKE_CURRENT_SOURCE_DIR}/SupLanBackendTests/psa_ccm_config.h"
    CACHE FILEPATH "Host AES-CCM test configuration" FORCE)
  set(ENABLE_PROGRAMS OFF CACHE BOOL "" FORCE)
  set(ENABLE_TESTING OFF CACHE BOOL "" FORCE)
  set(TF_PSA_CRYPTO_FATAL_WARNINGS OFF CACHE BOOL "" FORCE)
  add_subdirectory(${SUPLAN_TEST_PSA_SOURCE} platform-psa EXCLUDE_FROM_ALL)
  add_executable(suplanpsarxtests
    SupLanBackendTests/receive_envelope_tests.cpp
    ../../src/suplan/suplan_crypto_mbedtls.cpp
    ../../src/suplan/suplan_data.cpp ../../src/suplan/suplan_wire.cpp
    ../../src/suplan/suplan_fragment.cpp ../porting/linux/suplan_crypto_openssl.cpp)
  target_include_directories(suplanpsarxtests PRIVATE ../../src ../porting/linux)
  target_compile_definitions(suplanpsarxtests PRIVATE ESP_PLATFORM)
  target_link_libraries(suplanpsarxtests PRIVATE
    gtest_main OpenSSL::Crypto TF-PSA-Crypto::tfpsacrypto)
  add_test(NAME suplanpsarxtests COMMAND suplanpsarxtests)
endif()
if(SUPLAN_TEST_BEARSSL_SOURCE)
  file(COPY ${SUPLAN_TEST_BEARSSL_SOURCE}/inc/
    DESTINATION ${CMAKE_BINARY_DIR}/backend-include/bearssl)
  file(GLOB bearssl_sources ${SUPLAN_TEST_BEARSSL_SOURCE}/src/symcipher/aes_ct*.c)
  add_library(suplan_test_bearssl STATIC ${bearssl_sources}
    ${SUPLAN_TEST_BEARSSL_SOURCE}/src/aead/ccm.c
    ${SUPLAN_TEST_BEARSSL_SOURCE}/src/codec/dec32le.c
    ${SUPLAN_TEST_BEARSSL_SOURCE}/src/codec/enc32le.c
    ${SUPLAN_TEST_BEARSSL_SOURCE}/src/codec/enc32be.c
    ${SUPLAN_TEST_BEARSSL_SOURCE}/src/codec/dec32be.c)
  target_include_directories(suplan_test_bearssl PRIVATE
    ${SUPLAN_TEST_BEARSSL_SOURCE}/inc ${SUPLAN_TEST_BEARSSL_SOURCE}/src)
  add_executable(suplanbearsslrxtests
    SupLanBackendTests/receive_envelope_tests.cpp
    ../../src/suplan/suplan_data.cpp ../../src/suplan/suplan_wire.cpp
    ../../src/suplan/suplan_fragment.cpp ../porting/linux/suplan_crypto_openssl.cpp)
  target_include_directories(suplanbearsslrxtests PRIVATE
    ../../src ../porting/linux ${CMAKE_BINARY_DIR}/backend-include)
  target_compile_definitions(suplanbearsslrxtests PRIVATE
    ARDUINO_ARCH_ESP8266 SUPLAN_TEST_BEARSSL)
  target_link_libraries(suplanbearsslrxtests PRIVATE
    gtest_main OpenSSL::Crypto suplan_test_bearssl)
  add_test(NAME suplanbearsslrxtests COMMAND suplanbearsslrxtests)
endif()

# Exercise call 1380's actual shared parser separately from SDK SRPC doubles.
add_executable(serverstreamwiretests
  ServerStreamWireTests/server_stream_wire_tests.cpp
  ../../src/supla-common/srpc.c ../../src/supla-common/proto.c
  ../../src/supla-common/lck.c ../../src/supla-common/log.c)
target_include_directories(serverstreamwiretests PRIVATE ../../src)
target_compile_definitions(serverstreamwiretests PRIVATE SUPLA_DEVICE)
target_link_libraries(serverstreamwiretests PRIVATE gtest_main)
add_test(NAME serverstreamwiretests COMMAND serverstreamwiretests)

add_executable(async_linux_client_tests
  SuplaDeviceTests/async_client_linux_tests.cpp
  ../../src/supla/log_wrapper.cpp
  ../porting/linux/linux_client.cpp
  ../../src/supla/network/client.cpp
  ../../src/supla/network/async_client.cpp
  ../../src/supla/network/ip_address.cpp
  doubles/log.cpp)
target_include_directories(async_linux_client_tests PRIVATE ../../src)
target_compile_definitions(async_linux_client_tests PRIVATE
  SUPLA_ASYNC_LINUX_TEST SUPLA_DEVICE SUPLA_LINUX)
target_link_libraries(async_linux_client_tests PRIVATE
  OpenSSL::SSL OpenSSL::Crypto Threads::Threads gtest_main)
add_test(NAME async_linux_client_tests COMMAND async_linux_client_tests)
supla_apply_warnings(async_linux_client_tests)

add_executable(async_dns_tests
  AsyncDnsTests/async_dns_tests.cpp
  ../../src/supla/network/async_dns.cpp)
target_compile_definitions(async_dns_tests PRIVATE ESP_PLATFORM)
target_include_directories(async_dns_tests BEFORE PRIVATE
  AsyncDnsTests/fakes ../../src)
target_link_libraries(async_dns_tests PRIVATE gtest_main)
add_test(NAME async_dns_tests COMMAND async_dns_tests)
supla_apply_warnings(async_dns_tests)

# ESP8266 submits DNS directly and must not allocate a hostname scratch buffer.
add_executable(async_dns_esp8266_tests
  AsyncDnsTests/async_dns_tests.cpp
  ../../src/supla/network/async_dns.cpp)
target_compile_definitions(async_dns_esp8266_tests PRIVATE ARDUINO_ARCH_ESP8266)
target_include_directories(async_dns_esp8266_tests BEFORE PRIVATE
  AsyncDnsTests/fakes ../../src)
target_link_libraries(async_dns_esp8266_tests PRIVATE gtest_main)
add_test(NAME async_dns_esp8266_tests COMMAND async_dns_esp8266_tests)
supla_apply_warnings(async_dns_esp8266_tests)
