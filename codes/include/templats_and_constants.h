#pragma once

#include <stddef.h>

#include <gtk/gtk.h>

/* A build must target exactly one host plugin API. */
#if defined(PLUGIN_IS_XFCE) && defined(PLUGIN_IS_WAYBAR)
#error "Define only one of PLUGIN_IS_XFCE or PLUGIN_IS_WAYBAR"
#endif

#if defined(PLUGIN_IS_XFCE)
#include <libxfce4panel/libxfce4panel.h>
#elif defined(PLUGIN_IS_WAYBAR)
#include "waybar_cffi_module.h"
#endif

/* Animation and battery thresholds */

#define WAVE_PHASE_STEP 0.15
#define FORCE_MAX 3.0

#define LOW_BATTERY_PCT 20.0

/* Poll state slowly; animate at 30 FPS only while something is moving. */
#define SLOW_POLL_MS 2000
#define ANIM_MS 33        /* approximately 30 FPS while an effect is active */
#define ANIM_EPSILON 0.02 /* values below this are treated as settled */

/* Tooltip palette */

#define TT_TEXT "#c0caf5"
#define TT_MUTED "#9aa5ce"
#define TT_DIM "#565f89"
#define TT_TRACK "#414868"
#define TT_BLUE "#7aa2f7"
#define TT_GREEN "#9ece6a"
#define TT_AMBER "#e0af68"
#define TT_RED "#f7768e"

/* A controllable vertical gap in Pango markup. */
#define TT_GAP "<span size='4096'> </span>\n"

/* Shared state */

typedef struct _BattEntry
{
    /* Owned sysfs directory path, e.g. /sys/class/power_supply/BAT0. */
    char *path;

    double percentage;
    gboolean charging;

    gint64 time_to_empty;
    gint64 time_to_full;
} BattEntry;

typedef struct _Battery
{
    /* One entry per discovered battery; the GArray frees its path. */
    GArray *batteries;

    /* Aggregate state shown by the widget. */
    double percentage;
    double display_pct;
    gboolean charging;

    /* Transient rendering state, advanced only by anim_tick(). */
    double phase;
    double interaction_force;
    double ripple_strength;

    /* GLib main-loop source IDs; zero means that the source is inactive. */
    guint poll_id;
    guint anim_id;

    /* GTK drawing surface owned by the host widget hierarchy. */
    GtkWidget *area;

#if defined(PLUGIN_IS_WAYBAR)
    GtkBox *container; /* owned by the Waybar widget hierarchy */
#endif
} Battery;

/* Property and per-entry utilities */

G_BEGIN_DECLS

gboolean read_property(const char *base, const char *name, char *buffer,
                       size_t buffer_size);
gboolean get_double(const char *path, const char *name, double *out);
gboolean get_int64(const char *path, const char *name, gint64 *out);
void free_entry(gpointer data);

/* Battery state, rendering and GTK callbacks */

void aggregate(Battery *battery);
void update_tooltip(Battery *battery);
void enumerate_devices(Battery *battery);

/* GTK draw/input handlers and GLib timer callbacks. */
gboolean draw(GtkWidget *widget, cairo_t *cr, gpointer data);
gboolean poll_tick(gpointer data);
gboolean anim_tick(gpointer data);
gboolean on_click(GtkWidget *widget, GdkEventButton *event, gpointer data);
gboolean on_enter(GtkWidget *widget, GdkEventCrossing *event, gpointer data);

G_END_DECLS
