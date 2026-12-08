#include "../include/templats_and_constants.h"

#include <gtk/gtk.h>

#include <stddef.h>

/* Shared battery lifecycle */

static Battery *battery_create(void)
{
    Battery *battery = g_new0(Battery, 1);
    battery->batteries = g_array_new(FALSE, TRUE, sizeof(BattEntry));
    g_array_set_clear_func(battery->batteries, free_entry);

    return battery;
}

static void battery_stop_source(guint *source_id)
{
    if (*source_id == 0)
        return;

    g_source_remove(*source_id);
    *source_id = 0;
}

static void battery_stop_timers(Battery *battery)
{
    battery_stop_source(&battery->poll_id);
    battery_stop_source(&battery->anim_id);
}

static void on_area_destroy(GtkWidget *widget, gpointer data)
{
    Battery *battery = data;
    if (battery && battery->area == widget)
        battery->area = NULL;
}

#if defined(PLUGIN_IS_WAYBAR)
static void on_container_destroy(GtkWidget *widget, gpointer data)
{
    Battery *battery = data;
    if (battery && battery->container == GTK_BOX(widget))
        battery->container = NULL;
}
#endif

static void battery_release_state(Battery *battery)
{
    if (!battery)
        return;

    battery_stop_timers(battery);

    /* The drawing-area callbacks retain Battery as user data. */
    if (battery->area)
        g_signal_handlers_disconnect_by_data(battery->area, battery);

#if defined(PLUGIN_IS_WAYBAR)
    if (battery->container)
        g_signal_handlers_disconnect_by_data(battery->container, battery);
#endif

    if (battery->batteries)
    {
        g_array_unref(battery->batteries);
        battery->batteries = NULL;
    }
}

static void battery_initialize_state(Battery *battery)
{
    enumerate_devices(battery);
    aggregate(battery);

    /* Skip the fill animation for the initial level. */
    battery->display_pct = battery->percentage;
    update_tooltip(battery);
}

static void battery_start_polling(Battery *battery)
{
    if (battery->poll_id != 0)
        return;

    battery->poll_id = g_timeout_add(SLOW_POLL_MS, poll_tick, battery);
}

static void battery_configure_area(Battery *battery, GtkWidget *area,
                                   gint width, gint height)
{
    g_return_if_fail(battery != NULL);
    g_return_if_fail(GTK_IS_WIDGET(area));

    battery->area = area;

    gtk_widget_set_size_request(area, width, height);
    gtk_widget_add_events(area, GDK_ENTER_NOTIFY_MASK | GDK_BUTTON_PRESS_MASK);
    gtk_widget_set_has_tooltip(area, TRUE);

    g_signal_connect(area, "draw", G_CALLBACK(draw), battery);
    g_signal_connect(area, "enter-notify-event", G_CALLBACK(on_enter), battery);
    g_signal_connect(area, "button-press-event", G_CALLBACK(on_click), battery);
    g_signal_connect(area, "destroy", G_CALLBACK(on_area_destroy), battery);
}

/* XFCE panel plugin */

#if defined(PLUGIN_IS_XFCE)

static void on_plugin_free(XfcePanelPlugin *plugin, gpointer data)
{
    Battery *battery = data;
    if (!battery)
        return;

    /* Also disconnect the size-changed handler before freeing its user data. */
    if (plugin)
        g_signal_handlers_disconnect_by_data(plugin, battery);

    battery_release_state(battery);
    g_free(battery);
}

static gboolean on_size_changed(XfcePanelPlugin *plugin, gint size,
                                gpointer data)
{
    (void)plugin;

    Battery *battery = data;
    if (!battery || !battery->area)
        return FALSE;

    const gint panel_size = MAX(size, 1);
    const gint width = MAX((gint)(panel_size * 1.6), 1);

    gtk_widget_set_size_request(battery->area, width, panel_size);
    return TRUE;
}

static void construct(XfcePanelPlugin *plugin)
{
    g_return_if_fail(XFCE_IS_PANEL_PLUGIN(plugin));

    Battery *battery = battery_create();

    GtkWidget *area = gtk_drawing_area_new();
    battery_configure_area(battery, area, 24, 16);
    gtk_container_add(GTK_CONTAINER(plugin), area);
    xfce_panel_plugin_add_action_widget(plugin, area);

    g_signal_connect(plugin, "size-changed", G_CALLBACK(on_size_changed),
                     battery);
    g_signal_connect(plugin, "free-data", G_CALLBACK(on_plugin_free), battery);

    on_size_changed(plugin, xfce_panel_plugin_get_size(plugin), battery);
    battery_initialize_state(battery);
    battery_start_polling(battery);

    gtk_widget_show_all(GTK_WIDGET(plugin));
}

XFCE_PANEL_PLUGIN_REGISTER(construct)

/* Waybar CFFI module */

#elif defined(PLUGIN_IS_WAYBAR)

const size_t wbcffi_version = 2;

void *wbcffi_init(const wbcffi_init_info *init_info,
                  const wbcffi_config_entry *config_entries,
                  size_t config_entries_len)
{
    (void)config_entries;
    (void)config_entries_len;

    if (!init_info || !init_info->obj || !init_info->get_root_widget)
    {
        g_warning("Waybar battery module received invalid initialization data");
        return NULL;
    }

    GtkContainer *root = init_info->get_root_widget(init_info->obj);
    if (!root || !GTK_IS_CONTAINER(root))
    {
        g_warning("Waybar battery module could not obtain its root container");
        return NULL;
    }

    Battery *battery = battery_create();

    GtkWidget *container = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    battery->container = GTK_BOX(container);
    g_signal_connect(container, "destroy", G_CALLBACK(on_container_destroy),
                     battery);

    gtk_widget_set_name(container, "liquid-battery");
    gtk_widget_set_vexpand(container, FALSE);
    gtk_widget_set_hexpand(container, FALSE);
    gtk_widget_set_halign(container, GTK_ALIGN_CENTER);
    gtk_widget_set_valign(container, GTK_ALIGN_CENTER);

    GtkWidget *area = gtk_drawing_area_new();
    battery_configure_area(battery, area, 42, 25);
    gtk_container_add(GTK_CONTAINER(container), area);
    gtk_container_add(root, container);

    battery_initialize_state(battery);
    battery_start_polling(battery);

    /* Do not show unrelated widgets owned by Waybar's root container. */
    gtk_widget_show_all(container);

    return battery;
}

void wbcffi_deinit(void *instance)
{
    Battery *battery = instance;
    if (!battery)
        return;

    /* Stop callbacks before destroying the widget that owns the drawing area. */
    battery_release_state(battery);

    if (battery->container)
    {
        gtk_widget_destroy(GTK_WIDGET(battery->container));
        battery->container = NULL;
        battery->area = NULL;
    }

    g_free(battery);
}

void wbcffi_update(void *instance)
{
    Battery *battery = instance;
    if (battery && battery->area)
        gtk_widget_queue_draw(battery->area);
}

void wbcffi_refresh(void *instance, int signal)
{
    (void)instance;
    (void)signal;
}

void wbcffi_doaction(void *instance, const char *action_name)
{
    (void)instance;
    (void)action_name;
}

#endif
