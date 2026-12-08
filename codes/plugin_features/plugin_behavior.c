#include "../include/templats_and_constants.h"

#include <glib.h>

#include <errno.h>
#include <math.h>

/* Reads battery data from sysfs, updates the widget state, and drives the
 * tooltip and animations. */

static void ensure_anim_running(Battery *battery);
static void remove_missing_devices(Battery *battery);
static void update_entry(Battery *battery, BattEntry *entry);
static gboolean read_number_file(const gchar *path, double divisor,
                                 double *value);
static gboolean read_supply_number(const gchar *base, const gchar *name,
                                   double divisor, double *value);
static gboolean entry_watts(const gchar *base, double *watts);
static gboolean entry_health(const gchar *base, double *health);
static gboolean animation_is_active(const Battery *battery);

/* Aggregated battery state */

void aggregate(Battery *battery)
{
    if (!battery || !battery->batteries)
        return;

    if (battery->batteries->len == 0)
    {
        battery->percentage = 0.0;
        battery->charging = FALSE;
        return;
    }

    double percentage_total = 0.0;
    gboolean any_charging = FALSE;

    for (guint i = 0; i < battery->batteries->len; ++i)
    {
        const BattEntry *entry =
            &g_array_index(battery->batteries, BattEntry, i);

        percentage_total += CLAMP(entry->percentage, 0.0, 100.0);
        any_charging = any_charging || entry->charging;
    }

    const double previous_percentage = battery->percentage;
    const double new_percentage =
        percentage_total / (double)battery->batteries->len;

    battery->percentage = CLAMP(new_percentage, 0.0, 100.0);
    battery->charging = any_charging;

    /* Ripple once per aggregate change, not once per device. */
    if (battery->percentage < previous_percentage)
        battery->ripple_strength =
            MIN(battery->ripple_strength + 1.0, FORCE_MAX);
}

/* Tooltip formatting */

static const char *tooltip_accent(gboolean charging, double percentage)
{
    if (charging)
        return TT_GREEN;
    if (percentage < 10.0)
        return TT_RED;
    if (percentage < 20.0)
        return TT_AMBER;
    return TT_BLUE;
}

/* Half-cell charge bar: full cells, one half cell, then the empty track. */
static void append_bar(GString *tip, double percentage, int cells,
                       const char *fill)
{
    if (!tip || cells <= 0 || !fill)
        return;

    const double safe_percentage = CLAMP(percentage, 0.0, 100.0);
    const int units =
        CLAMP((int)(safe_percentage / 100.0 * (double)cells * 2.0 + 0.5), 0,
              cells * 2);
    const int full_cells = units / 2;
    const gboolean has_half_cell = (units % 2) != 0;
    const int empty_cells = cells - full_cells - (has_half_cell ? 1 : 0);

    g_string_append(tip, "<span font_family='monospace' size='small'>");

    if (full_cells > 0 || has_half_cell)
    {
        g_string_append_printf(tip, "<span foreground='%s'>", fill);

        for (int i = 0; i < full_cells; ++i)
            g_string_append(tip, "━");

        if (has_half_cell)
            g_string_append(tip, "╸");

        g_string_append(tip, "</span>");
    }

    if (empty_cells > 0)
    {
        g_string_append(tip, "<span foreground='" TT_TRACK "'>");

        for (int i = 0; i < empty_cells; ++i)
            g_string_append(tip, "━");

        g_string_append(tip, "</span>");
    }

    g_string_append(tip, "</span>");
}

static void format_duration(gint64 seconds, char *buffer, size_t buffer_size)
{
    const gint64 hours = seconds / 3600;
    const gint64 minutes = (seconds % 3600) / 60;

    if (hours > 0)
    {
        g_snprintf(buffer, buffer_size,
                   "%" G_GINT64_FORMAT "h %02" G_GINT64_FORMAT "m", hours,
                   minutes);
    }
    else
    {
        g_snprintf(buffer, buffer_size, "%" G_GINT64_FORMAT " min",
                   MAX(minutes, 1));
    }
}

