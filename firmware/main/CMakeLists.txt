file(GLOB FONT_SRCS "fonts/*.c")

idf_component_register(
    SRCS
        "app_main.cpp"
        "display.cpp"
        "touch_cal.cpp"
        "storage.cpp"
        "crash_log.cpp"
        "i18n.cpp"
        "net_portal.cpp"
        "net_feeds.cpp"
        "macro_icons.cpp"
        "rank_icons.cpp"
        ${FONT_SRCS}
    INCLUDE_DIRS "."
)

target_compile_options(${COMPONENT_LIB} PRIVATE
    $<$<COMPILE_LANGUAGE:CXX>:-std=gnu++20>
)
target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=esp_panic_handler")
