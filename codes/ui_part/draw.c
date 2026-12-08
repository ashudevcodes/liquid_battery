#include "../include/templats_and_constants.h"

#include <gtk/gtk.h>

#include <math.h>

/* Rendering tunables */

#define SQUIRCLE_N 1.6
#define SHOW_VALUE_BELOW 50.0
#define SHIMMER_SPEED 0.5
#define VALUE_FONT "AdwaitaSans"

#define LAPTOP_ASPECT 1.6
#define SCREEN_W_FRAC 0.80
#define SCREEN_H_FRAC 0.72
#define HINGE_GAP_FRAC 0.035

#define ICON_MARGIN_X 4.0
#define ICON_MARGIN_Y 7.0
#define SCREEN_INSET 1.5
#define MIN_ICON_SIZE 8.0

/* Small rendering data types */

typedef struct
{
    double r;
    double g;
    double b;
} Rgb;

typedef struct
{
    double width;
    double height;
    double base_y;
    double amplitude;
    double phase;
} Wave;

typedef struct
{
    gboolean is_bolt;
    char label[8];
    double center_x;
    double center_y;
    double size;
} Glyph;

typedef struct
{
    double origin_x;
    double origin_y;
    double icon_width;
    double icon_height;

    double screen_x;
    double screen_y;
    double screen_width;
    double screen_height;
    double screen_radius;

    double chamber_x;
    double chamber_y;
    double chamber_width;
    double chamber_height;
    double chamber_radius;

    double deck_y;
    double deck_height;
} IconLayout;

static const Rgb COLOR_WHITE = {1.0, 1.0, 1.0};
static const Rgb COLOR_BLACK = {0.0, 0.0, 0.0};

/* Generic colour and numeric helpers */

static double clamp_percentage(double percentage)
{
    if (!isfinite(percentage))
        return 0.0;

    return CLAMP(percentage, 0.0, 100.0);
}

/* Use display_pct while it animates, falling back to the real percentage. */
static double battery_display_percentage(const Battery *battery)
{
    const double percentage = isfinite(battery->display_pct)
                                  ? battery->display_pct
                                  : battery->percentage;

    return clamp_percentage(percentage);
}

static double animation_phase(const Battery *battery)
{
    if (!isfinite(battery->phase))
        return 0.0;

    /* Bound the rendered phase; the stored phase itself keeps growing. */
    return remainder(battery->phase, 4.0 * G_PI);
}

static Rgb rgb_mix(Rgb from, Rgb to, double amount)
{
    const double t = CLAMP(amount, 0.0, 1.0);

    return (Rgb){
        .r = from.r + (to.r - from.r) * t,
        .g = from.g + (to.g - from.g) * t,
        .b = from.b + (to.b - from.b) * t,
    };
}

static void set_source_rgba(cairo_t *cr, Rgb color, double alpha)
{
    cairo_set_source_rgba(cr, color.r, color.g, color.b, alpha);
}

static void add_color_stop(cairo_pattern_t *pattern, double offset, Rgb color,
                           double alpha)
{
    cairo_pattern_add_color_stop_rgba(pattern, offset, color.r, color.g,
                                      color.b, alpha);
}

static double fraction(double value) { return value - floor(value); }

/* Signed power keeps the superellipse symmetric in all four quadrants. */
static double signed_power(double value, double exponent)
{
    return copysign(pow(fabs(value), exponent), value);
}

/* Shared path construction */

/* Approximate a superellipse corner with samples concentrated near its ends.
 * SQUIRCLE_N == 2 produces a circle; larger values produce squarer corners. */
static void append_squircle(cairo_t *cr, double x, double y, double width,
                            double height, double radius)
{
    if (width <= 0.0 || height <= 0.0)
    {
        cairo_new_sub_path(cr);
        return;
    }

    cairo_new_path(cr);
    radius = CLAMP(radius, 0.0, MIN(width, height) * 0.5);

    if (radius <= 0.0)
    {
        cairo_rectangle(cr, x, y, width, height);
        return;
    }

    const double exponent = 2.0 / SQUIRCLE_N;
    const int corner_steps = 12;

    const double center_x[4] = {
        x + width - radius,
        x + width - radius,
        x + radius,
        x + radius,
    };
    const double center_y[4] = {
        y + radius,
        y + height - radius,
        y + height - radius,
        y + radius,
    };

    cairo_new_sub_path(cr);

    for (int corner = 0; corner < 4; ++corner)
    {
        const double start_angle = -G_PI / 2.0 + corner * (G_PI / 2.0);

        for (int step = 0; step <= corner_steps; ++step)
        {
            /* Cluster samples around the ends of each quarter-corner. */
            const double progress =
                0.5 - 0.5 * cos(G_PI * (double)step / corner_steps);
            const double angle = start_angle + (G_PI / 2.0) * progress;

            const double point_x =
                center_x[corner] + radius * signed_power(cos(angle), exponent);
            const double point_y =
                center_y[corner] + radius * signed_power(sin(angle), exponent);

            if (corner == 0 && step == 0)
                cairo_move_to(cr, point_x, point_y);
            else
                cairo_line_to(cr, point_x, point_y);
        }
    }

    cairo_close_path(cr);
}