/* Return the local wall-clock time after `seconds`; the caller frees it. */
static char *clock_after(gint64 seconds)
{
    if (seconds < 0)
        return NULL;

    GDateTime *now = g_date_time_new_now_local();
    if (!now)
        return NULL;

    GDateTime *eta = g_date_time_add_seconds(now, (gdouble)seconds);
    char *formatted_time = eta ? g_date_time_format(eta, "%H:%M") : NULL;

    if (eta)
        g_date_time_unref(eta);
    g_date_time_unref(now);

    return formatted_time;
}

static void append_meta_separator(GString *meta)
{
    if (meta->len > 0)
        g_string_append(meta, "  ·  ");
}

void update_tooltip(Battery *battery)
{
    if (!battery || !battery->area)
        return;

    if (!battery->batteries || battery->batteries->len == 0)
    {
        gtk_widget_set_tooltip_markup(battery->area, NULL);
        return;
    }

    const double percentage = CLAMP(battery->percentage, 0.0, 100.0);
    const gboolean is_full = percentage >= 99.5;
    const gboolean is_single_battery = battery->batteries->len == 1;
    const char *accent = tooltip_accent(battery->charging, percentage);
    const char *state = is_full             ? "FULL"
                        : battery->charging ? "CHARGING"
                                            : "ON BATTERY";

    GString *tip = g_string_new(NULL);

    /* Current state. */
    g_string_append_printf(tip,
                           "<span foreground='%s' size='small'>●</span>  "
                           "<span foreground='" TT_MUTED
                           "' size='x-small' weight='bold' "
                           "letter_spacing='1536'>%s</span>\n",
                           accent, state);

    /* Main percentage. */
    g_string_append_printf(tip,
                           "<span foreground='" TT_TEXT
                           "' size='xx-large' weight='600'>%.0f</span>"
                           "<span foreground='" TT_MUTED
                           "' size='large'>%%</span>\n",
                           percentage);

    /* Aggregate charge bar. */
    g_string_append(tip, TT_GAP);
    append_bar(tip, percentage, 22, accent);
    g_string_append(tip, "\n" TT_GAP);

    /* Time estimate or per-device levels. */
    const BattEntry *first_entry =
        &g_array_index(battery->batteries, BattEntry, 0);

    if (is_single_battery)
    {
        const gint64 seconds = battery->charging ? first_entry->time_to_full
                                                 : first_entry->time_to_empty;

        if (is_full)
        {
            g_string_append(tip, "<span foreground='" TT_GREEN
                                 "'>Charge complete</span>\n");
        }
        else if (seconds > 0)
        {
            char duration[32];
            format_duration(seconds, duration, sizeof(duration));

            char *eta = clock_after(seconds);
            g_string_append_printf(
                tip,
                "<span foreground='" TT_MUTED "'>%s </span>"
                "<span foreground='" TT_TEXT "' weight='bold'>%s</span>"
                "<span foreground='" TT_MUTED "'>  ·  %s</span>\n",
                battery->charging ? "Full at" : "Lasts until",
                eta ? eta : "--:--", duration);
            g_free(eta);
        }
        else
        {
            g_string_append(tip, "<span foreground='" TT_DIM
                                 "'>Estimating time…</span>\n");
        }

        if (!battery->charging && percentage < LOW_BATTERY_PCT)
        {
            g_string_append_printf(
                tip,
                "<span foreground='%s'>Low battery, plug in soon</span>\n",
                accent);
        }
    }
    else
    {
        for (guint i = 0; i < battery->batteries->len; ++i)
        {
            const BattEntry *entry =
                &g_array_index(battery->batteries, BattEntry, i);
            const double entry_percentage =
                CLAMP(entry->percentage, 0.0, 100.0);

            g_string_append_printf(tip,
                                   "<span foreground='" TT_MUTED
                                   "' size='x-small' weight='bold' "
                                   "letter_spacing='1024'>BATTERY %u</span>  ",
                                   i + 1);

            append_bar(tip, entry_percentage, 10,
                       tooltip_accent(entry->charging, entry_percentage));

            g_string_append_printf(tip,
                                   "  <span foreground='" TT_TEXT
                                   "' font_family='monospace'>"
                                   "%3.0f%%</span>\n",
                                   entry_percentage);
        }
    }

    /* Power draw, battery health, and cycle count. */
    GString *meta = g_string_new(NULL);
    double total_watts = 0.0;

    for (guint i = 0; i < battery->batteries->len; ++i)
    {
        const BattEntry *entry =
            &g_array_index(battery->batteries, BattEntry, i);
        double watts = 0.0;

        if (entry_watts(entry->path, &watts))
            total_watts += watts;
    }

    if (total_watts >= 0.05)
    {
        append_meta_separator(meta);

        if (battery->charging)
            g_string_append_printf(meta, "Charging at %.1f W", total_watts);
        else
            g_string_append_printf(meta, "Using %.1f W", total_watts);
    }

    if (is_single_battery)
    {
        double health = 0.0;
        if (entry_health(first_entry->path, &health))
        {
            append_meta_separator(meta);
            g_string_append_printf(meta, "Health %.0f%%", health);
        }

        double cycles = 0.0;
        if (read_supply_number(first_entry->path, "cycle_count", 1.0,
                               &cycles) &&
            cycles > 0.0)
        {
            append_meta_separator(meta);
            g_string_append_printf(meta, "%.0f cycles", cycles);
        }
    }

    if (meta->len > 0)
    {
        g_string_append(tip, TT_GAP);
        g_string_append_printf(
            tip, "<span foreground='" TT_MUTED "' size='small'>%s</span>\n",
            meta->str);
    }

    g_string_free(meta, TRUE);

    /* Remove the final newline to keep the tooltip compact. */
    if (tip->len > 0 && tip->str[tip->len - 1] == '\n')
        g_string_truncate(tip, tip->len - 1);

    gtk_widget_set_tooltip_markup(battery->area, tip->str);
    g_string_free(tip, TRUE);
}

