#include "../templats_and_constants.h"

#include <libnotify/notify.h>

gboolean get_double(char *proxy, const char *name, double *out);
gboolean get_uint(char *proxy, const char *name, guint *out);
gboolean get_int64(char *proxy, const char *name, gint64 *out);
gboolean read_property( const char *base, const char *name, char *buf, size_t sz);

void aggregate(Battery *b) {
  if (b->batteries->len == 0)
    return;

  double total = 0.0;
  gboolean any_charging = FALSE;

  for (guint i = 0; i < b->batteries->len; i++) {
    BattEntry *e = &g_array_index(b->batteries, BattEntry, i);
    total += e->percentage;
    if (e->charging)
      any_charging = TRUE;
  }

  double old_pct = b->percentage;
  b->percentage = total / b->batteries->len;
  b->charging = any_charging;

  if (b->percentage < old_pct)
    b->ripple_strength += 1.0;
}

void update_tooltip(Battery *b) {
  GString *tip = g_string_new(NULL);

  for (guint i = 0; i < b->batteries->len; i++) {
    BattEntry *e = &g_array_index(b->batteries, BattEntry, i);

    if (b->batteries->len > 1)
      g_string_append_printf(tip, "Battery %u: ", i + 1);

    g_string_append_printf(tip, "%.0f%%", e->percentage);

    if (e->charging) {
      if (e->time_to_full > 0) {
        int h = e->time_to_full / 3600;
        int m = (e->time_to_full % 3600) / 60;
        g_string_append_printf(tip, " — full charging in (%dh:%02dm)", h, m);
      } else {
        g_string_append(tip, " — fully charged");
      }
    } else {
      if (e->time_to_empty > 0) {
        int h = e->time_to_empty / 3600;
        int m = (e->time_to_empty % 3600) / 60;
        g_string_append_printf(tip, " — %dh:%02dm remaining", h, m);
      } else {
        g_string_append(tip, " — discharging");
      }
    }

    if (i + 1 < b->batteries->len)
      g_string_append_c(tip, '\n');
  }

  gtk_widget_set_tooltip_text(b->area, tip->str);
  g_string_free(tip, TRUE);
}

gboolean on_enter(GtkWidget *w, GdkEventCrossing *e, gpointer data) {
  Battery *b = data;
  b->interaction_force = MIN(b->interaction_force + 1, FORCE_MAX);
  return FALSE;
}

static NotifyNotification *battery_notification = NULL;

static void notify_battery( const char *title, const char *body, NotifyUrgency urgency) {
    if (battery_notification) {
        notify_notification_update( battery_notification, title, body, NULL);
    } else {
        battery_notification = notify_notification_new( title, body, NULL);
    }

    notify_notification_set_urgency( battery_notification, urgency);

    notify_notification_show( battery_notification, NULL);
}

static void notify_state_change( gboolean charging) {
    if (charging) {
        notify_battery( "Battery", "󱐋 Charging", NOTIFY_URGENCY_NORMAL);

    } else {
        notify_battery( "Battery", "󰁹 Discharging", NOTIFY_URGENCY_NORMAL);

    }
}

static void notify_low_battery( double pct) {
    char msg[64];

    snprintf( msg, sizeof(msg), "󰂃 %.0f%% remaining", pct);

    notify_battery( "Low Battery", msg, NOTIFY_URGENCY_CRITICAL);
}

static void notify_full_battery(void) {
    notify_battery( "Battery Full", "󰁹 100%", NOTIFY_URGENCY_NORMAL);
}

static void update_entry(Battery *b, BattEntry *e) {
  double pct;

  if (get_double(e->proxy, "capacity", &pct)) {
    if (pct < e->percentage)
      b->ripple_strength += 0.6;

    e->percentage = pct;
  }

  guint state;

  if ( get_uint( e->proxy, "status", &state)) {

	char status[64];

	if ( read_property( e->proxy, "status", status, sizeof(status))) {

	  gboolean charging = g_strcmp0( status, "Charging") == 0 ||
		g_strcmp0( status, "Full") == 0;

	  if ( charging != e->charging) {
		notify_state_change( charging);

		e->charging = charging;

		b->ripple_strength += 1.2;
	  }
	}
  }

  if ( e->percentage <= LOW_BATTERY_PCT && !e->charging && !b->low_notified) {

	notify_low_battery( e->percentage);

	b->low_notified = TRUE;

  } else if ( e->percentage > LOW_BATTERY_PCT) {

	b->low_notified = FALSE;
  }

  if ( e->percentage >= 100.0 && e->charging && !b->full_notified) {

	notify_full_battery();

	b->full_notified = TRUE;

  } else if ( e->percentage < 99.0) {
	b->full_notified = FALSE;
  }

  gint64 t;

  if (get_int64(e->proxy, "TimeToEmpty", &t))
    e->time_to_empty = t;

  if (get_int64(e->proxy, "TimeToFull", &t))
    e->time_to_full = t;
}

gboolean tick( gpointer data) {
  Battery *b = data;

  static gint frame = 0;

  frame++;

  if ( frame >= 150) {

    frame = 0;

    for ( guint i = 0; i < b->batteries->len; i++) {

      BattEntry *e = &g_array_index( b->batteries, BattEntry, i);

      update_entry( b, e);
	}

    aggregate(b);

    update_tooltip(b);
  }

  gboolean charging_anim = b->charging && b->percentage < 100.0;

  gboolean forces = b->interaction_force > 0.01 || b->ripple_strength > 0.01;

  gboolean level_drift = fabs( b->display_pct - b->percentage) > 0.1;

  if ( !charging_anim && !forces && !level_drift)
    return G_SOURCE_CONTINUE;

  b->phase += WAVE_PHASE_STEP;

  b->interaction_force *= 0.90;

  b->ripple_strength *= 0.92;

  b->display_pct += (b->percentage - b->display_pct) * 0.08;

  gtk_widget_queue_draw( b->area);

  return G_SOURCE_CONTINUE;

}

gboolean on_click(GtkWidget *w, GdkEventButton *e, gpointer data) {
  if (e->button != 1)
    return FALSE;
  g_spawn_command_line_async("xfce4-power-manager-settings", NULL);
  Battery *b = data;
  b->interaction_force = MIN(b->interaction_force + 1.3, FORCE_MAX);
  return FALSE;
}

static void add_device( Battery *b, const gchar *path) {
  BattEntry e = {0};

  e.proxy = g_strdup(path);

  g_array_append_val( b->batteries, e);

  BattEntry *ep = &g_array_index(
	  b->batteries, BattEntry,
	  b->batteries->len - 1
	  );

  update_entry( b, ep);
}

void enumerate_devices( Battery *b) {
  GDir *dir = g_dir_open( "/sys/class/power_supply", 0, NULL);

  if (!dir) return;

  const gchar *name;

  while ( (name = g_dir_read_name( dir))) {

    char type_path[512];
    char type[64];

    snprintf( type_path, sizeof(type_path),
        "/sys/class/power_supply/%s/type",
        name
    );

    FILE *f = fopen( type_path, "r");

    if (!f)
      continue;

    if (!fgets( type, sizeof(type), f)) {

      fclose(f);

      continue;
    }

    fclose(f);

    type[ strcspn( type, "\n") ] = 0;

    if ( g_strcmp0( type, "Battery") != 0)
      continue;

    char full[512];

    snprintf( full, sizeof(full),
        "/sys/class/power_supply/%s",
        name
    );

    add_device( b, full);
  }

  g_dir_close( dir);
}