static cairo_pattern_t *create_vertical_gradient(double top, double bottom)
{
    return cairo_pattern_create_linear(0.0, top, 0.0, bottom);
}

/* Battery colour */

static Rgb battery_tint(gboolean charging, double percentage)
{
    const Rgb gray_low = {0.52, 0.52, 0.52};
    const Rgb gray_high = {0.62, 0.62, 0.62};
    const Rgb amber = {1.00, 0.60, 0.20};
    const Rgb red = {1.00, 0.30, 0.30};

    percentage = clamp_percentage(percentage);

    if (charging)
    {
        return (Rgb){
            .r = 0.20,
            .g = 0.75 + 0.10 * (percentage / 100.0),
            .b = 0.25,
        };
    }

    if (percentage >= LOW_BATTERY_PCT)
        return rgb_mix(gray_low, gray_high,
                       (percentage - LOW_BATTERY_PCT) /
                           (100.0 - LOW_BATTERY_PCT));

    if (percentage >= 10.0)
        return rgb_mix(amber, gray_low, (percentage - 10.0) / 10.0);

    return rgb_mix(red, amber, percentage / 10.0);
}

/* Liquid surface */

static double wave_surface_y(const Wave *wave, double normalized_x,
                             double phase_shift, double amplitude_scale,
                             double lift)
{
    const double oscillation =
        sin(normalized_x * 2.0 * G_PI + wave->phase + phase_shift);

    return wave->base_y - lift +
           oscillation * wave->amplitude * amplitude_scale;
}

/* Closed path covering the area below the liquid surface. */
static void append_wave_fill_path(cairo_t *cr, const Wave *wave,
                                  double phase_shift, double amplitude_scale,
                                  double lift)
{
    const int sample_count = 40;

    cairo_new_path(cr);
    cairo_move_to(
        cr, 0.0, wave_surface_y(wave, 0.0, phase_shift, amplitude_scale, lift));

    for (int sample = 1; sample <= sample_count; ++sample)
    {
        const double normalized_x = (double)sample / sample_count;
        const double x = normalized_x * wave->width;
        const double y = wave_surface_y(wave, normalized_x, phase_shift,
                                        amplitude_scale, lift);
        cairo_line_to(cr, x, y);
    }

    cairo_line_to(cr, wave->width, wave->height + 1.0);
    cairo_line_to(cr, 0.0, wave->height + 1.0);
    cairo_close_path(cr);
}

/* Open path following only the waterline. */
static void append_wave_stroke_path(cairo_t *cr, const Wave *wave)
{
    const int sample_count = 40;

    cairo_new_path(cr);
    cairo_move_to(cr, 0.0, wave_surface_y(wave, 0.0, 0.0, 1.0, 0.0));

    for (int sample = 1; sample <= sample_count; ++sample)
    {
        const double normalized_x = (double)sample / sample_count;
        cairo_line_to(cr, normalized_x * wave->width,
                      wave_surface_y(wave, normalized_x, 0.0, 1.0, 0.0));
    }
}

static void draw_bubble(cairo_t *cr, double x, double y, double radius,
                        double opacity)
{
    cairo_set_source_rgba(cr, 1.0, 1.0, 1.0, opacity * 0.55);
    cairo_arc(cr, x, y, radius, 0.0, 2.0 * G_PI);
    cairo_fill(cr);

    cairo_set_source_rgba(cr, 1.0, 1.0, 1.0, opacity);
    cairo_arc(cr, x - radius * 0.25, y - radius * 0.25, radius * 0.30, 0.0,
              2.0 * G_PI);
    cairo_fill(cr);
}

/* Foreground glyph */

