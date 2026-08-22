#include "./templats_and_constants.h"

gboolean read_property ( const char *base, char *buf, const char *name, size_t sz) {
  char path[512];
  snprintf( path, sizeof(path), "%s/%s", base, name);
  FILE *f = fopen(path, "r");

  if (!f){
	return FALSE;
  }

  gboolean ok = fgets(buf, sz, f) != NULL;
  fclose(f);

  if (!ok) {
	return FALSE;
  }

  buf[strcspn(buf, "\n")] = 0;

  return TRUE;
}


gboolean get_double( char *proxy, const char *name, double *out) {
  char buf[64];

  if (!read_property( proxy, buf, name, sizeof(buf))){
	return FALSE;
  }

  *out = g_ascii_strtod( buf, NULL );

  return TRUE;
}


gboolean get_uint( char *proxy, const char *name, guint *out) {
  char buf[64];

  if (!read_property( proxy, buf, name, sizeof(buf))){
	return FALSE;
  }

  *out = (guint)g_ascii_strtoull( buf, NULL, 10);

  return TRUE;
}


gboolean get_int64( char *proxy, const char *name, gint64 *out) {
  double energy;
  double power;

  if ( g_strcmp0( name, "TimeToEmpty") == 0) {

	if ( !get_double( proxy, "energy_now", &energy))
	  return FALSE;

	if ( !get_double( proxy, "power_now", &power))
	  return FALSE;

	if (power <= 0)
	  return FALSE;

	*out = (gint64)( (energy / power) * 3600);

	return TRUE;
  }

  if ( g_strcmp0( name, "TimeToFull") == 0) {

	double full;

	if ( !get_double( proxy, "energy_now", &energy))
	  return FALSE;

	if ( !get_double( proxy, "energy_full", &full))
	  return FALSE;

	if ( !get_double( proxy, "power_now", &power))
	  return FALSE;

	if (power <= 0)
	  return FALSE;

	*out = (gint64)( ((full - energy) / power) * 3600);

	return TRUE;
  }

  return FALSE;
}

void free_entry( gpointer p) {
  BattEntry *e = p;

  if (e->proxy){
	g_free( e->proxy);
  }
}

#if defined(PLUGIN_IS_XFCE)

static void on_plugin_free(XfcePanelPlugin *plugin, gpointer data) {
  Battery *b = data;

  if (b->tick_id) {
	g_source_remove(b->tick_id);
	b->tick_id = 0;
  }

  if (b->batteries) {
	g_array_free(b->batteries, TRUE);
	b->batteries = NULL;
  }

  if (b->upower) {
	g_object_unref(b->upower);
	b->upower = NULL;
  }

  g_free(b);
}

static void on_size_changed(XfcePanelPlugin *plugin, gint size, gpointer data) {
  Battery *b = data;
  int w = (int)(size * 1.6);
  gtk_widget_set_size_request(b->area, w, size);
}

#endif