/* Sysfs metrics */

static gboolean read_number_file(const gchar *path, double divisor,
                                 double *value)
{
    gchar *contents = NULL;
    if (!g_file_get_contents(path, &contents, NULL, NULL))
        return FALSE;

    gchar *start = contents;
    while (g_ascii_isspace(*start))
        ++start;

    errno = 0;
    gchar *end = NULL;
    const double raw = g_ascii_strtod(start, &end);
    gboolean valid = end != start && errno != ERANGE && isfinite(raw);

    if (valid)
    {
        while (g_ascii_isspace(*end))
            ++end;
        valid = (*end == '\0');
    }

    if (valid)
    {
        const double result = raw / divisor;
        valid = isfinite(result);

        if (valid)
            *value = result;
    }

    g_free(contents);
    return valid;
}

static gboolean read_supply_number(const gchar *base, const gchar *name,
                                   double divisor, double *value)
{
    gchar *path = g_build_filename(base, name, NULL);
    const gboolean result = read_number_file(path, divisor, value);
    g_free(path);

    return result;
}

/* Power in watts, using power_now or current_now multiplied by voltage_now. */
static gboolean entry_watts(const gchar *base, double *watts)
{
    double power = 0.0;
    if (read_supply_number(base, "power_now", 1e6, &power) && power != 0.0)
    {
        *watts = fabs(power);
        return TRUE;
    }

    double current = 0.0;
    double voltage = 0.0;

    if (read_supply_number(base, "current_now", 1e6, &current) &&
        read_supply_number(base, "voltage_now", 1e6, &voltage) &&
        current != 0.0 && voltage != 0.0)
    {
        *watts = fabs(current * voltage);
        return isfinite(*watts);
    }

    return FALSE;
}

