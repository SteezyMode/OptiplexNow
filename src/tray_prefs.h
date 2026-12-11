#ifndef OPTIPLEX_NOW_TRAY_PREFS_H
#define OPTIPLEX_NOW_TRAY_PREFS_H

#include <stddef.h>

#define NOW_TRAY_ACTIONS 8 /* legacy config mask */
#define NOW_TRAY_ASSISTANT 8
#define NOW_TRAY_ORDER_COUNT 9
#define NOW_TRAY_DEFAULT_MASK 255u

/* Independent from the featured action mask and persisted config indices. */
unsigned now_tray_parse_mask(const char *value);

/* A malformed saved order fails closed to the original order (legacy eight-entry orders append Assistant). */
int now_tray_parse_order(const char *text, int order[NOW_TRAY_ORDER_COUNT]);
void now_tray_order_load(int order[NOW_TRAY_ORDER_COUNT]);
int now_tray_order_save(const int order[NOW_TRAY_ORDER_COUNT]);

/* Preserve the legacy ~/.config/optiplex-desk/desktop-label file location. */
void now_tray_desktop_caption(char *out, size_t capacity);
int now_tray_desktop_caption_save(const char *value);

/* Per-device Videos tray shortcut target. Default remains browser. */
int now_tray_videos_open_in_app(void);
int now_tray_videos_set_open_in_app(int enabled);

/* Service metadata is independent of GTK and the menu backend. */
const char *now_tray_service_name(int index);
int now_tray_service_caption(int index, const char *desktop, char *out,
                             size_t capacity);

#endif