static void append_glyph_path(cairo_t *cr, const Glyph *glyph)
{
    cairo_new_path(cr);

    if (glyph->is_bolt)
    {
        static const double bolt_points[6][2] = {
            {0.10, -0.50}, {-0.30, 0.08}, {-0.02, 0.08},
            {-0.10, 0.50}, {0.30, -0.10}, {0.02, -0.10},
        };

        for (int point = 0; point < 6; ++point)
        {
            const double x =
                glyph->center_x + bolt_points[point][0] * glyph->size;
            const double y =
                glyph->center_y + bolt_points[point][1] * glyph->size;

            if (point == 0)
                cairo_move_to(cr, x, y);
            else
                cairo_line_to(cr, x, y);
        }

        cairo_close_path(cr);
        return;
    }

    cairo_select_font_face(cr, VALUE_FONT, CAIRO_FONT_SLANT_NORMAL,
                           CAIRO_FONT_WEIGHT_BOLD);
    cairo_set_font_size(cr, glyph->size);

    cairo_text_extents_t extents;
    cairo_text_extents(cr, glyph->label, &extents);

    const double x = glyph->center_x - extents.width * 0.5 - extents.x_bearing;
    const double y = glyph->center_y - extents.height * 0.5 - extents.y_bearing;

    cairo_move_to(cr, x, y);
    cairo_text_path(cr, glyph->label);
}

/* A dark outline keeps the white glyph readable over both glass and liquid. */
static void paint_glyph(cairo_t *cr, const Glyph *glyph)
{
    append_glyph_path(cr, glyph);
    cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);

    cairo_set_source_rgba(cr, 0.04, 0.05, 0.08, 0.80);
    cairo_set_line_width(cr, 1.0);
    cairo_stroke_preserve(cr);

    cairo_set_source_rgba(cr, 1.0, 1.0, 1.0, 0.98);
    cairo_fill(cr);
}

/* Laptop deck */

static void draw_keyboard_deck(cairo_t *cr, double x, double y, double width,
                               double height, gboolean charging, Rgb tint,
                               double percentage)
{
    if (width <= 0.0 || height <= 0.0)
        return;

    const gboolean illuminated = charging || percentage >= 99.5;
    const Rgb glow = rgb_mix(tint, COLOR_WHITE, 0.28);

    cairo_save(cr);
    cairo_translate(cr, x, y);

    /* Clip every deck detail to the rounded body silhouette. */
    append_squircle(cr, 0.0, 0.0, width, height, height * 0.5);
    cairo_clip(cr);

    cairo_pattern_t *pattern = create_vertical_gradient(0.0, height);

    if (illuminated)
    {
        add_color_stop(pattern, 0.0, rgb_mix(glow, COLOR_WHITE, 0.25), 0.95);
        add_color_stop(pattern, 1.0, glow, 0.95);
    }
    else
    {
        cairo_pattern_add_color_stop_rgba(pattern, 0.0, 0.36, 0.37, 0.45, 0.90);
        cairo_pattern_add_color_stop_rgba(pattern, 1.0, 0.20, 0.21, 0.27, 0.90);
    }

    cairo_set_source(cr, pattern);
    cairo_paint(cr);
    cairo_pattern_destroy(pattern);

    /* Battery colour spilling onto the deck. */
    if (!illuminated && percentage > 0.0)
    {
        pattern = create_vertical_gradient(0.0, height * 0.85);
        add_color_stop(pattern, 0.0, tint, 0.28 * percentage / 100.0);
        add_color_stop(pattern, 1.0, tint, 0.0);

        cairo_set_source(cr, pattern);
        cairo_paint(cr);
        cairo_pattern_destroy(pattern);
    }

    /* Thumb notch on the front edge; the clip hides its lower half. */
    {
        const double notch_width = MIN(width * 0.22, 7.0);
        const double notch_height = height * 0.45;
        const double notch_x = (width - notch_width) * 0.5;

        append_squircle(cr, notch_x, height - notch_height, notch_width,
                        notch_height * 2.0, notch_height);
        cairo_set_source_rgba(cr, 0.0, 0.0, 0.0, illuminated ? 0.18 : 0.32);
        cairo_fill(cr);
    }

    cairo_restore(cr);

    /* Fine highlight along the top and front edges. */
    cairo_save(cr);
    cairo_translate(cr, x, y);

    append_squircle(cr, 0.5, 0.5, width - 1.0, height - 1.0,
                    MAX(height * 0.5 - 0.5, 0.5));

    pattern = create_vertical_gradient(0.0, height);
    add_color_stop(pattern, 0.0, COLOR_WHITE, illuminated ? 0.55 : 0.42);
    add_color_stop(pattern, 1.0, COLOR_WHITE, 0.10);

    cairo_set_source(cr, pattern);
    cairo_set_line_width(cr, 0.8);
    cairo_stroke(cr);
    cairo_pattern_destroy(pattern);

    cairo_restore(cr);
}

