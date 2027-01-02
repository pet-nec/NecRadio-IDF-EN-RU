idf_component_register(
    SRCS "display.c" "display_spi.c" "display_font.c" "display_axs_init.c" "display_u8g2.c" "saver_font.c" "saver_font_data.c" "wallpaper.c" "wx_clip.c" "tjpgd/tjpgd.c" "u8g2_font_logisoso58_tr.c" "u8g2_font_logisoso42_tr.c" "u8g2_font_unifont_t_cyrillic.c" "u8g2_font_mystery_quest_32_tr.c"
    INCLUDE_DIRS "include" "tjpgd"
    REQUIRES board driver esp_lcd esp_lcd_axs15231b
    EMBED_FILES "${CMAKE_SOURCE_DIR}/data/bg.png"
)
