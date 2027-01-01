// GStreamer for Blood: its messages, structures and GObject values are only reachable from C.
#define _GNU_SOURCE
#include <gst/gst.h>
#include <math.h>
#include <string.h>

static size_t copy(char *dst, size_t cap, const char *src) {
    size_t n = strnlen(src, cap);
    memcpy(dst, src, n);
    return n;
}

bool actas_gst_init(void) { return gst_init_check(nullptr, nullptr, nullptr); }

bool actas_gst_has(const char *element) {
    GstElementFactory *f = gst_element_factory_find(element);
    if (f) gst_object_unref(f);
    return f;
}

GstClockTime actas_gst_now(void) {
    GstClock *clock = gst_system_clock_obtain();
    GstClockTime t = gst_clock_get_time(clock);
    gst_object_unref(clock);
    return t;
}

// Builds a pipeline on the system clock. Two pipelines with the same `base` share a time line. On
// failure returns null and leaves the reason in `err`.
GstElement *actas_gst_build(const char *desc, GstClockTime base, char *err, size_t cap, size_t *err_len) {
    GError *e = nullptr;
    GstElement *p = gst_parse_launch(desc, &e);
    if (e) {
        *err_len = copy(err, cap, e->message);
        g_error_free(e);
        if (p) gst_object_unref(gst_object_ref_sink(p));
        return nullptr;
    }
    gst_object_ref_sink(p);
    GstClock *clock = gst_system_clock_obtain();
    gst_pipeline_use_clock(GST_PIPELINE(p), clock);
    gst_object_unref(clock);
    gst_element_set_start_time(p, GST_CLOCK_TIME_NONE);
    gst_element_set_base_time(p, base);
    return p;
}

bool actas_gst_play(GstElement *p, bool playing) {
    return gst_element_set_state(p, playing ? GST_STATE_PLAYING : GST_STATE_PAUSED) != GST_STATE_CHANGE_FAILURE;
}

// End of stream, so that muxers and WAV headers are finished.
void actas_gst_finish(GstElement *p) { gst_element_send_event(p, gst_event_new_eos()); }

void actas_gst_free(GstElement *p) {
    gst_element_set_state(p, GST_STATE_NULL);
    gst_object_unref(p);
}

int64_t actas_gst_running_ms(GstElement *p) {
    GstClockTime t = gst_element_get_current_running_time(p);
    return GST_CLOCK_TIME_IS_VALID(t) ? (int64_t)GST_TIME_AS_MSECONDS(t) : 0;
}

static double peak_db(const GstStructure *s) {
    double db = -200;
    const GValue *peak = gst_structure_get_value(s, "peak");
    G_GNUC_BEGIN_IGNORE_DEPRECATIONS
    const GValueArray *a = peak ? g_value_get_boxed(peak) : nullptr;
    for (guint i = 0; a && i < a->n_values; i++) db = MAX(db, g_value_get_double(&a->values[i]));
    G_GNUC_END_IGNORE_DEPRECATIONS
    return db;
}

// Drains the bus, waiting up to `timeout_ms` for the end. Leaves the highest peak levels (dB) of the
// elements whose name starts with `mic` and of the others. Returns 0 while it runs, 1 at the end of
// the stream and 2 on failure, with the reason in `err`.
int actas_gst_poll(GstElement *p, uint32_t timeout_ms, double *mic, double *system, char *err, size_t cap, size_t *err_len) {
    GstBus *bus = gst_element_get_bus(p);
    const gint64 deadline = g_get_monotonic_time() + timeout_ms * (gint64)1000;
    GstMessage *m;
    int state = 0;
    while (!state && (m = gst_bus_timed_pop_filtered(bus, MAX(deadline - g_get_monotonic_time(), 0) * GST_USECOND,
                                                     GST_MESSAGE_ELEMENT | GST_MESSAGE_ERROR | GST_MESSAGE_EOS))) {
        const char *name = GST_MESSAGE_SRC_NAME(m);
        const GstStructure *s = gst_message_get_structure(m);
        if (GST_MESSAGE_TYPE(m) == GST_MESSAGE_EOS) state = 1;
        else if (GST_MESSAGE_TYPE(m) == GST_MESSAGE_ERROR) {
            GError *e = nullptr;
            gst_message_parse_error(m, &e, nullptr);
            char *text = g_strdup_printf("%s: %s", name, e->message);
            *err_len = copy(err, cap, text);
            g_free(text);
            g_error_free(e);
            state = 2;
        } else if (s && gst_structure_has_name(s, "level")) {
            double *loudest = g_str_has_prefix(name, "mic") ? mic : system;
            *loudest = fmax(*loudest, peak_db(s)); // NaN, the initial value, loses.
        }
        gst_message_unref(m);
    }
    gst_object_unref(bus);
    return state;
}