/* Laptop display shell */

static void draw_display_back(cairo_t *cr, double x, double y, double width,
                              double height, double radius)
{
    if (width <= 0.0 || height <= 0.0)
        return;

    cairo_save(cr);
    cairo_translate(cr, x, y);

    /* Slight downward offset creates the contact shadow. */
    append_squircle(cr, 0.0, 0.8, width, height, radius);
    cairo_set_source_rgba(cr, 0.0, 0.0, 0.0, 0.30);
    cairo_fill(cr);

    append_squircle(cr, 0.0, 0.0, width, height, radius);
    cairo_pattern_t *pattern = create_vertical_gradient(0.0, height);
    cairo_pattern_add_color_stop_rgba(pattern, 0.0, 0.17, 0.18, 0.24, 0.80);
    cairo_pattern_add_color_stop_rgba(pattern, 1.0, 0.07, 0.08, 0.11, 0.82);

    cairo_set_source(cr, pattern);
    cairo_fill(cr);
    cairo_pattern_destroy(pattern);

    cairo_restore(cr);
}

static void draw_display_rim(cairo_t *cr, double x, double y, double width,
                             double height, double radius, gboolean charging,
                             Rgb tint)
{
    if (width <= 1.0 || height <= 1.0)
        return;

    cairo_save(cr);
    cairo_translate(cr, x, y);

    const Rgb rim_color =
        charging ? rgb_mix(COLOR_WHITE, tint, 0.55) : COLOR_WHITE;

    append_squircle(cr, 0.5, 0.5, width - 1.0, height - 1.0,
                    MAX(radius - 0.5, 0.0));

    cairo_pattern_t *pattern = create_vertical_gradient(0.0, height);
    add_color_stop(pattern, 0.00, rim_color, 0.60);
    add_color_stop(pattern, 0.45, rim_color, 0.14);
    add_color_stop(pattern, 1.00, rim_color, 0.30);

    cairo_set_source(cr, pattern);
    cairo_set_line_width(cr, 0.9);
    cairo_stroke(cr);
    cairo_pattern_destroy(pattern);

    cairo_restore(cr);
}

/* Battery display contents */

static double liquid_amplitude(const Battery *battery, double percentage,
                               double height)
{
    double amplitude = 0.22;

    if (battery->charging && percentage < 100.0)
        amplitude += 1.6 * (1.0 - percentage / 100.0);

    if (isfinite(battery->interaction_force))
        amplitude += MAX(battery->interaction_force, 0.0) * 2.0;

    if (isfinite(battery->ripple_strength))
        amplitude += MAX(battery->ripple_strength, 0.0) * 2.0;

    amplitude *= CLAMP((100.0 - percentage) / 8.0, 0.0, 1.0);

    return MIN(amplitude, height * 0.18);
}

static void draw_charging_details(cairo_t *cr, const Wave *wave, double phase)
{
    const double turns = phase / (2.0 * G_PI);

    /* Two small bubbles rise through the liquid. */
    for (int bubble = 0; bubble < 2; ++bubble)
    {
        const double progress = fraction(turns * 0.35 + bubble * 0.5);
        const double x = wave->width * (0.28 + 0.40 * bubble) +
                         sin(phase * 0.5 + bubble * 2.0) * 0.6;
        const double surface_y =
            wave_surface_y(wave, x / wave->width, 0.0, 1.0, 0.0);
        const double y = (wave->height - 0.8) -
                         progress * ((wave->height - 0.8) - surface_y);

        draw_bubble(cr, x, y, 0.5 + 0.1 * bubble, 0.45 * sin(G_PI * progress));
    }

    /* A narrow diagonal highlight moves across the liquid. */
    {
        const double band_width = wave->width * 0.20;
        const double sweep = fraction(turns * SHIMMER_SPEED);
        const double start_x =
            -band_width + (wave->width + 2.0 * band_width) * sweep;

        cairo_save(cr);
        cairo_translate(cr, start_x, wave->height * 0.5);
        cairo_rotate(cr, 0.42);

        cairo_pattern_t *pattern =
            cairo_pattern_create_linear(-band_width, 0.0, band_width, 0.0);
        add_color_stop(pattern, 0.0, COLOR_WHITE, 0.0);
        add_color_stop(pattern, 0.5, COLOR_WHITE, 0.38);
        add_color_stop(pattern, 1.0, COLOR_WHITE, 0.0);

        cairo_set_source(cr, pattern);
        cairo_rectangle(cr, -band_width, -wave->height * 2.0, band_width * 2.0,
                        wave->height * 4.0);
        cairo_fill(cr);
        cairo_pattern_destroy(pattern);

        cairo_restore(cr);
    }
}

