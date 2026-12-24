idf_component_register(SRCS main.cpp app_state.cpp console.cpp key_store.cpp INCLUDE_DIRS . REQUIRES adb_core adb_wifi adb_usb board ui nvs_flash lwip)
