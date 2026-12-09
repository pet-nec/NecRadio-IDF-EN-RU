#pragma once

#include "esp_err.h"
#include <stdbool.h>
#include <stddef.h>

esp_err_t rb_start(void);
void rb_request(const char *query);
void rb_request_filter(const char *country, const char *tag);
void rb_request_cat(int cat);
void rb_page(int dir);
void rb_toggle_mark(int idx);
int rb_add_marked(void);
char *rb_clock_json(const char *alarm_prefix);
int rb_result_count(void);
const char *rb_result_name(int idx);
bool rb_result_marked(int idx);
int rb_category(void);
const char *rb_category_name(int cat);
int rb_category_count(void);
int rb_offset(void);
bool rb_has_more(void);
bool rb_busy(void);
const char *rb_status(void);
int rb_marked_count(void);
