# Second-stage bootloader hook: backlight off until the program lights it, and the mark
# that tells the program which USB flash wrote this bootloader (hooks.c).
set(NR_BOARD_INC "${CMAKE_CURRENT_LIST_DIR}/../../components/board/include")

idf_component_register(SRCS "hooks.c" PRIV_INCLUDE_DIRS "${NR_BOARD_INC}" PRIV_REQUIRES esp_rom soc)

# board_select.h itself pulls in run-time kit headers, so only take the board name from it
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${NR_BOARD_INC}/board_select.h")
file(STRINGS "${NR_BOARD_INC}/board_select.h" NR_BOARD_LINE REGEX "^#define NEC_BOARD_[A-Z0-9]+")
set(NR_NOTICE "${CMAKE_CURRENT_LIST_DIR}/../../components/web/usb_notice.json")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${NR_NOTICE}")
file(READ "${NR_NOTICE}" NR_NOTICE_JSON)
string(JSON NR_USB_LEVEL GET "${NR_NOTICE_JSON}" level)
target_compile_definitions(${COMPONENT_LIB} PRIVATE NR_USB_LEVEL=${NR_USB_LEVEL})
if(NR_BOARD_LINE MATCHES "(NEC_BOARD_[A-Z0-9]+)")
    target_compile_definitions(${COMPONENT_LIB} PRIVATE ${CMAKE_MATCH_1}=1)
endif()