static void draw_glass_gloss(cairo_t *cr, double width, double height)
{
    const double gloss_height = height * 0.40;
    const double horizontal_inset = height * 0.16;

    append_squircle(cr, horizontal_inset, 0.6, width - horizontal_inset * 2.0,
                    gloss_height, height * 0.20);

    cairo_pattern_t *pattern =
        create_vertical_gradient(0.6, 0.6 + gloss_height);
    add_color_stop(pattern, 0.0, COLOR_WHITE, 0.22);
    add_color_stop(pattern, 1.0, COLOR_WHITE, 0.03);

    cairo_set_source(cr, pattern);
    cairo_fill(cr);
    cairo_pattern_destroy(pattern);
}

static void draw_battery_glyph(cairo_t *cr, double width, double height,
                               gboolean charging, double percentage)
{
    Glyph glyph = {
        .is_bolt = FALSE,
        .label = {0},
        .center_x = width * 0.5,
        .center_y = height * 0.5,
        .size = 0.0,
    };

    gboolean visible = FALSE;

    if (charging)
    {
        glyph.is_bolt = TRUE;
        glyph.size = height * 0.72;
        visible = TRUE;
    }
    else if (percentage < SHOW_VALUE_BELOW)
    {
        g_snprintf(glyph.label, sizeof(glyph.label), "%.0f", percentage);
        glyph.size = MIN(8.0, height * 0.80);
        visible = TRUE;
    }

    if (visible)
        paint_glyph(cr, &glyph);
}

static void draw_battery_chamber(cairo_t *cr, const Battery *battery,
                                 double percentage, double x, double y,
                                 double width, double height, double radius)
{
    if (width <= 0.0 || height <= 0.0)
        return;

    const double fill_height = height * percentage / 100.0;
    const double phase = animation_phase(battery);
    const gboolean low_battery =
        !battery->charging && percentage < LOW_BATTERY_PCT;

    const Rgb base_color = battery_tint(battery->charging, percentage);
    const Rgb surface_color =
        rgb_mix(base_color, COLOR_WHITE, low_battery ? 0.22 : 0.16);
    const Rgb deep_color = rgb_mix(base_color, COLOR_BLACK, 0.22);

    const Wave wave = {
        .width = width,
        .height = height,
        .base_y = height - fill_height,
        .amplitude = liquid_amplitude(battery, percentage, height),
        .phase = phase,
    };

    cairo_save(cr);
    cairo_translate(cr, x, y);

    append_squircle(cr, 0.0, 0.0, width, height, radius);
    cairo_clip(cr);

    /* Dark glass behind the liquid. */
    {
        cairo_pattern_t *pattern = create_vertical_gradient(0.0, height);
        cairo_pattern_add_color_stop_rgba(pattern, 0.0, 0.02, 0.03, 0.05, 0.55);
        cairo_pattern_add_color_stop_rgba(pattern, 1.0, 0.10, 0.11, 0.16, 0.55);

        cairo_set_source(cr, pattern);
        cairo_paint(cr);
        cairo_pattern_destroy(pattern);
    }

    if (fill_height > 0.0)
    {
        /* Rear wave: softer and slightly out of phase with the main surface. */
        append_wave_fill_path(cr, &wave, 2.1, 0.8, 0.5);
        set_source_rgba(cr, surface_color, 0.38);
        cairo_fill(cr);

        /* Main liquid body, shaded from its surface toward the bottom. */
        append_wave_fill_path(cr, &wave, 0.0, 1.0, 0.0);
        {
            cairo_pattern_t *pattern =
                create_vertical_gradient(wave.base_y - wave.amplitude, height);
            add_color_stop(pattern, 0.0, surface_color, 1.0);
            add_color_stop(pattern, 1.0, deep_color, 1.0);

            cairo_set_source(cr, pattern);
            cairo_fill(cr);
            cairo_pattern_destroy(pattern);
        }

        /* Keep bubbles and shimmer inside the liquid. */
        if (battery->charging)
        {
            cairo_save(cr);
            append_wave_fill_path(cr, &wave, 0.0, 1.0, 0.0);
            cairo_clip(cr);

            draw_charging_details(cr, &wave, phase);
            cairo_restore(cr);
        }

        /* Waterline: soft glow and a bright edge. */
        append_wave_stroke_path(cr, &wave);
        set_source_rgba(cr, surface_color, 0.16);
        cairo_set_line_width(cr, 2.2);
        cairo_stroke_preserve(cr);

        cairo_set_source_rgba(cr, 1.0, 1.0, 1.0, 0.55);
        cairo_set_line_width(cr, 0.6);
        cairo_stroke(cr);
    }

    draw_glass_gloss(cr, width, height);
    draw_battery_glyph(cr, width, height, battery->charging, percentage);

    cairo_restore(cr);
}

