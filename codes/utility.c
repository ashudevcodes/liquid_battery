#include "include/templats_and_constants.h"

#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

/* Sysfs battery property parsing and time estimates. */

static gboolean parse_double(const char *text, double *value)
{
    if (!text || !value)
        return FALSE;

    const char *start = text;
    while (g_ascii_isspace(*start))
        ++start;

    errno = 0;
    char *end = NULL;
    const double parsed = g_ascii_strtod(start, &end);

    if (end == start || errno == ERANGE || !isfinite(parsed))
        return FALSE;

    while (g_ascii_isspace(*end))
        ++end;

    if (*end != '\0')
        return FALSE;

    *value = parsed;
    return TRUE;
}

/* Read one sysfs attribute line. */
gboolean read_property(const char *base, const char *name, char *buffer,
                       size_t buffer_size)
{
    if (!base || !name || !buffer || buffer_size == 0 || buffer_size > G_MAXINT)
        return FALSE;

    buffer[0] = '\0';

    gchar *path = g_build_filename(base, name, NULL);
    if (!path)
        return FALSE;

    FILE *file = fopen(path, "r");
    g_free(path);

    if (!file)
        return FALSE;

    gboolean success = fgets(buffer, (int)buffer_size, file) != NULL;

    if (success)
    {
        /* Reject a line that does not fit in the buffer. */
        const size_t length = strlen(buffer);
        const gboolean has_line_ending =
            length > 0 &&
            (buffer[length - 1] == '\n' || buffer[length - 1] == '\r');

        if (!has_line_ending && !feof(file))
        {
            const int next = fgetc(file);
            if (next != EOF && next != '\n')
                success = FALSE;
        }
    }

    fclose(file);

    if (!success)
    {
        buffer[0] = '\0';
        return FALSE;
    }

    /* Remove only line-ending characters; preserve the attribute's contents. */
    size_t length = strlen(buffer);
    while (length > 0 &&
           (buffer[length - 1] == '\n' || buffer[length - 1] == '\r'))
    {
        buffer[--length] = '\0';
    }

    return TRUE;
}

gboolean get_double(const char *path, const char *name, double *out)
{
    if (!path || !name || !out)
        return FALSE;

    char buffer[64];
    double value = 0.0;

    if (!read_property(path, name, buffer, sizeof(buffer)) ||
        !parse_double(buffer, &value))
        return FALSE;

    *out = value;
    return TRUE;
}

static gboolean calculate_duration(double remaining, double rate,
                                   gint64 *seconds_out)
{
    if (!seconds_out || !isfinite(remaining) || !isfinite(rate) ||
        remaining < 0.0 || rate <= 0.0)
        return FALSE;

    /* Sysfs energy/power or charge/current ratios are expressed in hours. */
    const long double seconds =
        ((long double)remaining / (long double)rate) * 3600.0L;

    if (!isfinite((double)seconds) || seconds > (long double)G_MAXINT64)
        return FALSE;

    *seconds_out = (gint64)seconds;
    return TRUE;
}

static gboolean estimate_time_from_energy(const char *path, gboolean to_full,
                                          gint64 *seconds_out)
{
    double energy_now = 0.0;
    double rate = 0.0;

    if (!get_double(path, "energy_now", &energy_now) ||
        !get_double(path, "power_now", &rate))
        return FALSE;

    if (to_full)
    {
        double energy_full = 0.0;
        if (!get_double(path, "energy_full", &energy_full))
            return FALSE;

        return calculate_duration(MAX(energy_full - energy_now, 0.0),
                                  fabs(rate), seconds_out);
    }

    return calculate_duration(energy_now, fabs(rate), seconds_out);
}

static gboolean estimate_time_from_charge(const char *path, gboolean to_full,
                                          gint64 *seconds_out)
{
    double charge_now = 0.0;
    double rate = 0.0;

    if (!get_double(path, "charge_now", &charge_now) ||
        !get_double(path, "current_now", &rate))
        return FALSE;

    if (to_full)
    {
        double charge_full = 0.0;
        if (!get_double(path, "charge_full", &charge_full))
            return FALSE;

        return calculate_duration(MAX(charge_full - charge_now, 0.0),
                                  fabs(rate), seconds_out);
    }

    return calculate_duration(charge_now, fabs(rate), seconds_out);
}

/* Estimate seconds until empty or full. Energy/power is preferred; charge/current
 * is the fallback. */
gboolean get_int64(const char *path, const char *name, gint64 *out)
{
    if (!path || !name || !out)
        return FALSE;

    gboolean to_full;
    if (g_strcmp0(name, "TimeToEmpty") == 0)
    {
        to_full = FALSE;
    }
    else if (g_strcmp0(name, "TimeToFull") == 0)
    {
        to_full = TRUE;
    }
    else
    {
        return FALSE;
    }

    gint64 seconds = 0;
    gboolean available = estimate_time_from_energy(path, to_full, &seconds);

    if (!available)
        available = estimate_time_from_charge(path, to_full, &seconds);

    if (!available)
        return FALSE;

    *out = seconds;
    return TRUE;
}

void free_entry(gpointer data)
{
    BattEntry *entry = data;
    if (!entry)
        return;

    g_clear_pointer(&entry->path, g_free);
}
