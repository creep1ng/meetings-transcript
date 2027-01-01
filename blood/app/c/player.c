// Playback with GStreamer: a pipeline that starts paused, with seeking.
#include <gst/gst.h>

GstElement *actas_player_open(const char *desc) {
    if (!gst_init_check(nullptr, nullptr, nullptr)) return nullptr;
    GError *e = nullptr;
    GstElement *p = gst_parse_launch(desc, &e);
    if (p) gst_object_ref_sink(p);
    if (!e && p && gst_element_set_state(p, GST_STATE_PAUSED) != GST_STATE_CHANGE_FAILURE) {
        // Seeking needs a pipeline that has already read its files.
        gst_element_get_state(p, nullptr, nullptr, 2 * GST_SECOND);
        return p;
    }
    g_clear_error(&e);
    if (p) {
        gst_element_set_state(p, GST_STATE_NULL);
        gst_object_unref(p);
    }
    return nullptr;
}

void actas_player_run(GstElement *p, bool playing) { gst_element_set_state(p, playing ? GST_STATE_PLAYING : GST_STATE_PAUSED); }

void actas_player_seek(GstElement *p, int64_t ms) {
    gst_element_seek_simple(p, GST_FORMAT_TIME, GST_SEEK_FLAG_FLUSH | GST_SEEK_FLAG_ACCURATE, MAX(ms, 0) * GST_MSECOND);
}

int64_t actas_player_position(GstElement *p) {
    gint64 at = 0;
    return gst_element_query_position(p, GST_FORMAT_TIME, &at) ? at / GST_MSECOND : 0;
}

// True once the stream ended or failed.
bool actas_player_over(GstElement *p) {
    GstBus *bus = gst_element_get_bus(p);
    GstMessage *m = gst_bus_pop_filtered(bus, GST_MESSAGE_EOS | GST_MESSAGE_ERROR);
    gst_object_unref(bus);
    if (m) gst_message_unref(m);
    return m;
}

void actas_player_close(GstElement *p) {
    gst_element_set_state(p, GST_STATE_NULL);
    gst_object_unref(p);
}