/* Capacity relative to the battery's design capacity. */
static gboolean entry_health(const gchar *base, double *health)
{
    double current_capacity = 0.0;
    double design_capacity = 0.0;

    gboolean available =
        read_supply_number(base, "energy_full", 1.0, &current_capacity) &&
        read_supply_number(base, "energy_full_design", 1.0, &design_capacity);

    if (!available)
    {
        available =
            read_supply_number(base, "charge_full", 1.0, &current_capacity) &&
            read_supply_number(base, "charge_full_design", 1.0,
                               &design_capacity);
    }

    if (!available || design_capacity <= 0.0)
        return FALSE;

    *health = CLAMP(current_capacity / design_capacity * 100.0, 0.0, 100.0);
    return TRUE;
}

/* GTK interaction */

gboolean on_enter(GtkWidget *widget, GdkEventCrossing *event, gpointer data)
{
    (void)widget;
    (void)event;

    Battery *battery = data;
    if (!battery)
        return FALSE;

    battery->interaction_force =
        MIN(battery->interaction_force + 0.4, FORCE_MAX);
    ensure_anim_running(battery);

    return FALSE;
}

static gchar *find_battery_studio(void)
{
    gchar *local_binary = g_build_filename(g_get_home_dir(), ".local", "bin",
                                           "battery-studio", NULL);

    if (g_file_test(local_binary, G_FILE_TEST_IS_EXECUTABLE))
        return local_binary;

    g_free(local_binary);
    return g_find_program_in_path("battery-studio");
}

gboolean on_click(GtkWidget *widget, GdkEventButton *event, gpointer data)
{
    (void)widget;

    if (!event || event->button != 1)
        return FALSE;

    Battery *battery = data;
    if (!battery)
        return FALSE;

    battery->interaction_force =
        MIN(battery->interaction_force + 1.3, FORCE_MAX);
    ensure_anim_running(battery);

    gchar *binary = find_battery_studio();
    if (!binary)
    {
        g_debug("Battery Studio executable not found");
        return FALSE;
    }

    gchar *argv[] = {binary, NULL};
    GError *error = NULL;

    if (!g_spawn_async(NULL, argv, NULL, G_SPAWN_SEARCH_PATH, NULL, NULL, NULL,
                       &error))
    {
        g_warning("Battery Studio launch failed: %s",
                  error ? error->message : "unknown error");
        g_clear_error(&error);
    }

    g_free(binary);
    return FALSE;
}

/* Battery state refresh */

static void update_entry(Battery *battery, BattEntry *entry)
{
    double percentage = 0.0;
    if (get_double(entry->path, "capacity", &percentage) &&
        isfinite(percentage))
    {
        entry->percentage = CLAMP(percentage, 0.0, 100.0);
    }

    char status[64] = {0};
    if (read_property(entry->path, "status", status, sizeof(status)))
    {
        const gboolean is_charging = g_strcmp0(status, "Charging") == 0 ||
                                     g_strcmp0(status, "Full") == 0;

        if (is_charging != entry->charging)
        {
            entry->charging = is_charging;
            battery->ripple_strength =
                MIN(battery->ripple_strength + 1.2, FORCE_MAX);
        }
    }

    gint64 seconds = 0;
    entry->time_to_empty =
        get_int64(entry->path, "TimeToEmpty", &seconds) && seconds > 0
            ? seconds
            : 0;

    seconds = 0;
    entry->time_to_full =
        get_int64(entry->path, "TimeToFull", &seconds) && seconds > 0 ? seconds
                                                                       : 0;
}

/* Short-lived animation */

static gboolean animation_is_active(const Battery *battery)
{
    const gboolean interaction_active =
        battery->interaction_force > ANIM_EPSILON ||
        battery->ripple_strength > ANIM_EPSILON;
    const gboolean level_is_moving =
        fabs(battery->display_pct - battery->percentage) > 0.1;

    /* Charging keeps the wave moving. At 100% the surface is flat. */
    const gboolean charging_animation =
        battery->charging && battery->percentage < 100.0;

    return interaction_active || level_is_moving || charging_animation;
}

