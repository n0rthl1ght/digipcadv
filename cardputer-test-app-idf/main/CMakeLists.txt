idf_component_register(
    SRCS "app_main.cpp" "sd_sprites.cpp" "link_net.cpp"
         "../../cardputer-test-app/src/test_app_logic.cpp"
         "../../reconstructed/src/digiadv_local.cpp"
         "../../reconstructed/src/digiadv_battle.cpp"
         "../../reconstructed/src/digiadv_link.cpp"
    INCLUDE_DIRS "." "../../cardputer-test-app/src" "../../reconstructed/include"
    REQUIRES arduino-esp32 M5Unified M5Cardputer fatfs sdmmc esp_wifi esp_netif lwip
)