/* Icon geometry */

static gboolean calculate_icon_layout(double width, double height,
                                      IconLayout *layout)
{
    if (width <= 0.0 || height <= 0.0)
        return FALSE;

    const double available_width = MAX(width - ICON_MARGIN_X, 0.0);
    const double available_height = MAX(height - ICON_MARGIN_Y, 0.0);
    const double icon_height =
        MIN(available_height, available_width / LAPTOP_ASPECT);
    const double icon_width = icon_height * LAPTOP_ASPECT;

    if (icon_height < MIN_ICON_SIZE || icon_width < MIN_ICON_SIZE)
        return FALSE;

    const double origin_x = (width - icon_width) * 0.5;
    const double origin_y = (height - icon_height) * 0.5;

    const double screen_height = icon_height * SCREEN_H_FRAC;
    const double screen_width = icon_width * SCREEN_W_FRAC;
    const double screen_x = origin_x + (icon_width - screen_width) * 0.5;
    const double screen_y = origin_y;

    const double hinge_gap = icon_height * HINGE_GAP_FRAC;
    const double deck_height = icon_height - screen_height - hinge_gap;
    const double deck_y = origin_y + screen_height + hinge_gap;
    const double screen_radius = screen_height * 0.22;

    const double chamber_x = screen_x + SCREEN_INSET;
    const double chamber_y = screen_y + SCREEN_INSET;
    const double chamber_width = screen_width - SCREEN_INSET * 2.0;
    const double chamber_height = screen_height - SCREEN_INSET * 2.0;
    const double chamber_radius = MAX(screen_radius - SCREEN_INSET, 1.0);

    if (deck_height <= 0.0 || chamber_width <= 0.0 || chamber_height <= 0.0)
        return FALSE;

    *layout = (IconLayout){
        .origin_x = origin_x,
        .origin_y = origin_y,
        .icon_width = icon_width,
        .icon_height = icon_height,
        .screen_x = screen_x,
        .screen_y = screen_y,
        .screen_width = screen_width,
        .screen_height = screen_height,
        .screen_radius = screen_radius,
        .chamber_x = chamber_x,
        .chamber_y = chamber_y,
        .chamber_width = chamber_width,
        .chamber_height = chamber_height,
        .chamber_radius = chamber_radius,
        .deck_y = deck_y,
        .deck_height = deck_height,
    };

    return TRUE;
}

/* GTK drawing callback */

gboolean draw(GtkWidget *widget, cairo_t *cr, gpointer data)
{
    const Battery *battery = data;

    if (!widget || !cr || !battery)
        return TRUE;

    const double width = (double)gtk_widget_get_allocated_width(widget);
    const double height = (double)gtk_widget_get_allocated_height(widget);

    IconLayout layout;
    if (!calculate_icon_layout(width, height, &layout))
        return TRUE;

    const double percentage = battery_display_percentage(battery);
    const Rgb tint = battery_tint(battery->charging, percentage);

    /* Draw the deck first so the display's shadow sits naturally above it. */
    draw_keyboard_deck(cr, layout.origin_x, layout.deck_y, layout.icon_width,
                       layout.deck_height, battery->charging, tint, percentage);

    draw_display_back(cr, layout.screen_x, layout.screen_y, layout.screen_width,
                      layout.screen_height, layout.screen_radius);

    draw_battery_chamber(cr, battery, percentage, layout.chamber_x,
                         layout.chamber_y, layout.chamber_width,
                         layout.chamber_height, layout.chamber_radius);

    draw_display_rim(cr, layout.screen_x, layout.screen_y, layout.screen_width,
                     layout.screen_height, layout.screen_radius,
                     battery->charging, tint);

    return TRUE;
}