gboolean anim_tick(gpointer data)
{
    Battery *battery = data;
    if (!battery || !battery->area)
    {
        if (battery)
            battery->anim_id = 0;
        return G_SOURCE_REMOVE;
    }

    if (!animation_is_active(battery))
    {
        battery->interaction_force = 0.0;
        battery->ripple_strength = 0.0;
        battery->display_pct = battery->percentage;
        battery->anim_id = 0;
        return G_SOURCE_REMOVE;
    }

    battery->phase += WAVE_PHASE_STEP;
    battery->interaction_force *= 0.90;
    battery->ripple_strength *= 0.92;
    battery->display_pct += (battery->percentage - battery->display_pct) * 0.08;

    if (fabs(battery->display_pct - battery->percentage) <= 0.1)
        battery->display_pct = battery->percentage;

    gtk_widget_queue_draw(battery->area);
    return G_SOURCE_CONTINUE;
}

static void ensure_anim_running(Battery *battery)
{
    if (!battery->area || battery->anim_id != 0)
        return;

    battery->anim_id = g_timeout_add(ANIM_MS, anim_tick, battery);
}

/* Polling */

gboolean poll_tick(gpointer data)
{
    Battery *battery = data;
    if (!battery || !battery->batteries)
        return G_SOURCE_CONTINUE;

    enumerate_devices(battery);
    remove_missing_devices(battery);

    for (guint i = 0; i < battery->batteries->len; ++i)
    {
        BattEntry *entry = &g_array_index(battery->batteries, BattEntry, i);
        update_entry(battery, entry);
    }

    aggregate(battery);
    update_tooltip(battery);

    if (animation_is_active(battery))
        ensure_anim_running(battery);

    return G_SOURCE_CONTINUE;
}

/* Device discovery */

static gboolean path_is_battery(const gchar *path)
{
    gchar *type_path = g_build_filename(path, "type", NULL);
    gchar *type = NULL;

    const gboolean is_battery =
        g_file_get_contents(type_path, &type, NULL, NULL) &&
        g_strcmp0(g_strstrip(type), "Battery") == 0;

    g_free(type);
    g_free(type_path);
    return is_battery;
}

static gboolean device_is_already_added(const Battery *battery,
                                        const gchar *path)
{
    for (guint i = 0; i < battery->batteries->len; ++i)
    {
        const BattEntry *entry =
            &g_array_index(battery->batteries, BattEntry, i);

        if (g_strcmp0(entry->path, path) == 0)
            return TRUE;
    }

    return FALSE;
}

static void add_device(Battery *battery, const gchar *path)
{
    if (device_is_already_added(battery, path))
        return;

    BattEntry entry = {0};
    entry.path = g_strdup(path);

    g_array_append_val(battery->batteries, entry);

    BattEntry *added_entry = &g_array_index(battery->batteries, BattEntry,
                                            battery->batteries->len - 1);
    update_entry(battery, added_entry);
}

static void remove_missing_devices(Battery *battery)
{
    for (guint i = battery->batteries->len; i > 0; --i)
    {
        const BattEntry *entry =
            &g_array_index(battery->batteries, BattEntry, i - 1);

        if (!path_is_battery(entry->path))
            g_array_remove_index(battery->batteries, i - 1);
    }
}

void enumerate_devices(Battery *battery)
{
    if (!battery || !battery->batteries)
        return;

    GDir *directory = g_dir_open("/sys/class/power_supply", 0, NULL);
    if (!directory)
        return;

    const gchar *name = NULL;
    while ((name = g_dir_read_name(directory)) != NULL)
    {
        gchar *device_path =
            g_build_filename("/sys/class/power_supply", name, NULL);

        if (path_is_battery(device_path))
            add_device(battery, device_path);

        g_free(device_path);
    }

    g_dir_close(directory);
}
