idf_component_register(SRCS main.cpp app_settings.cpp app_state.cpp console.cpp key_store.cpp pairing_manager.cpp INCLUDE_DIRS . REQUIRES adb_core adb_wifi adb_usb board ui storage nvs_flash lwip)
